#include "log/Log.h"

#include <stdarg.h>

namespace rlog {

volatile bool quiet = false;

void printf(const char* fmt, ...) {
	if (quiet) return;
	char buf[256];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	if (!quiet) Serial.print(buf);
}

void println(const char* text) {
	if (quiet) return;
	Serial.println(text);
}

}
