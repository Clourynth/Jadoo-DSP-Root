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
  touch "$MODDIR/disable"   # the root manager skips the module from the next boot
  log "3 unstable boots in a row: tripped, not mounting"
  exit 0
fi
echo $((TRIES + 1)) > "$MODDIR/.tries"

if [ "$(getprop ro.audio.ignore_effects)" = "true" ]; then
  resetprop ro.audio.ignore_effects false 2>/dev/null && log "ro.audio.ignore_effects reset to false"
fi

# The library comes from the module's system/ tree (mounted by Magisk / KernelSU /
# Magic Mount after this script). The audio_effects files are patched from the live
# system file and bind-mounted here, before audioserver starts, so no audio
# service restart is ever needed. AML-managed files get our entries too.
patch_aml_files
mount_xml || log "no audio_effects file was patched"
log "post-fs-data: done"
