#include "console/Cli.h"

#include <stdarg.h>
#include <stdlib.h>
#include <string.h>

#include "board/Board.h"
#include "display/Display.h"
#include "host/Host.h"
#include "net/Web.h"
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
	settings::attach_radio(r);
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

// Passwords are echoed as '*' while typed, and never printed back
static const char* const SECRET_PREFIXES[] = { "set wifi.pass ", "set mqtt.pass ", "set web.pass " };

static bool typing_secret() {
	for (const char* p : SECRET_PREFIXES) {
		size_t n = strlen(p);
		if (line_len > n && !strncmp(line, p, n)) return true;
	}
	return false;
}

static const char* set_or_not(const char* s) { return s[0] ? "set" : "not set"; }
static const char* or_none(const char* s) { return s[0] ? s : "(none)"; }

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
	reply("web.pass     %s", set_or_not(s.web_pass));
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
	reply("setup                       open the setup Wi-Fi network (as holding PRG for 5 s does)");
	reply("set id <id>                 observer id: letters, digits . _ - (default: from the MAC)");
	reply("set id default              back to the default id");
	reply("set wifi.ssid <name>        Wi-Fi network (2.4 GHz); empty: no Wi-Fi");
	reply("set wifi.pass <password>    Wi-Fi password; empty for an open network");
	reply("set mqtt.uri <uri>          broker: mqtt://host:1883, mqtts://, ws://, wss://; empty: no MQTT");
	reply("set mqtt.user <user>        broker user name; empty for none");
	reply("set mqtt.pass <password>    broker password; empty for none");
	reply("set mqtt.prefix <prefix>    topic prefix (default rradmon/v1)");
	reply("set web.pass <password>     web page password on the network; empty: page is read-only");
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
	char err[160];
	if (settings::set(what, arg ? arg : "", false, err, sizeof(err))) reply("Saved. Type reboot to apply.");
	else reply("Error: %s (type help)", err);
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
	else if (!strcmp(cmd, "setup")) web::start_setup();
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
		// KISS frames from a host share the port with typed commands
		if (host::feed((uint8_t)c)) continue;
		// Typing ends host mode, so the reply can be seen
		if (host::attached()) host::detach();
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
