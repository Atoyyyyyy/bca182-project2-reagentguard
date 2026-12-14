/*
 * secrets.example.h - TEMPLATE ONLY. Placeholders, no real credentials.
 *
 * 1. Copy this file to secrets.h (same folder). secrets.h is git-ignored.
 * 2. Use the same values as MQTT_DEVICE_USER / MQTT_DEVICE_PASS in backend/.env.
 * Never commit secrets.h.
 */
#ifndef SECRETS_H
#define SECRETS_H

#define MQTT_DEVICE_USER "<MQTT-DEVICE-USER>"
#define MQTT_DEVICE_PASS "<MQTT-DEVICE-PASSWORD>"

/* Reserved for the onboard RW007 Wi-Fi path (not used by the serial-link build). */
#define WIFI_SSID "<WIFI-SSID>"
#define WIFI_PASS "<WIFI-PASSWORD>"

#endif /* SECRETS_H */
