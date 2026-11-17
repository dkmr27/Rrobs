// Changing settings by name, with checks: shared by the serial console and
// the web page, so both accept exactly the same values.

#include "settings/Settings.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "radio/Radio.h"

namespace settings {

static Radio* radio = nullptr;

void attach_radio(Radio* r) { radio = r; }

static bool fail(char* err, size_t n, const char* fmt, ...) __attribute__((format(printf, 3, 4)));
static bool fail(char* err, size_t n, const char* fmt, ...) {
	va_list args;
	va_start(args, fmt);
	if (err && n) vsnprintf(err, n, fmt, args);
	va_end(args);
	return false;
}

static bool done(bool ok, char* err, size_t n) {
	return ok || fail(err, n, "could not write the setting to flash");
}

bool valid_id(const char* s) {
	size_t n = strlen(s);
	if (n == 0 || n > 64) return false;
	for (; *s; s++) {
		if (!isalnum((unsigned char)*s) && *s != '.' && *s != '_' && *s != '-') return false;
	}
	return true;
}

static bool printable(const char* s) {
	for (; *s; s++) {
		if ((unsigned char)*s < 0x20 || *s == 0x7f) return false;
	}
	return true;
}

static bool valid_uri(const char* s) {
	static const char* const SCHEMES[] = { "mqtt://", "mqtts://", "ws://", "wss://" };
	for (const char* p : SCHEMES) {
		size_t n = strlen(p);
		if (!strncmp(s, p, n) && s[n]) return printable(s) && !strchr(s, ' ');
	}
	return false;
}

static bool valid_prefix(const char* s) {
	size_t n = strlen(s);
	if (n == 0 || s[0] == '/' || s[n - 1] == '/') return false;
	return printable(s) && !strpbrk(s, "+# ");
}

// Strict number parsing: the whole string must be the number
static bool parse_double(const char* s, double& out) {
	if (!s || !*s) return false;
	char* end;
	out = strtod(s, &end);
	return *end == 0 && isfinite(out);
}

static bool parse_long(const char* s, long& out, int base = 10) {
	if (!s || !*s) return false;
	char* end;
	out = strtol(s, &end, base);
	return *end == 0;
}

// Splits "a,b,c" in place into at most `max` fields; returns the count, or
// max + 1 if there are more
static int split(char* s, char** fields, int max) {
	int n = 0;
	while (s && n < max) {
		fields[n++] = s;
		s = strchr(s, ',');
		if (s) *s++ = 0;
	}
	return s ? max + 1 : n;
}

// A string setting: checked by the caller, saved here
static bool string(const char* key, char* field, size_t size, const char* value, bool check_only, char* err, size_t n) {
	if (check_only) return true;
	return done(save_string(key, field, size, value), err, n);
}

bool set(const char* name, const char* value, bool check_only, char* err, size_t n) {
	Settings& s = stored;
	if (!value) value = "";

	if (!strcmp(name, "id")) {
		if (!strcmp(value, "default") || !*value) return string("id", s.id, sizeof(s.id), "", check_only, err, n);
		if (!valid_id(value)) return fail(err, n, "id: 1 to 64 letters, digits, . _ or -");
		return string("id", s.id, sizeof(s.id), value, check_only, err, n);
	}
	if (!strcmp(name, "wifi.ssid")) {
		if (strlen(value) > 32 || !printable(value)) return fail(err, n, "wifi.ssid: at most 32 characters");
		return string("wssid", s.wifi_ssid, sizeof(s.wifi_ssid), value, check_only, err, n);
	}
	if (!strcmp(name, "wifi.pass")) {
		size_t len = strlen(value);
		if ((len && len < 8) || len > 63 || !printable(value))
			return fail(err, n, "wifi.pass: 8 to 63 characters, or empty for an open network");
		return string("wpass", s.wifi_pass, sizeof(s.wifi_pass), value, check_only, err, n);
	}
	if (!strcmp(name, "mqtt.uri")) {
		if (*value && (strlen(value) >= sizeof(s.mqtt_uri) || !valid_uri(value)))
			return fail(err, n, "mqtt.uri: mqtt://host:port, mqtts://, ws:// or wss://");
		return string("muri", s.mqtt_uri, sizeof(s.mqtt_uri), value, check_only, err, n);
	}
	if (!strcmp(name, "mqtt.user")) {
		if (strlen(value) > 64 || !printable(value)) return fail(err, n, "mqtt.user: at most 64 characters");
		return string("muser", s.mqtt_user, sizeof(s.mqtt_user), value, check_only, err, n);
	}
	if (!strcmp(name, "mqtt.pass")) {
		if (strlen(value) > 64 || !printable(value)) return fail(err, n, "mqtt.pass: at most 64 characters");
		return string("mpass", s.mqtt_pass, sizeof(s.mqtt_pass), value, check_only, err, n);
	}
	if (!strcmp(name, "mqtt.prefix")) {
		if (strlen(value) > 64 || !valid_prefix(value))
			return fail(err, n, "mqtt.prefix: like rradmon/v1, no spaces, + or #, no leading or trailing /");
		return string("mprefix", s.mqtt_prefix, sizeof(s.mqtt_prefix), value, check_only, err, n);
	}
	if (!strcmp(name, "web.pass")) {
		size_t len = strlen(value);
		if ((len && len < 8) || len > 64 || !printable(value))
			return fail(err, n, "web.pass: 8 to 64 characters, or empty");
		return string("webpass", s.web_pass, sizeof(s.web_pass), value, check_only, err, n);
	}
	if (!strcmp(name, "radio")) {
		char* f[4];
		double mhz, khz;
		long sf, cr;
		char buf[64];
		snprintf(buf, sizeof(buf), "%s", value);
		if (split(buf, f, 4) != 4 || !parse_double(f[0], mhz) || !parse_double(f[1], khz) ||
			!parse_long(f[2], sf) || !parse_long(f[3], cr))
			return fail(err, n, "radio: <MHz>,<kHz>,<SF>,<CR>, e.g. 925.875,250,9,5");
		RadioConfig c = {};
		c.freq_hz = (uint32_t)lround(mhz * 1e6);
		c.bandwidth_hz = (uint32_t)lround(khz * 1000);
		c.sf = sf;
		c.cr = cr;
		c.power_dbm = 0;
		c.sync_word = s.sync;
		c.preamble_len = s.preamble;
		if (mhz <= 0 || khz <= 0 || sf < 0 || sf > 255 || cr < 0 || cr > 255 ||
			(radio && !radio->config_supported(c)))
			return fail(err, n, "radio: %s cannot do that frequency, bandwidth, SF or CR",
				radio ? radio->chip_name() : "the radio");
		if (check_only) return true;
		return done(save_radio(c.freq_hz, c.bandwidth_hz, c.sf, c.cr), err, n);
	}
	if (!strcmp(name, "sync")) {
		long v;
		if (!parse_long(value, v, 16) || v < 0 || v > 0xff) return fail(err, n, "sync: a hex byte, e.g. 12");
		return check_only || done(save_sync(v), err, n);
	}
	if (!strcmp(name, "preamble")) {
		long v;
		if (!parse_long(value, v) || v < 6 || v > 65535) return fail(err, n, "preamble: symbols, 6 or more, e.g. 18");
		return check_only || done(save_preamble(v), err, n);
	}
	if (!strcmp(name, "rxboost")) {
		if (strcmp(value, "on") && strcmp(value, "off")) return fail(err, n, "rxboost: on or off");
		return check_only || done(save_rx_boost(!strcmp(value, "on")), err, n);
	}
	if (!strcmp(name, "position")) {
		if (!strcmp(value, "off") || !*value) return check_only || done(save_position(false, 0, 0), err, n);
		char* f[2];
		double lat, lon;
		char buf[64];
		snprintf(buf, sizeof(buf), "%s", value);
		if (split(buf, f, 2) != 2 || !parse_double(f[0], lat) || !parse_double(f[1], lon) ||
			fabs(lat) > 90 || fabs(lon) > 180)
			return fail(err, n, "position: <lat>,<lon> in decimal degrees, or off");
		return check_only || done(save_position(true, lat, lon), err, n);
	}
	if (!strcmp(name, "chan")) {
		long v;
		char buf[16];
		snprintf(buf, sizeof(buf), "%s", value);
		size_t len = strlen(buf);
		bool minutes = len && buf[len - 1] == 'm';
		if (minutes) buf[len - 1] = 0;
		if (!parse_long(buf, v)) v = -1;
		else if (minutes) v *= 60;
		if (v < CHAN_INTERVAL_MIN_S || v > CHAN_INTERVAL_MAX_S)
			return fail(err, n, "chan: seconds, 60 to 600 (or 1m to 10m)");
		return check_only || done(save_chan_interval(v), err, n);
	}
	if (!strcmp(name, "display")) {
		long v;
		if (!strcmp(value, "on")) v = 0;
		else if (!strcmp(value, "off")) v = -1;
		else if (!parse_long(value, v) || v < 1 || v > DISPLAY_MAX_MIN)
			return fail(err, n, "display: minutes (1 to 1440), on or off");
		return check_only || done(save_display(v), err, n);
	}
	return fail(err, n, "unknown setting '%s'", name);
}

}
