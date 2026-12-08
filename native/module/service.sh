#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"

until [ "$(getprop sys.boot_completed)" = "1" ]; do sleep 2; done

# Make sure the JadOO DSP service is running after boot, so the effects are on from the
# first song. The app also starts itself on BOOT_COMPLETED; this covers ROMs that
# block that (it is a no-op when the app is already running or not installed).
(
  pm path com.jadoo.amp >/dev/null 2>&1 || exit 0
  sleep 8
  i=0
  while [ $i -lt 6 ]; do
    [ -n "$(pidof com.jadoo.amp)" ] && exit 0
    am start-foreground-service --user 0 -n com.jadoo.amp/.audio.JadooDspService >/dev/null 2>&1 \
      || am startservice --user 0 -n com.jadoo.amp/.audio.JadooDspService >/dev/null 2>&1
    i=$((i+1))
    sleep 5
  done
) &
[ -f "$MODDIR/.tripped" ] && exit 0

# Fallback: if the early mount did not happen, try once more now and restart the
# audio services so they re-read the configuration.
if ! lib_visible; then
  log "service: library not visible after boot, retrying"
  if apply_mounts; then
    sh "$MODDIR/restart_audio.sh"
  fi
fi
log "service: library visible: $(lib_visible && echo yes || echo no), effect entry visible: $(xml_visible && echo yes || echo no)"

# Stable for a minute with audio services alive: clear the failure counter.
sleep 60
if [ -n "$(pidof audioserver)" ]; then
  echo 0 > "$MODDIR/.tries"
  log "service: stable, failure counter cleared (lib visible: $(lib_visible && echo yes || echo no))"
else
  log "service: audioserver not running after 60s, counter left as is"
fi
