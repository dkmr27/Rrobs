#include "net/Web.h"

#include <DNSServer.h>
#include <ESPmDNS.h>
#include <WebServer.h>
#include <WiFi.h>
#include <esp_mac.h>
#include <dhcpserver/dhcpserver.h>
#include <esp_netif.h>
#include <esp_random.h>

#include "board/Board.h"
#include "log/Log.h"
#include "settings/Settings.h"

namespace web {

static const uint32_t SETUP_TIMEOUT_MS = 30UL * 60 * 1000;
static const char* const ADMIN_USER = "admin";

static WebServer server(80);
static DNSServer dns;
static bool server_up = false;
static bool setup_on = false;
static uint32_t setup_since = 0;
static char ap_ssid[33] = "";
static char ap_pass[9] = "";
static char mdns_host[64] = "";
static char token[17] = "";          // per boot; every form carries it
static void (*status_fn)(Print&) = nullptr;
static uint32_t reboot_at = 0;
static String scan_options;           // <option>s of the networks seen when setup started

// ─── Helpers ────────────────────────────────────────────────
class StringPrint : public Print {
public:
	String s;
	size_t write(uint8_t c) override { s += (char)c; return 1; }
	size_t write(const uint8_t* b, size_t n) override { s.concat((const char*)b, n); return n; }
};

static String esc(const char* in) {
	String out;
	for (; *in; in++) {
		switch (*in) {
		case '&': out += "&amp;"; break;
		case '<': out += "&lt;"; break;
		case '>': out += "&gt;"; break;
		case '"': out += "&quot;"; break;
		case '\'': out += "&#39;"; break;
		default: out += *in;
		}
	}
	return out;
}

static String esc(const String& s) { return esc(s.c_str()); }

// The request came in over the setup network
static bool via_setup() {
	return setup_on && server.client().localIP() == WiFi.softAPIP();
}

// Settings may be changed: over the setup network, or with the web password
static bool may_change() {
	if (via_setup()) return true;
	const char* pass = settings::current.web_pass;
	if (!pass[0]) return false;
	if (!server.authenticate(ADMIN_USER, pass)) {
		server.requestAuthentication(BASIC_AUTH, "Rrobs");
		return false;
	}
	return true;
}

static const char* const STYLE =
	"<style>"
	":root{color-scheme:light dark;--fg:#1d1d1f;--bg:#fff;--mut:#666;--line:#ddd;--acc:#0a66c2;--err:#b00020}"
	"@media(prefers-color-scheme:dark){:root{--fg:#e8e8e8;--bg:#16181c;--mut:#9a9a9a;--line:#333;--acc:#5aa0f0;--err:#ff7a85}}"
	"body{font:15px/1.4 system-ui,sans-serif;color:var(--fg);background:var(--bg);margin:0 auto;max-width:640px;padding:16px}"
	"h1{font-size:20px;margin:0 0 4px}h2{font-size:16px;margin:20px 0 6px;border-bottom:1px solid var(--line);padding-bottom:4px}"
	"pre{background:rgba(127,127,127,.12);padding:10px;border-radius:6px;overflow-x:auto;font-size:13px}"
	"label{display:block;margin:8px 0 2px;font-weight:600}input,select{font:inherit;width:100%;box-sizing:border-box;"
	"padding:6px 8px;border:1px solid var(--line);border-radius:6px;background:var(--bg);color:var(--fg)}"
	".row{display:flex;gap:8px}.row>div{flex:1;min-width:0}.mut{color:var(--mut);font-size:13px;margin:2px 0}"
	".chk{display:flex;align-items:center;gap:6px;font-weight:400}.chk input{width:auto}"
	"button{font:inherit;padding:8px 16px;border:0;border-radius:6px;background:var(--acc);color:#fff;margin:14px 8px 0 0;cursor:pointer}"
	".err{color:var(--err);font-weight:600}.ok{color:var(--acc);font-weight:600}a{color:var(--acc)}"
	"</style>";

static String page_start(const char* title) {
	String h = F("<!doctype html><html><head><meta charset=utf-8>"
		"<meta name=viewport content='width=device-width,initial-scale=1'><title>");
	h += esc(title);
	h += "</title>";
	h += STYLE;
	h += "</head><body>";
	return h;
}

static void send_page(int code, const String& body) {
	server.sendHeader("Cache-Control", "no-store");
	server.send(code, "text/html; charset=utf-8", body);
}

static String observer() {
	char id[65];
	settings::observer_id(settings::current, id, sizeof(id));
	return String(id);
}

// Requests over the setup network are logged, to see where setup gets stuck
static void log_request() {
	if (!via_setup()) return;
	rlog::printf("Web: %s %s from %s\n", server.method() == HTTP_POST ? "POST" : "GET", server.uri().c_str(),
		server.client().remoteIP().toString().c_str());
}

// ─── Status page ────────────────────────────────────────────
static void handle_status() {
	log_request();
	if (via_setup()) { server.sendHeader("Location", "/settings"); server.send(302); return; }
	String h = page_start("Rrobs");
	h += "<h1>" + esc(observer()) + "</h1><p class=mut>Rrobs " RROBS_VERSION " on " BOARD_NAME "</p>";
	StringPrint sp;
	if (status_fn) status_fn(sp);
	h += "<pre>" + esc(sp.s) + "</pre>";
	h += "<p><a href=/settings>Settings</a></p></body></html>";
	send_page(200, h);
}

// ─── Settings page ──────────────────────────────────────────
// The text the console would show for each setting, as the form's values
static String radio_text(const Settings& s) {
	char b[48];
	snprintf(b, sizeof(b), "%.3f,%g,%u,%u", s.freq_hz / 1e6, s.bw_hz / 1000.0, s.sf, s.cr);
	return String(b);
}

// After a rejected save the form shows what was typed, not the saved values
static bool echo_form = false;

static String input(const char* name, const char* label, const String& saved, const char* help,
	const char* attrs = "") {
	String value = echo_form && server.hasArg(name) ? server.arg(name) : saved;
	String h = "<label for=" + String(name) + ">" + label + "</label><input id=" + name + " name=" + name +
		" value=\"" + esc(value) + "\" " + attrs + ">";
	if (help && *help) h += "<p class=mut>" + String(help) + "</p>";
	return h;
}

// A password field: never filled in; empty leaves it unchanged
static String secret(const char* name, const char* label, const char* current, const char* help) {
	String h = "<label for=" + String(name) + ">" + label + "</label><input id=" + name + " name=" + name +
		" type=password autocomplete=new-password placeholder=\"" + (current[0] ? "set, leave empty to keep" : "not set") + "\">";
	if (current[0]) h += "<label class=chk><input type=checkbox name=" + String(name) + "_clear value=1> clear it</label>";
	if (help && *help) h += "<p class=mut>" + String(help) + "</p>";
	return h;
}

static String select_num(const char* name, const char* label, int from, int to, int current, const char* prefix) {
	if (echo_form && server.hasArg(name)) current = server.arg(name).toInt();
	String h = "<label for=" + String(name) + ">" + label + "</label><select id=" + name + " name=" + name + ">";
	for (int v = from; v <= to; v++) {
		h += "<option value=" + String(v) + (v == current ? " selected>" : ">") + prefix + String(v) + "</option>";
	}
	return h + "</select>";
}

static void settings_page(int code, const String& message, bool is_error) {
	const Settings& s = settings::stored;
	String h = page_start("Rrobs settings");
	h += "<h1>" + esc(observer()) + "</h1>";
	if (via_setup()) h += "<p class=mut>Setup mode. Save, then reboot to join your network.</p>";
	else h += "<p class=mut><a href=/>Status</a></p>";
	if (message.length()) h += String("<p class=") + (is_error ? "err" : "ok") + ">" + message + "</p>";
	if (settings::pending && !is_error)
		h += "<form method=post action=/reboot><input type=hidden name=token value=" + String(token) +
			"><p>Saved changes apply at the next reboot. <button>Reboot now</button></p></form>";

	h += "<form method=post action=/settings><input type=hidden name=token value=" + String(token) + ">";

	h += "<h2>Wi-Fi</h2>";
	h += input("wifi.ssid", "Network", s.wifi_ssid, "2.4 GHz only", "list=nets autocomplete=off maxlength=32");
	if (scan_options.length()) h += "<datalist id=nets>" + scan_options + "</datalist>";
	h += secret("wifi.pass", "Password", s.wifi_pass, "Empty for an open network");

	h += "<h2>Broker</h2>";
	h += input("mqtt.uri", "URI", s.mqtt_uri, "mqtt://host:1883, mqtts://, ws:// or wss://; empty: no MQTT",
		"autocomplete=off");
	h += input("mqtt.user", "User", s.mqtt_user, "", "autocomplete=off");
	h += secret("mqtt.pass", "Password", s.mqtt_pass, "");
	h += input("mqtt.prefix", "Topic prefix", s.mqtt_prefix, "", "autocomplete=off");

	h += "<h2>Radio</h2><div class=row><div>";
	char f[16];
	snprintf(f, sizeof(f), "%.3f", s.freq_hz / 1e6);
	h += input("freq", "Frequency (MHz)", f, "", "inputmode=decimal");
	h += "</div><div>";
	snprintf(f, sizeof(f), "%g", s.bw_hz / 1000.0);
	h += input("bw", "Bandwidth (kHz)", f, "", "inputmode=decimal");
	h += "</div></div><div class=row><div>";
	h += select_num("sf", "Spreading factor", 5, 12, s.sf, "SF");
	h += "</div><div>";
	h += select_num("cr", "Coding rate", 5, 8, s.cr, "4/");
	h += "</div></div><div class=row><div>";
	snprintf(f, sizeof(f), "%02x", s.sync);
	h += input("sync", "Sync word (hex)", f, "Reticulum: 12");
	h += "</div><div>";
	h += input("preamble", "Preamble (symbols)", String(s.preamble), "Reticulum: 18", "inputmode=numeric");
	h += "</div></div>";
	h += String("<label class=chk><input type=checkbox name=rxboost value=on") + ((echo_form ? server.hasArg("rxboost") : s.rx_boost) ? " checked" : "") +
		"> Boosted receive gain (SX126x)</label>";

	h += "<h2>Observer</h2>";
	char id[65];
	settings::observer_id(settings::defaults(), id, sizeof(id));
	String id_help = String("Letters, digits, . _ -; empty for the default, ") + id;
	h += input("id", "Observer id", s.id, id_help.c_str(), "autocomplete=off maxlength=64");
	h += "<div class=row><div>";
	h += input("lat", "Latitude", s.has_position ? String(s.lat, 6) : String(), "", "inputmode=decimal");
	h += "</div><div>";
	h += input("lon", "Longitude", s.has_position ? String(s.lon, 6) : String(), "", "inputmode=decimal");
	h += "</div></div><p class=mut>Published in the observer's status; both empty for none.</p>";
	h += input("chan", "Channel report interval (s)", String(s.chan_interval_s), "60 to 600", "inputmode=numeric");
	String disp = s.display_min < 0 ? String("off") : s.display_min == 0 ? String("on") : String(s.display_min);
	h += input("display", "Display", disp, "Minutes the screen stays on after a button press, or on, or off");

	h += "<h2>This page</h2>";
	h += secret("web.pass", "Web password", s.web_pass,
		"Needed (user admin) to change settings from your network; empty: settings only in setup mode");

	h += "<button>Save</button></form></body></html>";
	send_page(code, h);
}

static void handle_settings_get() {
	log_request();
	if (!via_setup() && !settings::current.web_pass[0]) {
		String h = page_start("Rrobs settings");
		h += "<h1>" + esc(observer()) + "</h1><p>Settings can't be changed from the network until a web "
			"password is set: on the console (<code>set web.pass</code>) or in setup mode (hold the PRG "
			"button for 5 seconds).</p><p><a href=/>Status</a></p></body></html>";
		send_page(403, h);
		return;
	}
	if (!may_change()) return;
	settings_page(200, "", false);
}

// One change to make: a setting's console name and its new text
struct Change { String name, value; };

static void handle_settings_post() {
	log_request();
	if (!via_setup() && !settings::current.web_pass[0]) { server.send(403, "text/plain", "no web password set"); return; }
	if (!may_change()) return;
	if (server.arg("token") != token) { settings_page(400, "The page was out of date; nothing was saved. Try again.", true); return; }

	const Settings& s = settings::stored;
	Change changes[20];
	int n = 0;
	auto text = [&](const char* name, const String& now) {
		if (!server.hasArg(name)) return;
		String v = server.arg(name);
		v.trim();
		if (v != now) changes[n++] = { name, v };
	};
	auto pass = [&](const char* name) {
		String clear = String(name) + "_clear";
		if (server.hasArg(clear)) changes[n++] = { name, "" };
		else if (server.arg(name).length()) changes[n++] = { name, server.arg(name) };
	};
	text("wifi.ssid", s.wifi_ssid);
	pass("wifi.pass");
	text("mqtt.uri", s.mqtt_uri);
	text("mqtt.user", s.mqtt_user);
	pass("mqtt.pass");
	text("mqtt.prefix", s.mqtt_prefix);
	pass("web.pass");
	text("id", s.id);
	// Composite settings, compared with how the form shows them
	char f[16];
	String radio = server.arg("freq") + "," + server.arg("bw") + "," + server.arg("sf") + "," + server.arg("cr");
	radio.replace(" ", "");
	if (radio != radio_text(s)) changes[n++] = { "radio", radio };
	snprintf(f, sizeof(f), "%02x", s.sync);
	text("sync", f);
	text("preamble", String(s.preamble));
	String boost = server.hasArg("rxboost") ? "on" : "off";
	if (boost != (s.rx_boost ? "on" : "off")) changes[n++] = { "rxboost", boost };
	String lat = server.arg("lat"), lon = server.arg("lon");
	lat.trim();
	lon.trim();
	String pos = (lat.length() || lon.length()) ? lat + "," + lon : String("off");
	String pos_now = s.has_position ? String(s.lat, 6) + "," + String(s.lon, 6) : String("off");
	if (pos != pos_now) changes[n++] = { "position", pos };
	text("chan", String(s.chan_interval_s));
	text("display", s.display_min < 0 ? String("off") : s.display_min == 0 ? String("on") : String(s.display_min));

	// Check them all first, so a form with a mistake saves nothing
	String errors;
	char err[160];
	for (int i = 0; i < n; i++) {
		if (!settings::set(changes[i].name.c_str(), changes[i].value.c_str(), true, err, sizeof(err)))
			errors += esc(err) + "<br>";
	}
	if (errors.length()) {
		echo_form = true;
		settings_page(400, "Nothing was saved: " + errors, true);
		echo_form = false;
		return;
	}
	if (n == 0) { settings_page(200, "No changes.", false); return; }
	for (int i = 0; i < n; i++) {
		if (!settings::set(changes[i].name.c_str(), changes[i].value.c_str(), false, err, sizeof(err))) {
			settings_page(500, esc(err), true);
			return;
		}
	}
	rlog::printf("Web: %d setting%s saved\n", n, n == 1 ? "" : "s");
	settings_page(200, String(n) + (n == 1 ? " setting saved." : " settings saved."), false);
}

static void handle_reboot() {
	log_request();
	if (!via_setup() && !settings::current.web_pass[0]) { server.send(403, "text/plain", "no web password set"); return; }
	if (!may_change()) return;
	if (server.arg("token") != token) { settings_page(400, "The page was out of date. Try again.", true); return; }
	String h = page_start("Rrobs");
	h += "<h1>Rebooting</h1><p>";
	const Settings& s = settings::stored;
	if (via_setup() && s.wifi_ssid[0]) {
		char id[65];
		settings::observer_id(s, id, sizeof(id));
		h += "The setup network closes now. Rrobs joins " + esc(s.wifi_ssid) + "; once it is on, reconnect to that "
			"network and find it at its IP address (on the display) or <b>http://" + esc(id) + ".local</b>.";
	} else {
		h += "This takes about 15 seconds. <a href=/>Back to the status page</a>.";
	}
	h += "</p></body></html>";
	send_page(200, h);
	rlog::println("Web: reboot requested");
	reboot_at = millis() + 1000;
}

// Captive portal: any other address on the setup network goes to the settings
static void handle_not_found() {
	log_request();
	if (via_setup()) {
		server.sendHeader("Location", String("http://") + WiFi.softAPIP().toString() + "/settings");
		server.send(302);
		return;
	}
	server.send(404, "text/plain", "not found");
}

// ─── Server, setup network, mDNS ────────────────────────────
static void start_server() {
	if (server_up) return;
	snprintf(token, sizeof(token), "%08lx%08lx", (unsigned long)esp_random(), (unsigned long)esp_random());
	server.on("/", HTTP_GET, handle_status);
	server.on("/settings", HTTP_GET, handle_settings_get);
	server.on("/settings", HTTP_POST, handle_settings_post);
	server.on("/reboot", HTTP_POST, handle_reboot);
	server.onNotFound(handle_not_found);
	server.begin();
	server_up = true;
}

void begin(void (*status)(Print& out)) { status_fn = status; }

// Makes the setup network's DHCP server name Rrobs as the DNS server. The
// Arduino core does not, and without it a phone never finds the setup page by
// itself: it marks the network "no internet" and may send the browser's
// traffic over mobile data instead.
static void offer_dns() {
	esp_netif_t* ap = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
	if (!ap) return;
	esp_netif_dns_info_t info = {};
	info.ip.type = ESP_IPADDR_TYPE_V4;
	info.ip.u_addr.ip4.addr = (uint32_t)WiFi.softAPIP();
	dhcps_offer_t offer = OFFER_DNS;
	esp_netif_dhcps_stop(ap);
	esp_err_t err = esp_netif_set_dns_info(ap, ESP_NETIF_DNS_MAIN, &info);
	if (err == ESP_OK)
		err = esp_netif_dhcps_option(ap, ESP_NETIF_OP_SET, ESP_NETIF_DOMAIN_NAME_SERVER, &offer, sizeof(offer));
	esp_netif_dhcps_start(ap);
	if (err != ESP_OK) rlog::printf("Setup: could not offer DNS (0x%x)\n", err);
}

void start_setup() {
	if (setup_on) return;
	uint8_t mac[6] = {};
	esp_read_mac(mac, ESP_MAC_WIFI_STA);
	snprintf(ap_ssid, sizeof(ap_ssid), "Rrobs-setup-%02X%02X", mac[4], mac[5]);
	snprintf(ap_pass, sizeof(ap_pass), "%08lu", (unsigned long)(esp_random() % 100000000UL));

	bool joined = WiFi.status() == WL_CONNECTED;
	// A station still searching for its network hops channels and takes the
	// setup network with it; stop it until the reboot
	if (!joined) {
		WiFi.setAutoReconnect(false);
		WiFi.disconnect();
	}
	WiFi.mode(joined ? WIFI_AP_STA : WIFI_AP);
	int found = WiFi.scanNetworks();
	scan_options = "";
	for (int i = 0; i < found; i++) {
		String ssid = WiFi.SSID(i);
		if (ssid.length() && scan_options.indexOf("\"" + esc(ssid) + "\"") < 0)
			scan_options += "<option value=\"" + esc(ssid) + "\">";
	}
	WiFi.scanDelete();
	static bool events = false;
	if (!events) {
		events = true;
		WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) { rlog::println("Setup: a device joined"); },
			ARDUINO_EVENT_WIFI_AP_STACONNECTED);
		WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
			rlog::printf("Setup: gave a device %s\n", IPAddress(info.wifi_ap_staipassigned.ip.addr).toString().c_str());
		}, ARDUINO_EVENT_WIFI_AP_STAIPASSIGNED);
		WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t) { rlog::println("Setup: a device left"); },
			ARDUINO_EVENT_WIFI_AP_STADISCONNECTED);
	}
	if (!WiFi.softAP(ap_ssid, ap_pass)) {
		rlog::println("Setup: could not open the setup network");
		return;
	}
	offer_dns();
	dns.start(53, "*", WiFi.softAPIP());
	start_server();
	setup_on = true;
	setup_since = millis();
	rlog::printf("Setup: join Wi-Fi %s, password %s, then open http://%s/\n", ap_ssid, ap_pass,
		WiFi.softAPIP().toString().c_str());
}

static void stop_setup() {
	dns.stop();
	WiFi.softAPdisconnect(true);
	WiFi.mode(WIFI_STA);
	setup_on = false;
	rlog::println("Setup: network closed after 30 minutes");
}

void on_connected() {
	start_server();
	if (mdns_host[0]) return;
	// The observer id as a host name: letters, digits and -
	String host = observer();
	host.toLowerCase();
	for (unsigned i = 0; i < host.length(); i++) {
		char c = host[i];
		if (!isalnum((unsigned char)c) && c != '-') host.setCharAt(i, '-');
	}
	if (host.length() > 63) host = host.substring(0, 63);
	if (!MDNS.begin(host.c_str())) {
		rlog::println("mDNS: could not start");
		return;
	}
	MDNS.addService("http", "tcp", 80);
	snprintf(mdns_host, sizeof(mdns_host), "%s", host.c_str());
	rlog::printf("mDNS: http://%s.local/\n", mdns_host);
}

void loop() {
	if (setup_on) {
		dns.processNextRequest();
		// Left open only while there is no other way in
		if (settings::current.wifi_ssid[0] && millis() - setup_since >= SETUP_TIMEOUT_MS) stop_setup();
	}
	if (server_up) server.handleClient();
	if (reboot_at && (int32_t)(millis() - reboot_at) >= 0) board.reboot();
}

bool setup_active() { return setup_on; }
const char* setup_ssid() { return ap_ssid; }
const char* setup_pass() { return ap_pass; }
const char* mdns_name() { return mdns_host; }
int setup_clients() { return setup_on ? WiFi.softAPgetStationNum() : -1; }

}
