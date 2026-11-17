// Adapted from Rrptr (https://github.com/dkmr27/Rrptr, commit 940fe8c), MIT licence; see NOTICE.md.
#include "display/Display.h"

#if defined(BOARD_HAS_DISPLAY) && BOARD_HAS_DISPLAY

#include <Arduino.h>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>
#include <stdio.h>
#include <string.h>

#include "board/Board.h"
#include "log/Log.h"

// Lines are cut to the panel's width on purpose
#pragma GCC diagnostic ignored "-Wformat-truncation"

namespace display {

static const uint32_t CHECK_INTERVAL_MS = 1000;
static const int PROBE_ATTEMPTS = 5;
static const int COLS = BOARD_OLED_WIDTH / 6;   // 21 on a 128-pixel panel

static Adafruit_SSD1306 oled(BOARD_OLED_WIDTH, BOARD_OLED_HEIGHT, &Wire, BOARD_OLED_RESET);
static bool found = false;
static void (*fill_fn)(Snapshot&) = nullptr;
static int16_t timeout_min = 0;
static char shown[200] = "";
static bool screen_on = true;
static uint32_t screen_on_at = 0;
static bool held = false;

bool present() { return found; }

void hold(bool on) { held = on; }

// Resets the panel (if the board can) and checks that it answers. Returns the
// Wire error of the last attempt, 0 if it answered. Some panels do not answer
// the first attempt, so a single try could leave the display off.
static uint8_t probe() {
	uint8_t error = 0;
	for (int attempt = 1; attempt <= PROBE_ATTEMPTS; attempt++) {
#if BOARD_OLED_RESET >= 0
		pinMode(BOARD_OLED_RESET, OUTPUT);
		digitalWrite(BOARD_OLED_RESET, LOW);
		delay(20);
		digitalWrite(BOARD_OLED_RESET, HIGH);
#endif
		delay(50);
		Wire.beginTransmission(BOARD_OLED_ADDRESS);
		error = Wire.endTransmission();
		if (error == 0) break;
	}
	return error;
}

// Display off and charge pump off is the panel's lowest-power state, and it
// stops the pixels wearing
static void set_screen(bool on) {
	if (on == screen_on) return;
	screen_on = on;
	if (on) {
		oled.ssd1306_command(SSD1306_CHARGEPUMP);
		oled.ssd1306_command(0x14);
		oled.ssd1306_command(SSD1306_DISPLAYON);
	} else {
		oled.ssd1306_command(SSD1306_DISPLAYOFF);
		oled.ssd1306_command(SSD1306_CHARGEPUMP);
		oled.ssd1306_command(0x10);
	}
}

void begin(int16_t timeout, void (*fill)(Snapshot&)) {
	timeout_min = timeout;
	fill_fn = fill;
	Wire.begin(BOARD_OLED_SDA, BOARD_OLED_SCL);
	uint8_t error = probe();
	if (error != 0) {
		rlog::printf("Display: no OLED found at 0x%02x (error %u)\n", BOARD_OLED_ADDRESS, error);
		return;
	}
	if (!oled.begin(SSD1306_SWITCHCAPVCC, BOARD_OLED_ADDRESS, false, false)) {
		rlog::println("Display: could not start the OLED");
		return;
	}
	oled.setTextColor(SSD1306_WHITE);
	oled.setTextSize(1);
	oled.setTextWrap(false);
	found = true;
	screen_on_at = millis();
	if (timeout_min < 0) {
		oled.clearDisplay();
		oled.display();
		set_screen(false);
		return;
	}
	update();
}

// "12s", "5m", "3h": short enough for the last line
static void age(char* out, size_t n, uint32_t s) {
	if (s < 100) snprintf(out, n, "%lus", (unsigned long)s);
	else if (s < 6000) snprintf(out, n, "%lum", (unsigned long)(s / 60));
	else snprintf(out, n, "%luh", (unsigned long)(s / 3600));
}

// The screen's text, one line per row, each cut to the panel's width
static void format(char* buf, size_t len) {
	Snapshot s = {};
	fill_fn(s);
	char lines[8][COLS + 1];
	memset(lines, 0, sizeof(lines));
	if (s.setup) {
		snprintf(lines[0], sizeof(lines[0]), "Setup: join Wi-Fi");
		snprintf(lines[1], sizeof(lines[1]), "%s", s.setup_ssid);
		snprintf(lines[2], sizeof(lines[2]), "password %s", s.setup_pass);
		snprintf(lines[3], sizeof(lines[3]), "then open");
		snprintf(lines[4], sizeof(lines[4]), "http://192.168.4.1");
		if (s.wifi == Snapshot::WIFI_UP) snprintf(lines[6], sizeof(lines[6]), "%s", s.ip);
		snprintf(lines[7], sizeof(lines[7]), "rx %lu", (unsigned long)s.rx_frames);
		int n = 0;
		for (auto& l : lines) n += snprintf(buf + n, len - n, "%s\n", l);
		return;
	}
	// The mDNS name says both the id and how to reach the page, when it fits
	if (s.mdns && s.mdns[0] && strlen(s.mdns) + 6 <= (size_t)COLS)
		snprintf(lines[0], sizeof(lines[0]), "%s.local", s.mdns);
	else
		snprintf(lines[0], sizeof(lines[0]), "%s", s.observer);
	switch (s.wifi) {
	case Snapshot::WIFI_OFF:        snprintf(lines[1], sizeof(lines[1]), "Wi-Fi not set"); break;
	case Snapshot::WIFI_CONNECTING: snprintf(lines[1], sizeof(lines[1]), "Wi-Fi connecting"); break;
	case Snapshot::WIFI_UP:         snprintf(lines[1], sizeof(lines[1]), "%s %d", s.ip, s.wifi_rssi); break;
	}
	if (s.host) snprintf(lines[2], sizeof(lines[2]), "USB host attached");
	else snprintf(lines[2], sizeof(lines[2]), "MQTT %s",
		s.mqtt == Snapshot::MQTT_UP ? "connected" : s.mqtt == Snapshot::MQTT_DOWN ? "not connected" : "not set");
	snprintf(lines[3], sizeof(lines[3]), "%.3f MHz %s", s.freq_hz / 1e6, s.chip);
	snprintf(lines[4], sizeof(lines[4]), "BW %gk SF%u CR4/%u", s.bw_hz / 1000.0, s.sf, s.cr);
	// Whole dBm and percent, so the screen is not redrawn for every small change
	if (s.chan_ready) snprintf(lines[5], sizeof(lines[5]), "NF %.0f dBm util %.0f%%", s.noise_floor, s.util);
	else snprintf(lines[5], sizeof(lines[5]), "NF measuring");
	snprintf(lines[6], sizeof(lines[6]), "rx %lu err %lu", (unsigned long)s.rx_frames, (unsigned long)s.rx_errors);
	if (s.has_last) {
		char a[8];
		age(a, sizeof(a), s.last_age_s);
		snprintf(lines[7], sizeof(lines[7]), "last %s %.0f/%.1fdB", a, s.last_rssi, s.last_snr);
	} else {
		snprintf(lines[7], sizeof(lines[7]), "no frames yet");
	}
	int n = 0;
	for (auto& l : lines) n += snprintf(buf + n, len - n, "%s\n", l);
}

void print_text(Print& out) {
	if (!found) { out.print("no display\r\n"); return; }
	char text[sizeof(shown)];
	format(text, sizeof(text));
	for (char* l = strtok(text, "\n"); l; l = strtok(nullptr, "\n")) {
		out.print("| ");
		out.print(l);
		out.print("\r\n");
	}
	if (timeout_min < 0) out.print("(display off: set display)\r\n");
	else if (!screen_on) out.print("(screen off until the button is pressed)\r\n");
}

void update() {
	if (!found) return;
	if (timeout_min < 0 && !held) { set_screen(false); return; }

	if (board.button_pressed() || held) {
		screen_on_at = millis();
		set_screen(true);
	} else if (screen_on && timeout_min > 0 && millis() - screen_on_at >= timeout_min * 60000UL) {
		set_screen(false);
	}

	// Nothing to show while the screen is off; it is redrawn when it comes back on
	if (!screen_on) { shown[0] = 0; return; }

	static uint32_t last = 0;
	if (shown[0] && millis() - last < CHECK_INTERVAL_MS) return;
	last = millis();

	char text[sizeof(shown)];
	format(text, sizeof(text));
	if (!strcmp(text, shown)) return;
	strcpy(shown, text);

	oled.clearDisplay();
	oled.setCursor(0, 0);
	oled.print(text);
	oled.display();
}

}

#endif
