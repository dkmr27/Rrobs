// Cli: the serial console. Line-based commands to show and change the
// settings (stored in flash, applied at the next boot) and to see status.
// Type `help` for the list.

#pragma once

#include <Arduino.h>

class Radio;

namespace cli {
	// `radio` checks new radio settings against the chip; `status` prints the
	// live state for the `status` command (may be null)
	void begin(Radio* radio, void (*status)(Print& out));
	// Reads and runs whatever has arrived on the serial port; call from loop()
	void poll();

	// Print a line per received frame (`log on|off`; not stored)
	extern bool log_rx;
}
