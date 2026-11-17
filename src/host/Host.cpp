#include "host/Host.h"

#include <Arduino.h>
#include <esp_log.h>
#include <math.h>

#include "log/Log.h"
#include "obs/ChannelStats.h"

namespace host {

// KISS framing
static const uint8_t FEND = 0xC0, FESC = 0xDB, TFEND = 0xDC, TFESC = 0xDD;

// RNode host protocol commands (RNode_Firmware Framing.h)
static const uint8_t CMD_DATA = 0x00, CMD_FREQUENCY = 0x01, CMD_BANDWIDTH = 0x02, CMD_TXPOWER = 0x03,
	CMD_SF = 0x04, CMD_CR = 0x05, CMD_RADIO_STATE = 0x06, CMD_DETECT = 0x08, CMD_LEAVE = 0x0A,
	CMD_PROMISC = 0x0E, CMD_READY = 0x0F, CMD_STAT_RSSI = 0x23, CMD_STAT_SNR = 0x24, CMD_STAT_CHTM = 0x25,
	CMD_PLATFORM = 0x48, CMD_MCU = 0x49, CMD_FW_VERSION = 0x50, CMD_ERROR = 0x90;
static const uint8_t DETECT_REQ = 0x73, DETECT_RESP = 0x46;
static const uint8_t ERROR_INITRADIO = 0x01;
static const int RSSI_OFFSET = 157;
#if defined(RRPTR_MCU_ESP32)
static const uint8_t PLATFORM = 0x80, MCU = 0x81;   // PLATFORM_ESP32, MCU_ESP32
#else
static const uint8_t PLATFORM = 0x70, MCU = 0x71;   // PLATFORM_NRF52, MCU_NRF52
#endif

static const uint32_t FRAME_GAP_MS = 100;    // a frame's bytes arrive together
static const uint32_t CHTM_INTERVAL_MS = 1000;

static Radio* radio = nullptr;
static ChannelStats* chan = nullptr;
static RadioConfig (*saved_config)() = nullptr;

static bool is_attached = false;
static bool radio_on = true;         // as far as the host is concerned
static RadioConfig wanted = {};      // the settings the host has sent
static uint32_t last_chtm = 0;

// Incoming frame
static bool in_frame = false, escaped = false;
static uint8_t rx[64];
static size_t rx_len = 0;
static uint32_t rx_at = 0;

static esp_log_level_t idf_level = ESP_LOG_ERROR;

void begin(Radio* r, ChannelStats* c, RadioConfig (*saved)()) {
	radio = r;
	chan = c;
	saved_config = saved;
}

bool attached() { return is_attached; }

// ─── Output ─────────────────────────────────────────────────
static void put(uint8_t b) {
	if (b == FEND) { Serial.write(FESC); Serial.write(TFEND); }
	else if (b == FESC) { Serial.write(FESC); Serial.write(TFESC); }
	else Serial.write(b);
}

static void send(uint8_t cmd, const uint8_t* data, size_t len) {
	Serial.write(FEND);
	Serial.write(cmd);
	for (size_t i = 0; i < len; i++) put(data[i]);
	Serial.write(FEND);
}

static void send1(uint8_t cmd, uint8_t v) { send(cmd, &v, 1); }

static void send32(uint8_t cmd, uint32_t v) {
	uint8_t b[4] = { (uint8_t)(v >> 24), (uint8_t)(v >> 16), (uint8_t)(v >> 8), (uint8_t)v };
	send(cmd, b, 4);
}

static uint8_t rssi_byte(float dbm) {
	long v = lroundf(dbm) + RSSI_OFFSET;
	return v < 0 ? 0 : v > 255 ? 255 : (uint8_t)v;
}

// ─── Attach and leave ───────────────────────────────────────
static void attach() {
	if (is_attached) return;
	is_attached = true;
	// From here on the port carries frames only: our logs, the Arduino core's
	// and ESP-IDF's would land in the middle of them
	rlog::quiet = true;
	idf_level = esp_log_level_get("*");
	esp_log_level_set("*", ESP_LOG_NONE);
	Serial.setDebugOutput(false);
	wanted = radio->config();
	radio_on = true;
}

static void apply_saved_radio() {
	RadioConfig c = saved_config ? saved_config() : radio->config();
	if (radio->configure(c) == RADIOLIB_ERR_NONE) radio->start_receive();
}

void detach() {
	if (!is_attached) return;
	is_attached = false;
	in_frame = false;
	apply_saved_radio();
	Serial.setDebugOutput(true);
	esp_log_level_set("*", idf_level);
	rlog::quiet = false;
	rlog::println("Host: left; console and logs back, saved radio settings in use");
}

// ─── Radio settings from the host ───────────────────────────
// Applies the host's settings if the chip can do them. Returns false if not;
// the radio then keeps its last good settings.
static bool apply_wanted() {
	RadioConfig c = radio->config();
	c.freq_hz = wanted.freq_hz;
	c.bandwidth_hz = wanted.bandwidth_hz;
	c.sf = wanted.sf;
	c.cr = wanted.cr;
	if (!radio->config_supported(c)) return false;
	if (radio->configure(c) != RADIOLIB_ERR_NONE) return false;
	return radio->start_receive() == RADIOLIB_ERR_NONE;
}

static uint32_t be32(const uint8_t* b) {
	return (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | b[3];
}

// One complete frame from the host
static void handle(const uint8_t* f, size_t len) {
	if (len == 0) return;
	uint8_t cmd = f[0];
	const uint8_t* d = f + 1;
	size_t n = len - 1;

	if (cmd == CMD_DETECT) {
		if (n >= 1 && d[0] == DETECT_REQ) {
			attach();
			send1(CMD_DETECT, DETECT_RESP);
		}
		return;
	}
	// Anything else only once a host has said hello
	if (!is_attached) return;

	switch (cmd) {
	case CMD_FW_VERSION: {
		// Rrobs' own version, major.minor
		int major = 0, minor = 0;
		sscanf(RROBS_VERSION, "%d.%d", &major, &minor);
		uint8_t v[2] = { (uint8_t)major, (uint8_t)minor };
		send(CMD_FW_VERSION, v, 2);
		break;
	}
	case CMD_PLATFORM: send1(CMD_PLATFORM, PLATFORM); break;
	case CMD_MCU: send1(CMD_MCU, MCU); break;
	case CMD_FREQUENCY:
		if (n >= 4) {
			wanted.freq_hz = be32(d);
			if (radio_on) apply_wanted();
		}
		send32(CMD_FREQUENCY, wanted.freq_hz);
		break;
	case CMD_BANDWIDTH:
		if (n >= 4) {
			wanted.bandwidth_hz = be32(d);
			if (radio_on) apply_wanted();
		}
		send32(CMD_BANDWIDTH, wanted.bandwidth_hz);
		break;
	case CMD_TXPOWER:
		// Never transmits: the value is only echoed
		send1(CMD_TXPOWER, n >= 1 ? d[0] : 0);
		break;
	case CMD_SF:
		if (n >= 1 && d[0] != 0xFF) {
			wanted.sf = d[0];
			if (radio_on) apply_wanted();
		}
		send1(CMD_SF, wanted.sf);
		break;
	case CMD_CR:
		if (n >= 1 && d[0] != 0xFF) {
			wanted.cr = d[0];
			if (radio_on) apply_wanted();
		}
		send1(CMD_CR, wanted.cr);
		break;
	case CMD_RADIO_STATE:
		if (n >= 1 && d[0] == 0x01) {
			// Settings sent one at a time may only fit together at the end
			radio_on = apply_wanted();
			if (!radio_on) send1(CMD_ERROR, ERROR_INITRADIO);
		} else if (n >= 1 && d[0] == 0x00) {
			radio_on = false;
			radio->standby();
		}
		send1(CMD_RADIO_STATE, radio_on ? 0x01 : 0x00);
		break;
	case CMD_PROMISC:
		// Always on: Rrobs delivers raw frames only, and says so
		send1(CMD_PROMISC, 0x01);
		break;
	case CMD_READY: send1(CMD_READY, 0x01); break;
	case CMD_LEAVE: detach(); break;
	case CMD_DATA: break;   // never transmits
	default: break;         // not part of what Rradmon uses
	}
}

bool feed(uint8_t c) {
	rx_at = millis();
	if (c == FEND) {
		if (in_frame && rx_len) handle(rx, rx_len);
		// A FEND both ends a frame and may start the next
		in_frame = true;
		escaped = false;
		rx_len = 0;
		return true;
	}
	if (!in_frame) return false;
	if (escaped) {
		c = c == TFEND ? FEND : c == TFESC ? FESC : c;
		escaped = false;
	} else if (c == FESC) {
		escaped = true;
		return true;
	}
	if (rx_len < sizeof(rx)) rx[rx_len++] = c;
	return true;
}

void loop() {
	uint32_t now = millis();
	// Bytes after a FEND that stop arriving were not a frame: back to the console
	if (in_frame && now - rx_at >= FRAME_GAP_MS) {
		in_frame = false;
		rx_len = 0;
	}
	if (is_attached && radio_on && chan && chan->ready() && now - last_chtm >= CHTM_INTERVAL_MS) {
		last_chtm = now;
		// airtime short and long (always 0: never transmits), utilisation short and
		// long, each in hundredths of a percent; current RSSI, noise floor and
		// interference (0xFF: none) with RSSI_OFFSET
		uint16_t us = (uint16_t)lroundf(chan->util_short() * 100), ul = (uint16_t)lroundf(chan->util_long() * 100);
		uint8_t b[11] = { 0, 0, 0, 0, (uint8_t)(us >> 8), (uint8_t)us, (uint8_t)(ul >> 8), (uint8_t)ul,
			rssi_byte(chan->last_rssi()), rssi_byte(chan->noise_floor()), 0xFF };
		send(CMD_STAT_CHTM, b, sizeof(b));
	}
}

void frame(const uint8_t* data, size_t len, float rssi, float snr) {
	if (!is_attached || !radio_on) return;
	send1(CMD_STAT_RSSI, rssi_byte(rssi));
	long q = lroundf(snr * 4);
	send1(CMD_STAT_SNR, (uint8_t)(int8_t)(q < -128 ? -128 : q > 127 ? 127 : q));
	send(CMD_DATA, data, len);
}

}
