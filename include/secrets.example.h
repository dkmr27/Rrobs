// Optional build defaults. Rrobs can be set up entirely on the serial console
// (type help); copy this file to include/secrets.h (git-ignored) only to build
// these values in, so a freshly flashed board needs no setup. Settings saved
// on the console take precedence. Never commit secrets.h.

#pragma once

// Wi-Fi
#define RROBS_WIFI_SSID      "your-ssid"
#define RROBS_WIFI_PASSWORD  "your-wifi-password"

// MQTT broker: mqtt://host:1883, mqtts://host:8883, ws://host/mqtt, wss://host/mqtt
#define RROBS_MQTT_URI       "mqtt://192.168.1.10:1883"
#define RROBS_MQTT_USER      ""
#define RROBS_MQTT_PASSWORD  ""

// Optional: observer id (letters, digits, . _ -; up to 64).
// Default: rrobs-<last 6 hex digits of the MAC address>.
// #define RROBS_OBSERVER_ID "rrobs-garage"

// Optional: observer position, published in its status message.
// #define RROBS_LAT -33.0
// #define RROBS_LON 151.0

// Optional: channel report (noise floor, utilisation) interval in seconds,
// 60 to 600 (default 60).
// #define RROBS_CHAN_INTERVAL_S 60

// Optional: topic prefix (default rradmon/v1).
// #define RROBS_MQTT_PREFIX "rradmon/v1"
