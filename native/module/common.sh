#!/system/bin/sh
# Shared helpers, sourced by post-fs-data.sh and service.sh.
# MODDIR must be set by the caller.

MODID=jadoodsp_fx
LIBNAME=libjadoodsp.so
LIB_KEY=jadoodsp
EFFECT_UUID=54f28b42-a800-4422-acde-1a718d016591
SFX=$(cat "$MODDIR/.sfx" 2>/dev/null)
[ -n "$SFX" ] || SFX=lib64
SOUNDFX_DIR=/vendor/$SFX/soundfx
LOGFILE="${MODDIR:-$MODPATH}/jadoodsp.log"

log() { echo "$(date '+%m-%d %H:%M:%S') $*" >> "$LOGFILE"; }

rotate_log() {
  [ -f "$LOGFILE" ] && [ "$(wc -c < "$LOGFILE")" -gt 65536 ] && mv -f "$LOGFILE" "$LOGFILE.old"
}

# Copies $1 to $2 and adds the library and effect entries. Returns non-zero,
# leaving $2 unusable, when the result does not look exactly right: a broken
# audio_effects.xml would disable every audio effect on the phone, so any
# doubt means "do not patch this file".
patch_xml() {
  src="$1"; dst="$2"
  cp -f "$src" "$dst" || return 1
  grep -q "name=\"$LIB_KEY\"" "$dst" && return 1          # already has an entry
  grep -q '<libraries>' "$dst" || return 1
  grep -q '<effects>' "$dst" || return 1
  # Pure shell on purpose: Android's toybox sed/awk differ from GNU ones, a
  # read/printf loop behaves the same everywhere. Entries go right after the
  # opening tags, indented like their neighbours.
  : > "$dst" || return 1
  while IFS= read -r line || [ -n "$line" ]; do
    printf '%s\n' "$line" >> "$dst"
    case "$line" in
      *'<libraries>'*) printf '%s\n' "        <library name=\"$LIB_KEY\" path=\"$LIBNAME\"/>" >> "$dst" ;;
      *'<effects>'*) printf '%s\n' "        <effect name=\"$LIB_KEY\" library=\"$LIB_KEY\" uuid=\"$EFFECT_UUID\"/>" >> "$dst" ;;
    esac
  done < "$src"
  [ "$(grep -c "name=\"$LIB_KEY\"" "$dst")" = "2" ] || return 1
  [ "$(wc -l < "$dst")" -eq "$(( $(wc -l < "$src") + 2 ))" ] || return 1
  return 0
}

# Same idea for the old .conf format (libraries { } / effects { } blocks).
patch_conf() {
  src="$1"; dst="$2"; sfx="${3:-$SFX}"
  cp -f "$src" "$dst" || return 1
  grep -q "$LIB_KEY" "$dst" && return 1
  grep -q '^libraries {' "$dst" || return 1
  grep -q '^effects {' "$dst" || return 1
  : > "$dst" || return 1
  while IFS= read -r line || [ -n "$line" ]; do
    printf '%s\n' "$line" >> "$dst"
    case "$line" in
      'libraries {'*) printf '  %s {\n    path /vendor/%s/soundfx/%s\n  }\n' "$LIB_KEY" "$sfx" "$LIBNAME" >> "$dst" ;;
      'effects {'*) printf '  %s {\n    library %s\n    uuid %s\n  }\n' "$LIB_KEY" "$LIB_KEY" "$EFFECT_UUID" >> "$dst" ;;
    esac
  done < "$src"
  [ "$(grep -c "$LIB_KEY" "$dst")" = "4" ] || return 1
  return 0
}

patch_file() {
  case "$1" in
    *.xml) patch_xml "$1" "$2" ;;
    *.conf) patch_conf "$1" "$2" "$3" ;;
    *) return 1 ;;
  esac
}

# AML (Audio Modification Library) support, like JamesDSP: audio_effects files
# that other modules keep under /data/adb/modules get our entries as well.
patch_aml_files() {
  for f in $(find /data/adb/modules -type f \( -name "*audio*effects*.xml" -o -name "*audio*effects*.conf" \) 2>/dev/null); do
    case "$f" in */"$MODID"/*|*/jadoodsp_fx/*) continue;; esac
    grep -q "$LIB_KEY" "$f" && continue
    tmp="$f.jadoo_tmp"
    if patch_file "$f" "$tmp" "$SFX"; then
      cat "$tmp" > "$f" && log "AML: patched $f"
    else
      log "AML: skipped $f"
    fi
    rm -f "$tmp"
  done
}

lib_visible() { [ -f "$SOUNDFX_DIR/$LIBNAME" ]; }

xml_visible() {
  for f in /odm/etc/audio_effects*.xml /vendor/etc/audio_effects*.xml /odm/etc/audio_effects*.conf /vendor/etc/audio_effects*.conf; do
    [ -f "$f" ] && grep -q "$LIB_KEY" "$f" && return 0
  done
  return 1
}

mount_lib() {
  [ -d "$SOUNDFX_DIR" ] || { log "missing $SOUNDFX_DIR"; return 1; }
  [ -f "$MODDIR/system/vendor/$SFX/soundfx/$LIBNAME" ] || [ -f "$MODDIR/root/vendor/$SFX/soundfx/$LIBNAME" ] || { log "missing library in module tree"; return 1; }
  if lib_visible; then log "library already visible, not mounting again"; return 0; fi
  work="$MODDIR/work/soundfx"
  rm -rf "$work"; mkdir -p "$work"
  cp -a "$SOUNDFX_DIR"/. "$work"/ || { log "copy of $SOUNDFX_DIR failed"; return 1; }
  cp -f "$MODDIR/system/vendor/$SFX/soundfx/$LIBNAME" "$work/$LIBNAME" 2>/dev/null || cp -f "$MODDIR/root/vendor/$SFX/soundfx/$LIBNAME" "$work/$LIBNAME" || return 1
  chmod 644 "$work/$LIBNAME"
  chcon -R --reference="$SOUNDFX_DIR" "$work" 2>/dev/null
  mount -o bind "$work" "$SOUNDFX_DIR" || { log "bind mount of $SOUNDFX_DIR failed"; return 1; }
  if lib_visible; then log "mounted library into $SOUNDFX_DIR"; return 0; fi
  log "mount done but library not visible"; return 1
}

mount_xml() {
  n=0
  for orig in /odm/etc/audio_effects*.xml /vendor/etc/audio_effects*.xml /odm/etc/audio_effects*.conf /vendor/etc/audio_effects*.conf; do
    [ -f "$orig" ] || continue
    # already shows our entry (mounted earlier): nothing to do
    grep -q "name=\"$LIB_KEY\"" "$orig" && { log "$orig already patched"; continue; }
    copy="$MODDIR/work/$(echo "$orig" | tr '/' '_')"
    mkdir -p "$MODDIR/work"
    if patch_file "$orig" "$copy" "$SFX"; then
      chmod 644 "$copy"
      chcon --reference="$orig" "$copy" 2>/dev/null
      if mount -o bind "$copy" "$orig"; then
        log "patched and mounted $orig"
        n=$((n + 1))
      else
        log "bind mount of $orig failed"
      fi
    else
      log "SKIPPED $orig: patch did not validate (file left untouched)"
    fi
  done
  [ "$n" -gt 0 ]
}

apply_mounts() {
  mount_lib || return 1
  mount_xml || { log "no audio_effects xml was patched"; return 1; }
  return 0
}
