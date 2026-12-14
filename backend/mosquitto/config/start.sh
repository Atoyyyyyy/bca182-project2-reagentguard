#!/bin/sh
# Build the Mosquitto password file and ACL from environment variables
# (backend/.env), so no credential is ever stored in the repository.
set -eu

PW=/mosquitto/data/passwd
ACL=/mosquitto/data/acl

for v in GROUP_ID MQTT_DEVICE_USER MQTT_DEVICE_PASS MQTT_INGEST_USER MQTT_INGEST_PASS MQTT_OPERATOR_USER MQTT_OPERATOR_PASS; do
  eval "val=\${$v:-}"
  case "$val" in
    ""|*"<"*) echo "start.sh: $v is not set in backend/.env" >&2; exit 1 ;;
  esac
done

rm -f "$PW"
mosquitto_passwd -c -b "$PW" "$MQTT_DEVICE_USER" "$MQTT_DEVICE_PASS"
mosquitto_passwd -b "$PW" "$MQTT_INGEST_USER" "$MQTT_INGEST_PASS"
mosquitto_passwd -b "$PW" "$MQTT_OPERATOR_USER" "$MQTT_OPERATOR_PASS"

sed -e "s/@GROUP_ID@/$GROUP_ID/g" \
    -e "s/@DEVICE_USER@/$MQTT_DEVICE_USER/g" \
    -e "s/@INGEST_USER@/$MQTT_INGEST_USER/g" \
    -e "s/@OPERATOR_USER@/$MQTT_OPERATOR_USER/g" \
    /mosquitto/config/acl.template > "$ACL"

chown mosquitto:mosquitto "$PW" "$ACL"
chmod 0700 "$PW" "$ACL"
echo "start.sh: 3 accounts, ACL for bca182/$GROUP_ID/#"
exec /usr/sbin/mosquitto -c /mosquitto/config/mosquitto.conf
