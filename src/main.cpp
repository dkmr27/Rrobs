// Rrobs: receive-only LoRa observer for Rradmon.
//
// Listens on one Reticulum LoRa channel and publishes every raw frame (with
// its RNode header byte, RSSI and SNR) to MQTT, plus channel utilisation and
// noise floor, and a retained status. It never transmits. Rradmon does the
// reassembly, parsing and dedupe.

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "board/Board.h"
#include "obs/ChannelStats.h"
#include "obs/Publisher.h"
#include "radio/Radio.h"

#if __has_include("secrets.h")
#include "secrets.h"
#else
#error "Copy include/secrets.example.h to include/secrets.h and fill in Wi-Fi and MQTT settings"
#endif

#ifndef RROBS_MQTT_PREFIX
#define RROBS_MQTT_PREFIX "rradmon/v1"
#endif

// Channel report interval, 1 to 10 minutes (RROBS_CHAN_INTERVAL_S).
#ifndef RROBS_CHAN_INTERVAL_S
#define RROBS_CHAN_INTERVAL_S 60
#endif
static_assert(RROBS_CHAN_INTERVAL_S >= 60 && RROBS_CHAN_INTERVAL_S <= 600,
	"RROBS_CHAN_INTERVAL_S must be from 60 to 600 seconds");
static const uint32_t CHAN_INTERVAL_MS = RROBS_CHAN_INTERVAL_S * 1000UL;
static const uint32_t STATUS_INTERVAL_MS = 60000;
static const uint32_t RSSI_SAMPLE_MS = 100;
static const uint32_t LED_BLINK_MS = 40;

static Radio* radio = nullptr;
static Publisher publisher;
static ChannelStats chan;
static char observer_id[65];
static uint32_t rx_frames = 0, rx_errors = 0;
static uint32_t led_off_at = 0;
static bool mqtt_started = false;

static void fail(const char* what, int code) {
	Serial.printf("FATAL: %s (%d). Restarting in 10 s.\n", what, code);
	delay(10000);
	board.reboot();
}

static void make_observer_id() {
#ifdef RROBS_OBSERVER_ID
	snprintf(observer_id, sizeof(observer_id), "%s", RROBS_OBSERVER_ID);
#else
	uint8_t mac[6];
	WiFi.macAddress(mac);
	snprintf(observer_id, sizeof(observer_id), "rrobs-%02x%02x%02x", mac[3], mac[4], mac[5]);
#endif
}

static void start_radio() {
	radio = radio_create(0, board.radio_spi(0));
	if (!radio) fail("no radio driver for this board", 0);
	RadioConfig cfg = {};
	cfg.freq_hz = RROBS_FREQ_HZ;
	cfg.bandwidth_hz = RROBS_BW_HZ;
	cfg.sf = RROBS_SF;
	cfg.cr = RROBS_CR;
	cfg.power_dbm = 0;  // never transmits; the driver still wants a value
	cfg.sync_word = RROBS_SYNC_WORD;
	cfg.preamble_len = RROBS_PREAMBLE;
	cfg.rx_boosted_gain = RADIO0_RX_BOOSTED_GAIN;
	cfg.fem_lna = true;
	int16_t state = radio->begin(cfg);
	if (state != RADIOLIB_ERR_NONE) fail("radio begin failed", state);
	state = radio->start_receive();
	if (state != RADIOLIB_ERR_NONE) fail("radio receive failed", state);
	Serial.printf("Radio %s: %.3f MHz, %lu kHz, SF%u, CR4/%u, sync 0x%02x, listening\n", radio->chip_name(),
		RROBS_FREQ_HZ / 1e6, (unsigned long)(RROBS_BW_HZ / 1000), RROBS_SF, RROBS_CR, RROBS_SYNC_WORD);
}

// Why the last attempt to join failed (ESP-IDF wifi_err_reason_t)
static volatile uint8_t wifi_fail_reason = 0;

static const char* wifi_reason_text(uint8_t r) {
	switch (r) {
	case 2:   return "auth expired";
	case 15:  return "4-way handshake timeout (wrong password?)";
	case 201: return "network not found (name wrong, out of range, or 5 GHz only)";
	case 202: return "authentication failed (wrong password?)";
	case 203: return "association failed";
	case 204: return "handshake timeout (wrong password?)";
	case 205: return "connection failed";
	default:  return "see ESP-IDF wifi_err_reason_t";
	}
}

static void start_wifi() {
	WiFi.mode(WIFI_STA);
	WiFi.setSleep(false);          // mains-powered: favour latency over power
	WiFi.setAutoReconnect(true);
	WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
		wifi_fail_reason = info.wifi_sta_disconnected.reason;
	}, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);

	// Say whether the network is visible before trying: the ESP32 has 2.4 GHz only
	int n = WiFi.scanNetworks();
	bool seen = false;
	for (int i = 0; i < n; i++) {
		if (WiFi.SSID(i) == RROBS_WIFI_SSID) {
			Serial.printf("Wi-Fi: network found, channel %d, RSSI %d dBm\n", WiFi.channel(i), WiFi.RSSI(i));
			seen = true;
			break;
		}
	}
	if (!seen) Serial.printf("Wi-Fi: network not seen in a scan of %d networks (2.4 GHz only)\n", n);
	WiFi.scanDelete();

	WiFi.begin(RROBS_WIFI_SSID, RROBS_WIFI_PASSWORD);
	configTzTime("UTC0", "pool.ntp.org", "time.google.com");
	Serial.printf("Wi-Fi: connecting to %s\n", RROBS_WIFI_SSID);
}

static void start_mqtt() {
	PublisherConfig pc = {};
	pc.uri = RROBS_MQTT_URI;
	pc.user = RROBS_MQTT_USER;
	pc.password = RROBS_MQTT_PASSWORD;
	pc.prefix = RROBS_MQTT_PREFIX;
	pc.observer = observer_id;
	pc.freq_hz = RROBS_FREQ_HZ;
	pc.bw_hz = RROBS_BW_HZ;
	pc.sf = RROBS_SF;
	pc.cr = RROBS_CR;
	pc.sync = RROBS_SYNC_WORD;
	static char fw[48];
	snprintf(fw, sizeof(fw), "%s %s", BOARD_NAME, radio->chip_name());
	pc.firmware = fw;
#if defined(RROBS_LAT) && defined(RROBS_LON)
	pc.has_position = true;
	pc.lat = RROBS_LAT;
	pc.lon = RROBS_LON;
#endif
	if (!publisher.begin(pc)) fail("MQTT client start failed", 0);
	mqtt_started = true;
}

static void handle_rx() {
	uint8_t buf[256];
	int16_t len = radio->read_packet(buf, sizeof(buf));
	if (len < 0) {
		rx_errors++;
		return;
	}
	if (len < 2) return;  // header byte only
	rx_frames++;
	float rssi = radio->packet_rssi(), snr = radio->packet_snr();
	publisher.rx(buf, len, rssi, snr);
	board.led(true);
	led_off_at = millis() + LED_BLINK_MS;
	Serial.printf("rx %3dB hdr %02x %6.1f dBm %5.2f dB%s\n", len, buf[0], rssi, snr,
		publisher.connected() ? "" : " (not published: MQTT down)");
}

void setup() {
	Serial.begin(115200);
	delay(200);
	Serial.printf("\nRrobs %s on %s, reset: %s\n", RROBS_VERSION, BOARD_NAME, board.reset_reason());
	board.begin();
	make_observer_id();
	Serial.printf("Observer id: %s\n", observer_id);
	start_radio();
	start_wifi();
}

void loop() {
	static uint32_t last_sample = 0, last_chan = 0, last_status = 0;
	static bool wifi_up = false;
	uint32_t now = millis();

	switch (radio->poll()) {
	case Radio::EVENT_RX_DONE: handle_rx(); break;
	default: break;
	}

	if (now - last_sample >= RSSI_SAMPLE_MS) {
		last_sample = now;
		bool receiving = radio->receiving_packet();
		chan.sample(now, receiving, receiving ? 0 : radio->current_rssi());
	}

	bool up = WiFi.status() == WL_CONNECTED;
	static uint32_t last_wifi_note = 0;
	if (!up && now - last_wifi_note >= 15000) {
		last_wifi_note = now;
		if (wifi_fail_reason)
			Serial.printf("Wi-Fi: still not connected, last failure %u: %s\n", wifi_fail_reason,
				wifi_reason_text(wifi_fail_reason));
		else
			Serial.println("Wi-Fi: still not connected");
	}
	if (up != wifi_up) {
		wifi_up = up;
		if (up) Serial.printf("Wi-Fi: connected, %s, RSSI %d dBm\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
		else Serial.println("Wi-Fi: disconnected, retrying");
	}
	// The MQTT client reconnects by itself once started
	if (up && !mqtt_started) start_mqtt();

	if (mqtt_started && chan.ready() && now - last_chan >= CHAN_INTERVAL_MS) {
		last_chan = now;
		publisher.chan(chan.util_short(), chan.util_long(), chan.last_rssi(), chan.noise_floor());
	}
	if (mqtt_started && now - last_status >= STATUS_INTERVAL_MS) {
		last_status = now;
		publisher.status(rx_frames, rx_errors, board.battery_mv());
		Serial.printf("status: %lu frames, %lu errors, %lu published, %lu dropped, util %.1f%%, floor %.1f dBm\n",
			(unsigned long)rx_frames, (unsigned long)rx_errors, (unsigned long)publisher.stats().published,
			(unsigned long)publisher.stats().dropped, chan.util_short(), chan.noise_floor());
	}

	if (led_off_at && (int32_t)(now - led_off_at) >= 0) {
		board.led(false);
		led_off_at = 0;
	}
	board.idle(10);  // the radio interrupt ends this early
}
