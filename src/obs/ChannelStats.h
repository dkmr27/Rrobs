// ChannelStats: noise floor and channel utilisation, measured by sampling the
// radio's instantaneous RSSI, in the spirit of RNode's CMD_STAT_CHTM report.
//
// A sample is "busy" when the radio is receiving a frame, or when the RSSI is
// well above the noise floor (someone transmitting that we cannot decode).
// Utilisation is the busy fraction over the last minute (short) and the last
// hour (long). An observer never transmits, so its own airtime is always 0.

#pragma once

#include <stdint.h>

class ChannelStats {
public:
	// dB above the noise floor that counts as a busy channel
	static constexpr float BUSY_MARGIN_DB = 12.0f;

	void sample(uint32_t now_ms, bool receiving, float rssi);

	bool  ready() const { return _have_floor && _samples_total > 50; }
	float noise_floor() const { return _floor; }
	float last_rssi() const { return _last_rssi; }
	float util_short() const;   // percent, last 60 s
	float util_long() const;    // percent, last 60 min

private:
	void roll_second(uint32_t sec);

	bool     _have_floor = false;
	float    _floor = 0;
	float    _last_rssi = 0;
	uint32_t _samples_total = 0;

	// Per-second counts for the current second, then rings of seconds and minutes
	uint32_t _sec = 0;
	uint16_t _cur_busy = 0, _cur_total = 0;
	uint16_t _s_busy[60] = {}, _s_total[60] = {};
	uint32_t _m_busy[60] = {}, _m_total[60] = {};
};
