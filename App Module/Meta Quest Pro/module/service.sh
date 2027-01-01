#!/system/bin/sh
# keeps the SpaceSync program running from boot on
MODDIR=${0%/*}
until [ "$(getprop sys.boot_completed)" = 1 ]; do sleep 2; done
(
  while [ ! -e "$MODDIR/disable" ] && [ ! -e "$MODDIR/remove" ]; do
    "$MODDIR/spacesyncd" --service
    # a newer version takes over
    [ $? = 10 ] && break
    sleep 5
  done
) </dev/null >/dev/null 2>&1 &
