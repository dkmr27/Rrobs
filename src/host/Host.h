// Host: direct use over USB serial, for `rradmon observe -port` (and
// `rradmon run -port`), and for boards without Wi-Fi.
//
// Rrobs answers the part of the RNode host protocol (KISS framing) that
// Rradmon uses: detect, firmware version, platform, MCU, frequency,
// bandwidth, TX power, SF, CR, radio state and promiscuous mode, and it sends
// each frame heard as CMD_STAT_RSSI, CMD_STAT_SNR, CMD_DATA, and a
// CMD_STAT_CHTM channel report each second. It never transmits: data from
// the host is ignored.
//
// KISS frames and console text share the port: a frame starts with FEND
// (0xC0), which typed text never contains. A host counts as attached from
// its first detect request until it sends CMD_LEAVE or someone types a
// console command. While attached Rrobs writes nothing else to the port, and
// does not publish frames or channel reports over MQTT (the host does). The
// radio settings the host sends last until it leaves; they are not saved.

#pragma once

#include <stddef.h>
#include <stdint.h>

#include "radio/Radio.h"

class ChannelStats;

namespace host {
	// `saved` gives the radio settings to go back to when the host leaves
	void begin(Radio* radio, ChannelStats* chan, RadioConfig (*saved)());

	// One byte from the serial port. Returns true when it belongs to a KISS
	// frame, false when it is console input.
	bool feed(uint8_t c);
	// Ends a KISS frame that stopped arriving; call from loop()
	void loop();

	bool attached();
	// Ends host mode (a console command was typed): logs on, saved radio
	void detach();

	// A frame heard, to send to the host
	void frame(const uint8_t* data, size_t len, float rssi, float snr);
}
