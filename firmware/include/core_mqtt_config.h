/* core_mqtt_config.h - coreMQTT settings for the serial-link transport. */
#ifndef CORE_MQTT_CONFIG_H
#define CORE_MQTT_CONFIG_H

/* Library logging is off; CommTask logs results itself. */
#define LogError(message)
#define LogWarn(message)
#define LogInfo(message)
#define LogDebug(message)

/* One MQTT packet can span several serial-link lines that arrive tens of ms
 * apart at 115200 baud, so allow up to 2 s of silence inside one packet. */
#define MQTT_RECV_POLLING_TIMEOUT_MS 2000U
#define MQTT_SEND_TIMEOUT_MS         5000U
#define MQTT_PINGRESP_TIMEOUT_MS     5000U

#endif /* CORE_MQTT_CONFIG_H */
