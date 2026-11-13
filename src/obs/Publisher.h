// Publisher: Rradmon observer messages v1 over MQTT.
//
// Topics: <prefix>/<freq>-<bw>-<sf>-<cr>/<observer>/{rx,chan,status}.
// rx and status are QoS 1, status is retained and is also the last will
// ("online": false). See Rradmon docs/spec-v0.md §5.

#pragma once

#include <Arduino.h>
#include <mqtt_client.h>

struct PublisherConfig {
	const char* uri;
	const char* user;
	const char* password;
	const char* prefix;
	const char* observer;
	uint32_t freq_hz, bw_hz;
	uint8_t  sf, cr, sync;
	const char* firmware;   // board and radio, e.g. "Heltec V3 SX1262"
	bool     has_position;
	double   lat, lon;
};

struct PublisherStats {
	uint32_t published = 0;
	uint32_t dropped = 0;   // not connected, or the client refused it
};

class Publisher {
public:
	bool begin(const PublisherConfig& cfg);
	bool connected() const { return _connected; }

	// One raw LoRa frame, including the RNode header byte
	void rx(const uint8_t* frame, size_t len, float rssi, float snr);
	void chan(float util_short, float util_long, float rssi, float noise_floor);
	// Retained status; call about once a minute. Extra counters help diagnose
	// an observer from the broker alone (Rradmon ignores unknown fields).
	void status(uint32_t rx_frames, uint32_t rx_errors, uint16_t battery_mv);

	const PublisherStats& stats() const { return _stats; }

private:
	static void on_event(void* arg, esp_event_base_t base, int32_t id, void* data);
	bool publish(const char* kind, const char* json, int len, int qos, bool retain);
	void topic(char* out, size_t n, const char* kind) const;
	static int timestamp(char* out, size_t n);   // RFC 3339 UTC, or 0 if no clock yet
	int radio_json(char* out, size_t n) const;

	PublisherConfig _cfg = {};
	esp_mqtt_client_handle_t _client = nullptr;
	volatile bool _connected = false;
	uint64_t _seq = 0;
	uint32_t _started_ms = 0;
	char _network[48] = {};
	char _will_topic[160] = {};
	char _will[160] = {};
	PublisherStats _stats;
	// Last status counters, republished as "online" on every (re)connect
	uint32_t _last_rx = 0, _last_err = 0;
	uint16_t _last_mv = 0;
};
