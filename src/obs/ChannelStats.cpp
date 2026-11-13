#include "obs/ChannelStats.h"

void ChannelStats::sample(uint32_t now_ms, bool receiving, float rssi) {
	uint32_t sec = now_ms / 1000;
	if (sec != _sec) roll_second(sec);

	bool busy = receiving;
	if (!receiving) {
		_last_rssi = rssi;
		if (!_have_floor) {
			_floor = rssi;
			_have_floor = true;
		} else if (rssi > _floor + BUSY_MARGIN_DB) {
			busy = true;  // energy we are not decoding
		} else {
			// Slow average of quiet samples; falls faster than it rises so a
			// burst of activity does not drag the floor up
			float k = rssi < _floor ? 0.05f : 0.01f;
			_floor += (rssi - _floor) * k;
		}
	}
	if (busy) _cur_busy++;
	_cur_total++;
	_samples_total++;
}

void ChannelStats::roll_second(uint32_t sec) {
	// Close the second just finished (and any skipped, as empty)
	uint32_t steps = _sec == 0 ? 1 : sec - _sec;
	if (steps > 3600) steps = 3600;
	for (uint32_t i = 0; i < steps; i++) {
		uint32_t s = _sec + i;
		uint16_t b = i == 0 ? _cur_busy : 0, t = i == 0 ? _cur_total : 0;
		uint8_t si = s % 60, mi = (s / 60) % 60;
		if (si == 0) { _m_busy[mi] = 0; _m_total[mi] = 0; }  // a new minute starts
		_s_busy[si] = b;
		_s_total[si] = t;
		_m_busy[mi] += b;
		_m_total[mi] += t;
	}
	_sec = sec;
	_cur_busy = _cur_total = 0;
}

float ChannelStats::util_short() const {
	uint32_t b = 0, t = 0;
	for (int i = 0; i < 60; i++) { b += _s_busy[i]; t += _s_total[i]; }
	return t ? 100.0f * b / t : 0;
}

float ChannelStats::util_long() const {
	uint32_t b = 0, t = 0;
	for (int i = 0; i < 60; i++) { b += _m_busy[i]; t += _m_total[i]; }
	return t ? 100.0f * b / t : 0;
}
