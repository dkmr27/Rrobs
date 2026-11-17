// Log: Rrobs' own log lines on the serial port. They stop while a host is
// attached over USB (host mode), when the port carries KISS frames only.

#pragma once

#include <Arduino.h>

namespace rlog {
	// While true nothing is written (set by host mode)
	extern volatile bool quiet;

	void printf(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
	void println(const char* text);
}
