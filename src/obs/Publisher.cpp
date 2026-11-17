#include "obs/Publisher.h"

#include <sys/time.h>
#include <time.h>

#include <WiFi.h>
#include <mbedtls/base64.h>
#include "log/Log.h"

static const char* TAG_FMT = "[mqtt] ";

bool Publisher::begin(const PublisherConfig& cfg) {
	_cfg = cfg;
	_started_ms = millis();
	snprintf(_network, sizeof(_network), "%lu-%lu-%u-%u", (unsigned long)cfg.freq_hz,
		(unsigned long)cfg.bw_hz, cfg.sf, cfg.cr);
	topic(_will_topic, sizeof(_will_topic), "status");
	snprintf(_will, sizeof(_will), "{\"v\":1,\"observer\":\"%s\",\"online\":false}", cfg.observer);

	esp_mqtt_client_config_t mc = {};
	mc.uri = cfg.uri;
	mc.client_id = cfg.observer;
	if (cfg.user && cfg.user[0]) mc.username = cfg.user;
	if (cfg.password && cfg.password[0]) mc.password = cfg.password;
	mc.lwt_topic = _will_topic;
	mc.lwt_msg = _will;
	mc.lwt_msg_len = strlen(_will);
	mc.lwt_qos = 1;
	mc.lwt_retain = 1;
	mc.keepalive = 30;
	mc.buffer_size = 1024;
	mc.out_buffer_size = 1024;
	mc.reconnect_timeout_ms = 5000;
	_client = esp_mqtt_client_init(&mc);
	if (!_client) return false;
	esp_mqtt_client_register_event(_client, (esp_mqtt_event_id_t)ESP_EVENT_ANY_ID, on_event, this);
	return esp_mqtt_client_start(_client) == ESP_OK;
}

void Publisher::on_event(void* arg, esp_event_base_t, int32_t id, void* data) {
	Publisher* p = static_cast<Publisher*>(arg);
	switch ((esp_mqtt_event_id_t)id) {
	case MQTT_EVENT_CONNECTED:
		p->_connected = true;
		rlog::printf("%sconnected to %s as %s\n", TAG_FMT, p->_cfg.uri, p->_cfg.observer);
		p->status(p->_last_rx, p->_last_err, p->_last_mv);
		break;
	case MQTT_EVENT_DISCONNECTED:
		if (p->_connected) rlog::printf("%sdisconnected, retrying\n", TAG_FMT);
		p->_connected = false;
		break;
	case MQTT_EVENT_ERROR: {
		esp_mqtt_event_handle_t e = static_cast<esp_mqtt_event_handle_t>(data);
		if (!e || !e->error_handle) break;
		if (e->error_handle->error_type == MQTT_ERROR_TYPE_CONNECTION_REFUSED)
			rlog::printf("%sbroker refused the connection (code %d): check user and password\n",
				TAG_FMT, e->error_handle->connect_return_code);
		else if (e->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT)
			rlog::printf("%scannot reach the broker at %s: check the address, firewall, and that this "
				"Wi-Fi network can reach it (guest networks are often isolated)\n", TAG_FMT, p->_cfg.uri);
		break;
	}
	default:
		break;
	}
}

void Publisher::topic(char* out, size_t n, const char* kind) const {
	snprintf(out, n, "%s/%s/%s/%s", _cfg.prefix, _network, _cfg.observer, kind);
}

int Publisher::timestamp(char* out, size_t n) {
	struct timeval tv;
	gettimeofday(&tv, nullptr);
	if (tv.tv_sec < 1700000000) return 0;  // clock not set by NTP yet
	struct tm tm;
	gmtime_r(&tv.tv_sec, &tm);
	return snprintf(out, n, "%04d-%02d-%02dT%02d:%02d:%02d.%03ldZ", tm.tm_year + 1900, tm.tm_mon + 1,
		tm.tm_mday, tm.tm_hour, tm.tm_min, tm.tm_sec, (long)(tv.tv_usec / 1000));
}

int Publisher::radio_json(char* out, size_t n) const {
	return snprintf(out, n, "{\"freq_hz\":%lu,\"bw_hz\":%lu,\"sf\":%u,\"cr\":%u,\"sync\":%u}",
		(unsigned long)_cfg.freq_hz, (unsigned long)_cfg.bw_hz, _cfg.sf, _cfg.cr, _cfg.sync);
}

bool Publisher::publish(const char* kind, const char* json, int len, int qos, bool retain) {
	if (!_client || !_connected) {
		_stats.dropped++;
		return false;
	}
	char t[160];
	topic(t, sizeof(t), kind);
	int id = esp_mqtt_client_publish(_client, t, json, len, qos, retain);
	if (id < 0) {
		_stats.dropped++;
		return false;
	}
	_stats.published++;
	return true;
}

void Publisher::rx(const uint8_t* frame, size_t len, float rssi, float snr) {
	// Before begin() there is no observer id or client (Wi-Fi not up yet, or
	// no broker set); a frame then is simply not published
	if (!_client) return;
	// The seq counts every frame offered, published or not, so Rradmon sees
	// frames lost while the broker was unreachable as gaps.
	uint64_t seq = ++_seq;
	char b64[360];
	size_t b64len = 0;
	if (mbedtls_base64_encode((unsigned char*)b64, sizeof(b64), &b64len, frame, len) != 0) return;
	b64[b64len] = 0;
	// No radio settings: the topic's network and the status carry them.
	char ts[32];
	int have_ts = timestamp(ts, sizeof(ts));
	char json[640];
	int n = snprintf(json, sizeof(json),
		"{\"v\":1,\"observer\":\"%s\",\"seq\":%llu,%s%s%s\"rssi\":%.1f,\"snr\":%.2f,"
		"\"len\":%u,\"frame\":\"%s\"}",
		_cfg.observer, (unsigned long long)seq,
		have_ts ? "\"t_obs\":\"" : "", have_ts ? ts : "", have_ts ? "\"," : "",
		rssi, snr, (unsigned)len, b64);
	if (n > 0 && n < (int)sizeof(json)) publish("rx", json, n, 1, false);
}

void Publisher::chan(float util_short, float util_long, float rssi, float noise_floor) {
	if (!_client) return;
	char ts[32];
	int have_ts = timestamp(ts, sizeof(ts));
	char json[320];
	int n = snprintf(json, sizeof(json),
		"{\"v\":1,\"observer\":\"%s\",%s%s%s\"airtime_s\":0,\"airtime_l\":0,\"util_s\":%.2f,"
		"\"util_l\":%.2f,\"rssi\":%.1f,\"noise_floor\":%.1f}",
		_cfg.observer, have_ts ? "\"t_obs\":\"" : "", have_ts ? ts : "", have_ts ? "\"," : "",
		util_short, util_long, rssi, noise_floor);
	if (n > 0 && n < (int)sizeof(json)) publish("chan", json, n, 0, false);
}

void Publisher::status(uint32_t rx_frames, uint32_t rx_errors, uint16_t battery_mv) {
	if (!_client) return;
	_last_rx = rx_frames;
	_last_err = rx_errors;
	_last_mv = battery_mv;
	char ts[32], radio[96], pos[64] = "";
	int have_ts = timestamp(ts, sizeof(ts));
	radio_json(radio, sizeof(radio));
	if (_cfg.has_position) snprintf(pos, sizeof(pos), "\"lat\":%.6f,\"lon\":%.6f,", _cfg.lat, _cfg.lon);
	char json[640];
	int n = snprintf(json, sizeof(json),
		"{\"v\":1,\"observer\":\"%s\",\"online\":true,\"fw\":\"%s\",\"sw\":\"rrobs %s\",\"radio\":%s,%s"
		"\"uptime_s\":%lu,%s%s%s\"rx_frames\":%lu,\"rx_errors\":%lu,\"mqtt_dropped\":%lu,\"battery_mv\":%u,"
		"\"rssi_wifi\":%d}",
		_cfg.observer, _cfg.firmware, RROBS_VERSION, radio, pos,
		(unsigned long)((millis() - _started_ms) / 1000),
		have_ts ? "\"t_obs\":\"" : "", have_ts ? ts : "", have_ts ? "\"," : "",
		(unsigned long)rx_frames, (unsigned long)rx_errors, (unsigned long)_stats.dropped,
		battery_mv, (int)WiFi.RSSI());
	if (n > 0 && n < (int)sizeof(json)) publish("status", json, n, 1, true);
}
