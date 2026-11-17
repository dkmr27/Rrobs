// Rrobs: receive-only LoRa observer for Rradmon.
//
// Listens on one Reticulum LoRa channel and publishes every raw frame (with
// its RNode header byte, RSSI and SNR) to MQTT, plus channel utilisation and
// noise floor, and a retained status. It never transmits. Rradmon does the
// reassembly, parsing and dedupe.
//
// Settings come from flash (set on the serial console, see console/Cli.cpp),
// over build-time defaults.

#include <Arduino.h>
#include <WiFi.h>
#include <time.h>

#include "board/Board.h"
#include "console/Cli.h"
#include "display/Display.h"
#include "host/Host.h"
#include "log/Log.h"
#include "net/Web.h"
#include "obs/ChannelStats.h"
#include "obs/Publisher.h"
#include "radio/Radio.h"
#include "settings/Settings.h"

static const uint32_t STATUS_INTERVAL_MS = 60000;
static const uint32_t RSSI_SAMPLE_MS = 100;
static const uint32_t LED_BLINK_MS = 40;

static Radio* radio = nullptr;
static Publisher publisher;
static ChannelStats chan;
static char observer_id[65];
static uint32_t chan_interval_ms = 60000;
static uint32_t rx_frames = 0, rx_errors = 0;
static uint32_t led_off_at = 0;
// The last frame, for the display
static uint32_t last_rx_ms = 0;
static float last_rssi = 0, last_snr = 0;
static bool mqtt_started = false;

static void fail(const char* what, int code) {
	rlog::printf("FATAL: %s (%d). Restarting in 10 s.\n", what, code);
	delay(10000);
	board.reboot();
}

static RadioConfig radio_config(const Settings& s) {
	RadioConfig cfg = {};
	cfg.freq_hz = s.freq_hz;
	cfg.bandwidth_hz = s.bw_hz;
	cfg.sf = s.sf;
	cfg.cr = s.cr;
	cfg.power_dbm = 0;  // never transmits; the driver still wants a value
	cfg.sync_word = s.sync;
	cfg.preamble_len = s.preamble;
	cfg.rx_boosted_gain = s.rx_boost;
	cfg.fem_lna = true;
	return cfg;
}

static void start_radio() {
	radio = radio_create(0, board.radio_spi(0));
	if (!radio) fail("no radio driver for this board", 0);
	Settings& s = settings::current;
	RadioConfig cfg = radio_config(s);
	if (!radio->config_supported(cfg)) {
		// e.g. settings carried over from a board with another chip
		rlog::println("Radio: the saved channel is not supported here, using the build defaults");
		Settings d = settings::defaults();
		s.freq_hz = d.freq_hz;
		s.bw_hz = d.bw_hz;
		s.sf = d.sf;
		s.cr = d.cr;
		s.preamble = d.preamble;
		cfg = radio_config(s);
	}
	int16_t state = radio->begin(cfg);
	if (state != RADIOLIB_ERR_NONE) fail("radio begin failed", state);
	state = radio->start_receive();
	if (state != RADIOLIB_ERR_NONE) fail("radio receive failed", state);
	rlog::printf("Radio %s: %.3f MHz, %g kHz, SF%u, CR4/%u, sync 0x%02x, listening\n", radio->chip_name(),
		s.freq_hz / 1e6, s.bw_hz / 1000.0, s.sf, s.cr, s.sync);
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
	const char* ssid = settings::current.wifi_ssid;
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
		if (WiFi.SSID(i) == ssid) {
			rlog::printf("Wi-Fi: network found, channel %d, RSSI %d dBm\n", WiFi.channel(i), WiFi.RSSI(i));
			seen = true;
			break;
		}
	}
	if (!seen) rlog::printf("Wi-Fi: network not seen in a scan of %d networks (2.4 GHz only)\n", n);
	WiFi.scanDelete();

	const char* pass = settings::current.wifi_pass;
	WiFi.begin(ssid, pass[0] ? pass : nullptr);
	configTzTime("UTC0", "pool.ntp.org", "time.google.com");
	rlog::printf("Wi-Fi: connecting to %s\n", ssid);
}

static void start_mqtt() {
	const Settings& s = settings::current;
	PublisherConfig pc = {};
	pc.uri = s.mqtt_uri;
	pc.user = s.mqtt_user;
	pc.password = s.mqtt_pass;
	pc.prefix = s.mqtt_prefix;
	pc.observer = observer_id;
	pc.freq_hz = s.freq_hz;
	pc.bw_hz = s.bw_hz;
	pc.sf = s.sf;
	pc.cr = s.cr;
	pc.sync = s.sync;
	static char fw[48];
	snprintf(fw, sizeof(fw), "%s %s", BOARD_NAME, radio->chip_name());
	pc.firmware = fw;
	pc.has_position = s.has_position;
	pc.lat = s.lat;
	pc.lon = s.lon;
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
	last_rx_ms = millis();
	last_rssi = rssi;
	last_snr = snr;
	// A host on USB gets the frames; MQTT does not then, so they are not heard twice
	if (host::attached()) host::frame(buf, len, rssi, snr);
	else publisher.rx(buf, len, rssi, snr);
	board.led(true);
	led_off_at = millis() + LED_BLINK_MS;
	if (cli::log_rx) rlog::printf("rx %3dB hdr %02x %6.1f dBm %5.2f dB%s\n", len, buf[0], rssi, snr,
		publisher.connected() || !settings::current.mqtt_uri[0] ? "" : " (not published: MQTT down)");
}

static bool wifi_configured() { return settings::current.wifi_ssid[0] != 0; }
static bool mqtt_configured() { return settings::current.mqtt_uri[0] != 0; }

// For the console's `status`
static void print_status(Print& out) {
	out.printf("observer   %s, up %lu s\r\n", observer_id, (unsigned long)(millis() / 1000));
	const RadioConfig& r = radio->config();   // live: a USB host may have changed it
	out.printf("radio      %s %.3f MHz, %g kHz, SF%u, CR4/%u\r\n", radio->chip_name(), r.freq_hz / 1e6,
		r.bandwidth_hz / 1000.0, r.sf, r.cr);
	if (web::setup_active())
		out.printf("setup      %s open, %d device(s) on it, web at %s\r\n", web::setup_ssid(),
			web::setup_clients(), WiFi.softAPIP().toString().c_str());
	if (!wifi_configured()) out.print("wifi       not configured\r\n");
	else if (WiFi.status() == WL_CONNECTED)
		out.printf("wifi       connected, %s, RSSI %d dBm\r\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
	else out.print("wifi       not connected\r\n");
	if (!mqtt_configured()) out.print("mqtt       not configured\r\n");
	else out.printf("mqtt       %s, %lu published, %lu dropped\r\n", publisher.connected() ? "connected" : "not connected",
		(unsigned long)publisher.stats().published, (unsigned long)publisher.stats().dropped);
	out.printf("frames     %lu received, %lu errors\r\n", (unsigned long)rx_frames, (unsigned long)rx_errors);
	if (chan.ready())
		out.printf("channel    util %.1f%%, noise floor %.1f dBm\r\n", chan.util_short(), chan.noise_floor());
	else out.print("channel    measuring\r\n");
}

static void fill_display(display::Snapshot& d) {
	d.observer = observer_id;
	d.chip = radio->chip_name();
	d.freq_hz = radio->config().freq_hz;
	d.bw_hz = radio->config().bandwidth_hz;
	d.sf = radio->config().sf;
	d.cr = radio->config().cr;
	if (!wifi_configured()) d.wifi = display::Snapshot::WIFI_OFF;
	else if (WiFi.status() != WL_CONNECTED) d.wifi = display::Snapshot::WIFI_CONNECTING;
	else {
		d.wifi = display::Snapshot::WIFI_UP;
		snprintf(d.ip, sizeof(d.ip), "%s", WiFi.localIP().toString().c_str());
		d.wifi_rssi = WiFi.RSSI();
	}
	d.host = host::attached();
	d.mqtt = !mqtt_configured() ? display::Snapshot::MQTT_OFF
		: publisher.connected() ? display::Snapshot::MQTT_UP : display::Snapshot::MQTT_DOWN;
	d.chan_ready = chan.ready();
	d.noise_floor = chan.noise_floor();
	d.util = chan.util_short();
	d.rx_frames = rx_frames;
	d.rx_errors = rx_errors;
	d.has_last = rx_frames > 0;
	d.last_age_s = (millis() - last_rx_ms) / 1000;
	d.last_rssi = last_rssi;
	d.last_snr = last_snr;
	d.mdns = web::mdns_name();
	d.setup = web::setup_active();
	d.setup_ssid = web::setup_ssid();
	d.setup_pass = web::setup_pass();
}

static void start_setup() { web::start_setup(); }

// Holding the PRG button for 5 s opens the setup network
static void check_button(uint32_t now) {
	static uint32_t pressed_at = 0;
	if (!board.button_pressed()) { pressed_at = 0; return; }
	if (!pressed_at) pressed_at = now | 1;
	else if (now - pressed_at >= 5000 && !web::setup_active()) start_setup();
}

void setup() {
	Serial.begin(115200);
	delay(200);
	rlog::printf("\nRrobs %s on %s, reset: %s\n", RROBS_VERSION, BOARD_NAME, board.reset_reason());
	board.begin();
	settings::load();
	settings::observer_id(settings::current, observer_id, sizeof(observer_id));
	chan_interval_ms = settings::current.chan_interval_s * 1000UL;
	rlog::printf("Observer id: %s\n", observer_id);
	start_radio();
	cli::begin(radio, print_status);
	host::begin(radio, &chan, [] { return radio_config(settings::current); });
	display::begin(settings::current.display_min, fill_display);
	web::begin(print_status);
	if (wifi_configured()) start_wifi();
	else {
		rlog::println("Wi-Fi: not configured; set wifi.ssid and wifi.pass on this console, or use the setup network");
		start_setup();
	}
	if (!mqtt_configured()) rlog::println("MQTT: not configured; set mqtt.uri on this console");
	rlog::println("Type help for the console commands.");
}

void loop() {
	static uint32_t last_sample = 0, last_chan = 0, last_status = 0;
	static bool wifi_up = false;
	uint32_t now = millis();

	cli::poll();
	host::loop();
	check_button(now);
	web::loop();
	display::hold(web::setup_active());
	display::update();

	switch (radio->poll()) {
	case Radio::EVENT_RX_DONE: handle_rx(); break;
	default: break;
	}

	if (now - last_sample >= RSSI_SAMPLE_MS) {
		last_sample = now;
		bool receiving = radio->receiving_packet();
		chan.sample(now, receiving, receiving ? 0 : radio->current_rssi());
	}

	bool up = wifi_configured() && WiFi.status() == WL_CONNECTED;
	static uint32_t last_wifi_note = 0;
	if (wifi_configured() && !up && !web::setup_active() && now - last_wifi_note >= 15000) {
		last_wifi_note = now;
		if (wifi_fail_reason)
			rlog::printf("Wi-Fi: still not connected, last failure %u: %s\n", wifi_fail_reason,
				wifi_reason_text(wifi_fail_reason));
		else
			rlog::println("Wi-Fi: still not connected");
	}
	if (up != wifi_up) {
		wifi_up = up;
		if (up) {
			rlog::printf("Wi-Fi: connected, %s, RSSI %d dBm\n", WiFi.localIP().toString().c_str(), WiFi.RSSI());
			web::on_connected();
		}
		else rlog::println("Wi-Fi: disconnected, retrying");
	}
	// The MQTT client reconnects by itself once started
	if (up && !mqtt_started && mqtt_configured()) start_mqtt();

	if (mqtt_started && !host::attached() && chan.ready() && now - last_chan >= chan_interval_ms) {
		last_chan = now;
		publisher.chan(chan.util_short(), chan.util_long(), chan.last_rssi(), chan.noise_floor());
	}
	if (mqtt_started && now - last_status >= STATUS_INTERVAL_MS) {
		last_status = now;
		publisher.status(rx_frames, rx_errors, board.battery_mv());
		if (cli::log_rx) rlog::printf("status: %lu frames, %lu errors, %lu published, %lu dropped, util %.1f%%, floor %.1f dBm\n",
			(unsigned long)rx_frames, (unsigned long)rx_errors, (unsigned long)publisher.stats().published,
			(unsigned long)publisher.stats().dropped, chan.util_short(), chan.noise_floor());
	}

	if (led_off_at && (int32_t)(now - led_off_at) >= 0) {
		board.led(false);
		led_off_at = 0;
	}
	board.idle(10);  // the radio interrupt ends this early
}
