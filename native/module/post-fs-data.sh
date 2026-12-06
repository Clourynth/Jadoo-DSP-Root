#!/system/bin/sh
MODDIR=${0%/*}
. "$MODDIR/common.sh"
rotate_log
log "---- post-fs-data (module $(grep '^version=' "$MODDIR/module.prop" | cut -d= -f2))"

# Safety trip: three boots in a row that never reached a stable state stop the
# module from mounting anything. A reinstall (or deleting .tripped) re-arms it.
if [ -f "$MODDIR/.tripped" ]; then
  log "tripped from earlier failed boots: not mounting"
  exit 0
fi
TRIES=$(cat "$MODDIR/.tries" 2>/dev/null)
[ -n "$TRIES" ] || TRIES=0
if [ "$TRIES" -ge 3 ]; then
  touch "$MODDIR/.tripped"
  log "3 unstable boots in a row: tripped, not mounting"
  exit 0
fi
echo $((TRIES + 1)) > "$MODDIR/.tries"

if [ "$(getprop ro.audio.ignore_effects)" = "true" ]; then
  log "note: ro.audio.ignore_effects=true, effects may be ignored by the system"
fi

apply_mounts && log "post-fs-data: mounts applied" || log "post-fs-data: mounts NOT applied"
