#include "console/Cli.h"

#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "board/Board.h"
#include "display/Display.h"
#include "radio/Radio.h"
#include "settings/Settings.h"

namespace cli {

bool log_rx = true;

static const size_t LINE_MAX_LEN = 200;

static Radio* radio = nullptr;
static void (*status_fn)(Print&) = nullptr;
static char line[LINE_MAX_LEN + 1];
static size_t line_len = 0;
static bool reset_armed = false;
static char last_char = 0;

void begin(Radio* r, void (*status)(Print& out)) {
	radio = r;
	status_fn = status;
}

// ─── Output ─────────────────────────────────────────────────
static void reply(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
static void reply(const char* fmt, ...) {
	char buf[256];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	Serial.print(buf);
	Serial.print("\r\n");
}

static void saved(bool ok) {
	if (ok) reply("Saved. Type reboot to apply.");
	else reply("Error: could not write the setting to flash");
}

// Passwords are echoed as '*' while typed, and never printed back
static const char* const SECRET_PREFIXES[] = { "set wifi.pass ", "set mqtt.pass " };

static bool typing_secret() {
	for (const char* p : SECRET_PREFIXES) {
		size_t n = strlen(p);
		if (line_len > n && !strncmp(line, p, n)) return true;
	}
	return false;
}

static const char* set_or_not(const char* s) { return s[0] ? "set" : "not set"; }
static const char* or_none(const char* s) { return s[0] ? s : "(none)"; }

// ─── Validation ─────────────────────────────────────────────
static bool valid_id(const char* s) {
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

// Splits "a,b,c" in place into at most `max` fields; returns the count
static int split(char* s, char** fields, int max) {
	int n = 0;
	while (s && n < max) {
		fields[n++] = s;
		s = strchr(s, ',');
		if (s) *s++ = 0;
	}
	return s ? max + 1 : n;
}

// ─── Show ───────────────────────────────────────────────────
static void print_radio() {
	const Settings& s = settings::stored;
	char bw[16];
	snprintf(bw, sizeof(bw), "%g", s.bw_hz / 1000.0);
	reply("radio        %.3f,%s,%u,%u  (MHz, kHz, SF, CR 4/x)", s.freq_hz / 1e6, bw, s.sf, s.cr);
}

static void cmd_show() {
	const Settings& s = settings::stored;
	char id[65];
	settings::observer_id(s, id, sizeof(id));
	reply("id           %s%s", id, s.id[0] ? "" : " (default)");
	reply("wifi.ssid    %s", or_none(s.wifi_ssid));
	reply("wifi.pass    %s", set_or_not(s.wifi_pass));
	reply("mqtt.uri     %s", or_none(s.mqtt_uri));
	reply("mqtt.user    %s", or_none(s.mqtt_user));
	reply("mqtt.pass    %s", set_or_not(s.mqtt_pass));
	reply("mqtt.prefix  %s", s.mqtt_prefix);
	print_radio();
	reply("sync         0x%02x", s.sync);
	reply("preamble     %u", s.preamble);
	reply("rxboost      %s", s.rx_boost ? "on" : "off");
	if (s.has_position) reply("position     %.6f,%.6f", s.lat, s.lon);
	else reply("position     off");
	reply("chan         %u s", s.chan_interval_s);
	if (s.display_min < 0) reply("display      off");
	else if (s.display_min == 0) reply("display      on");
	else reply("display      %d min", s.display_min);
	if (settings::pending) reply("Saved changes apply at the next reboot.");
}

static void cmd_help() {
	reply("show                        all settings (passwords only as set / not set)");
	reply("status                      Wi-Fi, MQTT and radio state, counters");
	reply("ver                         firmware version and board");
	reply("screen                      what the display shows");
	reply("set id <id>                 observer id: letters, digits . _ - (default: from the MAC)");
	reply("set id default              back to the default id");
	reply("set wifi.ssid <name>        Wi-Fi network (2.4 GHz); empty: no Wi-Fi");
	reply("set wifi.pass <password>    Wi-Fi password; empty for an open network");
	reply("set mqtt.uri <uri>          broker: mqtt://host:1883, mqtts://, ws://, wss://; empty: no MQTT");
	reply("set mqtt.user <user>        broker user name; empty for none");
	reply("set mqtt.pass <password>    broker password; empty for none");
	reply("set mqtt.prefix <prefix>    topic prefix (default rradmon/v1)");
	reply("set radio <MHz>,<kHz>,<SF>,<CR>   channel, e.g. 925.875,250,9,5");
	reply("set sync <hex>              sync word (Reticulum: 0x12)");
	reply("set preamble <symbols>      preamble length (Reticulum: 18)");
	reply("set rxboost on|off          SX126x boosted receive gain");
	reply("set position <lat>,<lon>    observer position, published in its status");
	reply("set position off            no position");
	reply("set chan <seconds>          channel report interval, 60 to 600 (or 1m to 10m)");
	reply("set display <minutes>       screen on for this long after a button press");
	reply("set display on|off          screen always on, or never");
	reply("log on|off                  frame and status log lines (until reboot)");
	reply("reboot                      restart and apply saved settings");
	reply("reset                       delete all saved settings (asks to confirm)");
}

// ─── Set ────────────────────────────────────────────────────
static void cmd_set(char* what, char* arg) {
	Settings& s = settings::stored;
	const char* value = arg ? arg : "";

	if (!strcmp(what, "id")) {
		if (!strcmp(value, "default")) { saved(settings::save_string("id", s.id, sizeof(s.id), "")); return; }
		if (!valid_id(value)) { reply("Error: id must be 1 to 64 letters, digits, . _ or -"); return; }
		saved(settings::save_string("id", s.id, sizeof(s.id), value));
		return;
	}
	if (!strcmp(what, "wifi.ssid")) {
		if (strlen(value) > 32 || !printable(value)) { reply("Error: a Wi-Fi name is at most 32 characters"); return; }
		saved(settings::save_string("wssid", s.wifi_ssid, sizeof(s.wifi_ssid), value));
		return;
	}
	if (!strcmp(what, "wifi.pass")) {
		size_t n = strlen(value);
		if ((n && n < 8) || n > 63 || !printable(value)) { reply("Error: a Wi-Fi password is 8 to 63 characters, or empty"); return; }
		saved(settings::save_string("wpass", s.wifi_pass, sizeof(s.wifi_pass), value));
		return;
	}
	if (!strcmp(what, "mqtt.uri")) {
		if (*value && (strlen(value) >= sizeof(s.mqtt_uri) || !valid_uri(value))) {
			reply("Error: use mqtt://host:port, mqtts://, ws:// or wss://");
			return;
		}
		saved(settings::save_string("muri", s.mqtt_uri, sizeof(s.mqtt_uri), value));
		return;
	}
	if (!strcmp(what, "mqtt.user")) {
		if (strlen(value) > 64 || !printable(value)) { reply("Error: at most 64 characters"); return; }
		saved(settings::save_string("muser", s.mqtt_user, sizeof(s.mqtt_user), value));
		return;
	}
	if (!strcmp(what, "mqtt.pass")) {
		if (strlen(value) > 64 || !printable(value)) { reply("Error: at most 64 characters"); return; }
		saved(settings::save_string("mpass", s.mqtt_pass, sizeof(s.mqtt_pass), value));
		return;
	}
	if (!strcmp(what, "mqtt.prefix")) {
		if (strlen(value) > 64 || !valid_prefix(value)) {
			reply("Error: a topic prefix like rradmon/v1: no spaces, + or #, no leading or trailing /");
			return;
		}
		saved(settings::save_string("mprefix", s.mqtt_prefix, sizeof(s.mqtt_prefix), value));
		return;
	}
	if (!strcmp(what, "radio")) {
		char* f[4];
		double mhz, khz;
		long sf, cr;
		char buf[64];
		snprintf(buf, sizeof(buf), "%s", value);
		if (split(buf, f, 4) != 4 || !parse_double(f[0], mhz) || !parse_double(f[1], khz) ||
			!parse_long(f[2], sf) || !parse_long(f[3], cr)) {
			reply("Error: set radio <MHz>,<kHz>,<SF>,<CR>, e.g. 925.875,250,9,5");
			return;
		}
		RadioConfig c = {};
		c.freq_hz = (uint32_t)lround(mhz * 1e6);
		c.bandwidth_hz = (uint32_t)lround(khz * 1000);
		c.sf = sf;
		c.cr = cr;
		c.power_dbm = 0;
		c.sync_word = s.sync;
		c.preamble_len = s.preamble;
		if (mhz <= 0 || khz <= 0 || sf < 0 || sf > 255 || cr < 0 || cr > 255 ||
			(radio && !radio->config_supported(c))) {
			reply("Error: %s cannot do that frequency, bandwidth, SF or CR", radio ? radio->chip_name() : "the radio");
			return;
		}
		saved(settings::save_radio(c.freq_hz, c.bandwidth_hz, c.sf, c.cr));
		return;
	}
	if (!strcmp(what, "sync")) {
		long v;
		if (!parse_long(value, v, 16) || v < 0 || v > 0xff) { reply("Error: set sync <hex>, e.g. 12"); return; }
		saved(settings::save_sync(v));
		return;
	}
	if (!strcmp(what, "preamble")) {
		long v;
		if (!parse_long(value, v) || v < 6 || v > 65535) { reply("Error: set preamble <symbols>, e.g. 18"); return; }
		saved(settings::save_preamble(v));
		return;
	}
	if (!strcmp(what, "rxboost")) {
		if (strcmp(value, "on") && strcmp(value, "off")) { reply("Error: set rxboost on|off"); return; }
		saved(settings::save_rx_boost(!strcmp(value, "on")));
		return;
	}
	if (!strcmp(what, "position")) {
		if (!strcmp(value, "off")) { saved(settings::save_position(false, 0, 0)); return; }
		char* f[2];
		double lat, lon;
		char buf[64];
		snprintf(buf, sizeof(buf), "%s", value);
		if (split(buf, f, 2) != 2 || !parse_double(f[0], lat) || !parse_double(f[1], lon) ||
			fabs(lat) > 90 || fabs(lon) > 180) {
			reply("Error: set position <lat>,<lon> in decimal degrees, or off");
			return;
		}
		saved(settings::save_position(true, lat, lon));
		return;
	}
	if (!strcmp(what, "chan")) {
		long v;
		char buf[16];
		snprintf(buf, sizeof(buf), "%s", value);
		size_t n = strlen(buf);
		bool minutes = n && buf[n - 1] == 'm';
		if (minutes) buf[n - 1] = 0;
		if (!parse_long(buf, v)) v = -1;
		else if (minutes) v *= 60;
		if (v < settings::CHAN_INTERVAL_MIN_S || v > settings::CHAN_INTERVAL_MAX_S) {
			reply("Error: set chan <seconds>, 60 to 600 (or 1m to 10m)");
			return;
		}
		saved(settings::save_chan_interval(v));
		return;
	}
	if (!strcmp(what, "display")) {
		long v;
		if (!strcmp(value, "on")) v = 0;
		else if (!strcmp(value, "off")) v = -1;
		else if (!parse_long(value, v) || v < 1 || v > settings::DISPLAY_MAX_MIN) {
			reply("Error: set display <minutes> (1 to 1440), on or off");
			return;
		}
		saved(settings::save_display(v));
		return;
	}
	reply("Error: unknown setting '%s' (type help)", what);
}

// ─── Dispatch ───────────────────────────────────────────────
static void run(char* text) {
	// Trim
	while (*text == ' ') text++;
	size_t n = strlen(text);
	while (n && text[n - 1] == ' ') text[--n] = 0;
	if (!n) return;

	char* cmd = text;
	char* rest = strchr(text, ' ');
	if (rest) {
		*rest++ = 0;
		while (*rest == ' ') rest++;
	}
	if (strcmp(cmd, "reset")) reset_armed = false;

	if (!strcmp(cmd, "help") || !strcmp(cmd, "?")) cmd_help();
	else if (!strcmp(cmd, "show")) cmd_show();
	else if (!strcmp(cmd, "status")) { if (status_fn) status_fn(Serial); }
	else if (!strcmp(cmd, "screen")) display::print_text(Serial);
	else if (!strcmp(cmd, "ver") || !strcmp(cmd, "version")) {
		reply("Rrobs %s on %s, radio %s", RROBS_VERSION, BOARD_NAME, radio ? radio->chip_name() : "none");
	} else if (!strcmp(cmd, "set")) {
		if (!rest || !*rest) { reply("Error: set <setting> <value> (type help)"); return; }
		// The value is the rest of the line, so names and passwords may contain spaces
		char* arg = strchr(rest, ' ');
		if (arg) *arg++ = 0;
		cmd_set(rest, arg);
	} else if (!strcmp(cmd, "log")) {
		if (rest && !strcmp(rest, "on")) log_rx = true;
		else if (rest && !strcmp(rest, "off")) log_rx = false;
		else { reply("Error: log on|off"); return; }
		reply("Frame log %s", log_rx ? "on" : "off");
	} else if (!strcmp(cmd, "reboot")) {
		reply("Rebooting");
		Serial.flush();
		delay(100);
		board.reboot();
	} else if (!strcmp(cmd, "reset")) {
		if (!reset_armed) {
			reset_armed = true;
			reply("This deletes all saved settings, including Wi-Fi and broker. Type reset again to confirm.");
			return;
		}
		reset_armed = false;
		if (settings::reset()) reply("Settings deleted. Type reboot to start from the defaults.");
		else reply("Error: could not delete the settings");
	} else {
		reply("Error: unknown command '%s' (type help)", cmd);
	}
}

void poll() {
	while (Serial.available()) {
		char c = Serial.read();
		if (c == '\r' || c == '\n') {
			// CR LF counts once
			bool second = (c == '\n' && last_char == '\r');
			last_char = c;
			if (second) continue;
			Serial.print("\r\n");
			line[line_len] = 0;
			run(line);
			line_len = 0;
			continue;
		}
		last_char = c;
		if (c == 0x08 || c == 0x7f) {
			if (line_len) {
				line_len--;
				Serial.print("\b \b");
			}
			continue;
		}
		if ((unsigned char)c < 0x20) continue;
		if (line_len >= LINE_MAX_LEN) continue;
		line[line_len++] = c;
		Serial.print(typing_secret() ? '*' : c);
	}
}

}
