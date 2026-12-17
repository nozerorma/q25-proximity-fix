#!/system/bin/sh
HW=$(getprop ro.hardware)
DEV=$(getprop ro.product.device)
BOARD=$(getprop ro.board.platform)
ui_print "- Device: $DEV (hardware=$HW, platform=$BOARD)"
case "$HW:$BOARD:$DEV" in
  *mt6789*|*Q25*|*q25*) ;;
  *) abort "! Unsupported device ($DEV / $HW / $BOARD). Expected Zinwa Q25 / mt6789." ;;
esac

STOCK_SRC=""
for CANDIDATE in \
  /vendor/lib64/hw/sensors.mt6789.real.so \
  /data/adb/modules/q25_prox_fix/system/vendor/lib64/hw/sensors.mt6789.real.so \
  /data/adb/q25_hotfixes/proximity_fix/sensors.mt6789.real.so \
  /vendor/lib64/hw/sensors.mt6789.so; do
  if [ -f "$CANDIDATE" ]; then
    SZ=$(wc -c < "$CANDIDATE" 2>/dev/null || echo 0)
    if [ "$SZ" -gt 100000 ]; then
      STOCK_SRC="$CANDIDATE"
      break
    fi
  fi
done

if [ -z "$STOCK_SRC" ]; then
  abort "! Could not locate stock sensors.mt6789.so (>100 KB). Cannot safely install proxy HAL."
fi

ui_print "- Backing up stock Sensor HAL from: $STOCK_SRC"
mkdir -p "$MODPATH/system/vendor/lib64/hw"
cp "$STOCK_SRC" "$MODPATH/system/vendor/lib64/hw/sensors.mt6789.real.so" || abort "! Failed to copy stock Sensor HAL"

set_perm_recursive "$MODPATH/system/vendor" 0 0 0755 0644 u:object_r:vendor_file:s0

mkdir -p /data/vendor/sensor
if [ ! -f /data/vendor/sensor/q25_prox.conf ]; then
  cp "$MODPATH/prox.conf" /data/vendor/sensor/q25_prox.conf
  chown system:system /data/vendor/sensor/q25_prox.conf
  chmod 0644 /data/vendor/sensor/q25_prox.conf
  chcon u:object_r:sensor_data_file:s0 /data/vendor/sensor/q25_prox.conf 2>/dev/null || true
  ui_print "- Installed default /data/vendor/sensor/q25_prox.conf"
else
  ui_print "- Keeping existing /data/vendor/sensor/q25_prox.conf"
fi

ui_print "- Installed! Reboot to activate."
