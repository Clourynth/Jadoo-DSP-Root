#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

until [ "$(getprop sys.boot_completed)" = "1" ]; do sleep 2; done
[ -f "$MODDIR/.tripped" ] && exit 0

# Fallback: if the early mount did not happen, try once more now and restart the
# audio services so they re-read the configuration.
if ! lib_visible; then
  log "service: library not visible after boot, retrying"
  if apply_mounts; then
    sh "$MODDIR/restart_audio.sh"
  fi
fi

# Stable for a minute with audio services alive: clear the failure counter.
sleep 60
if [ -n "$(pidof audioserver)" ]; then
  echo 0 > "$MODDIR/.tries"
  log "service: stable, failure counter cleared (lib visible: $(lib_visible && echo yes || echo no))"
else
  log "service: audioserver not running after 60s, counter left as is"
fi
