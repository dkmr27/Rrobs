// Settings: everything a user may change, stored in flash.
//
// Each setting starts from a build-time default (platformio.ini, or
// include/secrets.h if present) and is replaced by a stored value once set
// from the console. `reset` deletes the stored values and goes back to the
// defaults. Changes take effect at the next boot.
//
// On ESP32 the values live in NVS (the Preferences library), one key each.
// Key names are permanent once shipped: add keys, never rename or reuse one.

#pragma once

#include <stdint.h>
#include <stddef.h>

class Radio;

struct Settings {
	char     id[65];            // observer id; empty: rrobs-<MAC>
	char     wifi_ssid[33];
	char     wifi_pass[64];
	char     mqtt_uri[128];
	char     mqtt_user[65];
	char     mqtt_pass[65];
	char     mqtt_prefix[65];
	char     web_pass[65];      // the web page's password while on the network; empty: read-only page
	uint32_t freq_hz;
	uint32_t bw_hz;
	uint8_t  sf, cr, sync;
	uint16_t preamble;
	bool     rx_boost;
	bool     has_position;
	double   lat, lon;
	uint16_t chan_interval_s;   // 60..600
	int16_t  display_min;       // screen on for this long after a button press; 0 always, -1 never
};

namespace settings {
	// In use: loaded at boot and never changed while running
	extern Settings current;
	// As saved: what the next boot will use. The save functions change this.
	extern Settings stored;
	// Something was saved or reset since boot
	extern bool pending;

	constexpr uint16_t CHAN_INTERVAL_MIN_S = 60;
	constexpr uint16_t CHAN_INTERVAL_MAX_S = 600;
	constexpr int16_t  DISPLAY_MAX_MIN = 1440;

	// Loads the stored values over the defaults. Call once at boot.
	void load();

	// The observer id `s` gives: its id, or rrobs-<last 6 hex digits of the MAC>
	void observer_id(const Settings& s, char* id, size_t size);

	// Each saves one setting (to flash and to `stored`); false if the flash
	// write failed. Callers validate first.
	bool save_string(const char* key, char* field, size_t size, const char* value);
	bool save_radio(uint32_t freq_hz, uint32_t bw_hz, uint8_t sf, uint8_t cr);
	bool save_sync(uint8_t sync);
	bool save_preamble(uint16_t preamble);
	bool save_rx_boost(bool on);
	bool save_position(bool has, double lat, double lon);
	bool save_chan_interval(uint16_t seconds);
	bool save_display(int16_t minutes);

	// Changes one setting by its console name (id, wifi.ssid, radio, ...) from
	// text, after checking it. With check_only it only checks. On failure
	// `err` says why, starting with the setting's name.
	bool set(const char* name, const char* value, bool check_only, char* err, size_t err_size);
	// The radio new radio settings are checked against
	void attach_radio(Radio* radio);
	bool valid_id(const char* id);

	// Deletes every stored value; the defaults apply from the next boot
	bool reset();
	// The values a blank board starts with
	Settings defaults();
}
