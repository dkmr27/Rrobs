// Web: a status page and a settings page over Wi-Fi, a setup Wi-Fi network,
// and the observer's mDNS name (<id>.local).
//
// Setup mode opens a WPA2 network named Rrobs-setup-XXXX with a random
// password shown on the display and the console. Anyone on it may change the
// settings (the password is the protection), and every web address leads to
// the settings page. It starts when no Wi-Fi network is set, or when the PRG
// button is held for 5 seconds, and ends at the next reboot (or after 30
// minutes when the observer is on its network).
//
// On the observer's own network the status page is open to all; the settings
// page asks for user "admin" and the web.pass setting, and is off while that
// is empty. Settings saved here, as on the console, apply at the next reboot.

#pragma once

#include <Arduino.h>

namespace web {
	// `status` prints the live state for the status page
	void begin(void (*status)(Print& out));
	// Serves requests and runs setup mode; call from loop()
	void loop();

	// Opens the setup network (and the web server, if not running yet)
	void start_setup();
	bool setup_active();
	const char* setup_ssid();
	const char* setup_pass();
	// Devices on the setup network, or -1 while it is closed
	int setup_clients();

	// Call when the observer joins its network: starts mDNS and the server
	void on_connected();
	// The mDNS name without ".local", or empty before it is announced
	const char* mdns_name();
}
