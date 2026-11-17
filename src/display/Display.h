// Adapted from Rrptr (https://github.com/dkmr27/Rrptr, commit 940fe8c), MIT licence; see NOTICE.md.
// Display: a small status screen on boards with an OLED (BOARD_HAS_DISPLAY).
// Boards without one compile to nothing. The panel keeps its image by itself,
// so it is only written when the text changes.
//
// The screen goes off after the `display` setting's timeout, and comes back on
// for another timeout when the board's button is pressed.

#pragma once

#include <Arduino.h>
#include <stdint.h>

#include "board_config.h"

namespace display {
	// What the screen shows, filled in by the main loop when asked
	struct Snapshot {
		const char* observer;
		const char* chip;
		uint32_t freq_hz, bw_hz;
		uint8_t  sf, cr;
		enum { WIFI_OFF, WIFI_CONNECTING, WIFI_UP } wifi;
		char     ip[16];
		int      wifi_rssi;
		enum { MQTT_OFF, MQTT_DOWN, MQTT_UP } mqtt;
		bool     chan_ready;
		float    noise_floor, util;
		uint32_t rx_frames, rx_errors;
		bool     has_last;
		uint32_t last_age_s;
		float    last_rssi, last_snr;
		const char* mdns;           // name without .local, or empty
		bool     setup;             // setup network open
		bool     host;              // a host is attached over USB
		const char* setup_ssid;
		const char* setup_pass;
	};

#if defined(BOARD_HAS_DISPLAY) && BOARD_HAS_DISPLAY
	// timeout_min: minutes the screen stays on after boot or a button press;
	// 0 = always on, negative = never on. `fill` is called to refresh it.
	void begin(int16_t timeout_min, void (*fill)(Snapshot&));
	// Redraws if anything shown has changed; call from loop()
	void update();
	bool present();
	// While held, the screen stays on (setup mode)
	void hold(bool on);
	// The screen's text, for the console's `screen`
	void print_text(Print& out);
#else
	inline void begin(int16_t, void (*)(Snapshot&)) {}
	inline void update() {}
	inline bool present() { return false; }
	inline void hold(bool) {}
	inline void print_text(Print& out) { out.print("no display\r\n"); }
#endif
}
