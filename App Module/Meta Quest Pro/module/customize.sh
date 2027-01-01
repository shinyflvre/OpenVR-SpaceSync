DEVICE=$(getprop ro.product.device)
case "$DEVICE" in
  seacliff*) ui_print "- Quest Pro" ;;
  *) abort "! This module is for the Quest Pro, not for $DEVICE" ;;
esac
[ "$ARCH" = arm64 ] || abort "! arm64 only"
set_perm "$MODPATH/spacesyncd" 0 0 0755
ui_print "- Pair it with Set up Quest Pro in SpaceSync on your PC"
