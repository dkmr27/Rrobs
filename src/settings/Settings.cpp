#include "settings/Settings.h"

#include <Arduino.h>
#include <Preferences.h>
#include <esp_mac.h>
#include <string.h>

#include "board_config.h"

// Build-time defaults. secrets.h (git-ignored, optional) may set the Wi-Fi and
// broker ones; platformio.ini sets the channel.
#if __has_include("secrets.h")
#include "secrets.h"
#endif

#ifndef RROBS_WIFI_SSID
#define RROBS_WIFI_SSID ""
#endif
#ifndef RROBS_WIFI_PASSWORD
#define RROBS_WIFI_PASSWORD ""
#endif
#ifndef RROBS_MQTT_URI
#define RROBS_MQTT_URI ""
#endif
#ifndef RROBS_MQTT_USER
#define RROBS_MQTT_USER ""
#endif
#ifndef RROBS_MQTT_PASSWORD
#define RROBS_MQTT_PASSWORD ""
#endif
#ifndef RROBS_MQTT_PREFIX
#define RROBS_MQTT_PREFIX "rradmon/v1"
#endif
#ifndef RROBS_WEB_PASSWORD
#define RROBS_WEB_PASSWORD ""
#endif
#ifndef RROBS_OBSERVER_ID
#define RROBS_OBSERVER_ID ""
#endif
#ifndef RROBS_CHAN_INTERVAL_S
#define RROBS_CHAN_INTERVAL_S 60
#endif
// Minutes the screen stays on after boot or a button press; 0 always, -1 never
#ifndef RROBS_DISPLAY_MIN
#define RROBS_DISPLAY_MIN 5
#endif
static_assert(RROBS_CHAN_INTERVAL_S >= 60 && RROBS_CHAN_INTERVAL_S <= 600,
	"RROBS_CHAN_INTERVAL_S must be from 60 to 600 seconds");

namespace settings {

Settings current;
Settings stored;
bool pending = false;

static const char* const NS = "rrobs";

static void copy(char* dst, size_t size, const char* src) {
	snprintf(dst, size, "%s", src ? src : "");
}

Settings defaults() {
	Settings s = {};
	copy(s.id, sizeof(s.id), RROBS_OBSERVER_ID);
	copy(s.wifi_ssid, sizeof(s.wifi_ssid), RROBS_WIFI_SSID);
	copy(s.wifi_pass, sizeof(s.wifi_pass), RROBS_WIFI_PASSWORD);
	copy(s.mqtt_uri, sizeof(s.mqtt_uri), RROBS_MQTT_URI);
	copy(s.mqtt_user, sizeof(s.mqtt_user), RROBS_MQTT_USER);
	copy(s.mqtt_pass, sizeof(s.mqtt_pass), RROBS_MQTT_PASSWORD);
	copy(s.mqtt_prefix, sizeof(s.mqtt_prefix), RROBS_MQTT_PREFIX);
	copy(s.web_pass, sizeof(s.web_pass), RROBS_WEB_PASSWORD);
	s.freq_hz = RROBS_FREQ_HZ;
	s.bw_hz = RROBS_BW_HZ;
	s.sf = RROBS_SF;
	s.cr = RROBS_CR;
	s.sync = RROBS_SYNC_WORD;
	s.preamble = RROBS_PREAMBLE;
	s.rx_boost = RADIO0_RX_BOOSTED_GAIN;
#if defined(RROBS_LAT) && defined(RROBS_LON)
	s.has_position = true;
	s.lat = RROBS_LAT;
	s.lon = RROBS_LON;
#endif
	s.chan_interval_s = RROBS_CHAN_INTERVAL_S;
	s.display_min = RROBS_DISPLAY_MIN;
	return s;
}

static void load_string(Preferences& p, const char* key, char* field, size_t size) {
	if (p.isKey(key)) p.getString(key, field, size);
}

void load() {
	current = defaults();
	Preferences p;
	// Read-write, so a blank board creates the namespace instead of logging an error
	if (!p.begin(NS, false)) {
		stored = current;
		return;
	}
	Settings& s = current;
	load_string(p, "id", s.id, sizeof(s.id));
	load_string(p, "wssid", s.wifi_ssid, sizeof(s.wifi_ssid));
	load_string(p, "wpass", s.wifi_pass, sizeof(s.wifi_pass));
	load_string(p, "muri", s.mqtt_uri, sizeof(s.mqtt_uri));
	load_string(p, "muser", s.mqtt_user, sizeof(s.mqtt_user));
	load_string(p, "mpass", s.mqtt_pass, sizeof(s.mqtt_pass));
	load_string(p, "mprefix", s.mqtt_prefix, sizeof(s.mqtt_prefix));
	load_string(p, "webpass", s.web_pass, sizeof(s.web_pass));
	s.freq_hz = p.getUInt("freq", s.freq_hz);
	s.bw_hz = p.getUInt("bw", s.bw_hz);
	s.sf = p.getUChar("sf", s.sf);
	s.cr = p.getUChar("cr", s.cr);
	s.sync = p.getUChar("sync", s.sync);
	s.preamble = p.getUShort("preamble", s.preamble);
	s.rx_boost = p.getBool("rxboost", s.rx_boost);
	if (p.isKey("pos")) {
		s.has_position = p.getBool("pos", false);
		s.lat = p.getDouble("lat", 0);
		s.lon = p.getDouble("lon", 0);
	}
	s.chan_interval_s = p.getUShort("chan", s.chan_interval_s);
	s.display_min = p.getShort("display", s.display_min);
	p.end();
	stored = current;
}

void observer_id(const Settings& s, char* id, size_t size) {
	if (s.id[0]) {
		copy(id, size, s.id);
	} else {
		uint8_t mac[6] = {};
		esp_read_mac(mac, ESP_MAC_WIFI_STA);
		snprintf(id, size, "rrobs-%02x%02x%02x", mac[3], mac[4], mac[5]);
	}
}

// Opens the namespace for writing; the caller writes and calls end()
static bool open(Preferences& p) { return p.begin(NS, false); }

bool save_string(const char* key, char* field, size_t size, const char* value) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putString(key, value) == strlen(value);
	p.end();
	if (ok) {
		copy(field, size, value);
		pending = true;
	}
	return ok;
}

bool save_radio(uint32_t freq_hz, uint32_t bw_hz, uint8_t sf, uint8_t cr) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putUInt("freq", freq_hz) && p.putUInt("bw", bw_hz) && p.putUChar("sf", sf) && p.putUChar("cr", cr);
	p.end();
	if (ok) {
		pending = true;
		stored.freq_hz = freq_hz;
		stored.bw_hz = bw_hz;
		stored.sf = sf;
		stored.cr = cr;
	}
	return ok;
}

bool save_sync(uint8_t sync) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putUChar("sync", sync);
	p.end();
	if (ok) {
		pending = true;
		stored.sync = sync;
	}
	return ok;
}

bool save_preamble(uint16_t preamble) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putUShort("preamble", preamble);
	p.end();
	if (ok) {
		pending = true;
		stored.preamble = preamble;
	}
	return ok;
}

bool save_rx_boost(bool on) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putBool("rxboost", on);
	p.end();
	if (ok) {
		pending = true;
		stored.rx_boost = on;
	}
	return ok;
}

bool save_position(bool has, double lat, double lon) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putBool("pos", has) && p.putDouble("lat", has ? lat : 0) && p.putDouble("lon", has ? lon : 0);
	p.end();
	if (ok) {
		pending = true;
		stored.has_position = has;
		stored.lat = has ? lat : 0;
		stored.lon = has ? lon : 0;
	}
	return ok;
}

bool save_chan_interval(uint16_t seconds) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putUShort("chan", seconds);
	p.end();
	if (ok) {
		pending = true;
		stored.chan_interval_s = seconds;
	}
	return ok;
}

bool save_display(int16_t minutes) {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.putShort("display", minutes);
	p.end();
	if (ok) {
		pending = true;
		stored.display_min = minutes;
	}
	return ok;
}

bool reset() {
	Preferences p;
	if (!open(p)) return false;
	bool ok = p.clear();
	p.end();
	if (ok) {
		stored = defaults();
		pending = true;
	}
	return ok;
}

}
