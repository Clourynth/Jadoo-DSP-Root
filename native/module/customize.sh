# JadOO DSP Native Engine - installer (Magisk / KernelSU / KernelSU Next / Kitsune)
# Layout and detection follow the JamesDSP module: the library and the patched
# audio_effects files live in the module's system/ tree (so Magisk, KernelSU
# and Magic Mount all mount them), AML is honoured, and post-fs-data/service
# scripts add a bind-mount fallback.

NVBASE=${NVBASE:-/data/adb}
MODDIR=$MODPATH
. "$MODPATH/common.sh"

ui_print " "
ui_print "- JadOO DSP Native Engine v0.8.0"
ui_print "  Runs the JadOO DSP effect chain (EQ, gains, multiband"
ui_print "  compressor, post EQ, limiter, bass and exciter) inside its own"
ui_print "  audio effect library instead of Android DynamicsProcessing."
ui_print "  Used when the JadOO DSP app is set to Native Engine."

[ "$API" -ge 29 ] || abort "! Android 10 or newer required (API $API found)"

# ---- HAL type: this build only speaks the legacy HIDL effect interface ----
ui_print " "
ui_print "- Audio HAL detection -"
if service list 2>/dev/null | grep -q 'android.hardware.audio.effect.IFactory'; then
  ui_print "   AIDL audio effect HAL detected"
  abort "! NOT COMPATIBLE: this device uses the AIDL audio HAL. This module supports HIDL audio HAL devices only."
fi
ui_print "   HIDL audio effect HAL detected"

# ---- AML hint (same check as JamesDSP) ----
FILES=$(find "$NVBASE"/modules/*/system "$MODULEROOT"/*/system -type f \( -name "*audio_effects*.conf" -o -name "*audio_effects*.xml" \) 2>/dev/null | grep -v "/$MODID/" | grep -v sv_apixaml)
if [ -n "$FILES" ] && ! echo "$FILES" | grep -q '/aml/'; then
  ui_print " "
  ui_print "   ! Another audio module patches audio_effects files !"
  ui_print "   ! Install Audio Modification Library (AML) too    !"
  sleep 3
fi

# ---- library bit detection (same method as JamesDSP) ----
LIB=$(lshal debug "$(lshal 2>/dev/null | grep -oE "android.hardware.audio.effect@[0-9]+\.[0-9]+::IEffectsFactory/default" | head -n 1)" 2>/dev/null | grep -E 'lib|lib64' | awk -F '/' 'NR==1{print $3}')
LIB2=$(file /*/bin/hw/android.hardware.audio.service* 2>/dev/null | grep -oE "32-bit|64-bit" | head -n 1)
ui_print " "
ui_print "- Lib bit detection -"
if [ "$LIB" = "lib64" ] || [ "$LIB2" = "64-bit" ]; then
  BITS=64
  ui_print "   64 bit audio libs detected"
elif [ "$LIB" = "lib" ] || [ "$LIB2" = "32-bit" ]; then
  BITS=32
  ui_print "   32 bit audio libs detected"
else
  ui_print "   Unable to detect audio lib bit, guessing from the device"
  if [ "$IS64BIT" = "true" ] && [ -d /vendor/lib64/soundfx ]; then
    BITS=64; ui_print "   64 bit audio libs assumed"
  else
    BITS=32; ui_print "   32 bit audio libs assumed"
  fi
fi
if [ "$BITS" = "64" ]; then
  [ "$ARCH" = "arm64" ] || abort "! 64 bit audio libs but CPU is $ARCH: not supported"
  PAY=arm64; SFX=lib64
else
  case "$ARCH" in arm|arm64) ;; *) abort "! unsupported CPU: $ARCH";; esac
  PAY=arm; SFX=lib
fi
[ -d "/vendor/$SFX/soundfx" ] || abort "! /vendor/$SFX/soundfx not found: unsupported device layout"
ui_print "   Installing $PAY library into /vendor/$SFX/soundfx"

# ---- files in the module tree ----
mkdir -p "$MODPATH/system/vendor/$SFX/soundfx"
cp -f "$MODPATH/payload/$PAY/$LIBNAME" "$MODPATH/system/vendor/$SFX/soundfx/$LIBNAME" || abort "! cannot copy library"
echo "$SFX" > "$MODPATH/.sfx"
rm -rf "$MODPATH/payload"

ui_print " "
ui_print "- Patching audio_effects files -"
PARTITIONS="/vendor /odm /system"
NPATCH=0
for part in $PARTITIONS; do
  for orig in "$part"/etc/audio_effects*.xml "$part"/etc/audio_effects*.conf; do
    [ -f "$orig" ] || continue
    case "$orig" in /system/vendor/*|/system/odm/*) continue;; esac
    case "$part" in
      /system) dst="$MODPATH/system$orig";;
      *) dst="$MODPATH/system$orig";;
    esac
    mkdir -p "${dst%/*}"
    if patch_file "$orig" "$dst" "$SFX"; then
      ui_print "   patched $orig"
      NPATCH=$((NPATCH + 1))
    else
      rm -f "$dst"
      ui_print "   skipped $orig"
    fi
  done
done
[ "$NPATCH" -gt 0 ] || abort "! no audio_effects file could be patched"

# Kitsune Mask keeps extra partitions in a separate root dir
if [ "$(echo "$MAGISK_VER" | awk -F- '{ print $NF}')" = "kitsune" ]; then
  mkdir -p "$MODPATH/root"
  for part in /vendor /odm; do
    [ -d "$MODPATH/system$part" ] && mv -f "$MODPATH/system$part" "$MODPATH/root/"
  done
fi

# Hidden API access, as the JamesDSP module does
[ "$API" -gt 29 ] && { ui_print "- Enabling hidden api policy"; settings put global hidden_api_policy 1 2>/dev/null; }

rm -f "$MODPATH/.tripped" "$MODPATH/.tries" "$MODPATH/disable"
set_perm_recursive "$MODPATH" 0 0 0755 0644
for f in post-fs-data.sh service.sh common.sh restart_audio.sh uninstall.sh; do
  [ -f "$MODPATH/$f" ] && set_perm "$MODPATH/$f" 0 0 0755
done
[ -d "$MODPATH/system/vendor" ] && set_perm_recursive "$MODPATH/system/vendor" 0 0 0755 0644 u:object_r:vendor_file:s0
ui_print " "
ui_print "- Done. Reboot, then open JadOO DSP and choose Native Engine."
