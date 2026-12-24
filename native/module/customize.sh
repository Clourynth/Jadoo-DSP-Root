# JadOO DSP Native Engine - installer (Magisk / KernelSU / KernelSU Next / Kitsune)
# Detection and AML handling follow the JamesDSP module. The library lives in the
# module's system/ tree (Magisk, KernelSU and Magic Mount all mount it); the
# audio_effects files are patched and bind-mounted early at every boot.

NVBASE=${NVBASE:-/data/adb}
MODDIR=$MODPATH
. "$MODPATH/common.sh"

ui_print " "
ui_print "- JadOO DSP Native Engine v0.10.0-exp-diag"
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
ui_print "- Checking audio_effects files -"
# The files are patched at every boot from the live system file and bind-mounted
# early (post-fs-data.sh); nothing is stored in the module for them. Here we only
# make sure the patch will work. A file that already shows our entry (module
# updated without reboot) counts as fine.
NPATCH=0
CHK="$MODPATH/.check"
for orig in /odm/etc/audio_effects*.xml /vendor/etc/audio_effects*.xml /odm/etc/audio_effects*.conf /vendor/etc/audio_effects*.conf; do
  [ -f "$orig" ] || continue
  if grep -q "$LIB_KEY" "$orig"; then
    ui_print "   ok (already has the entry) $orig"
    NPATCH=$((NPATCH + 1))
  elif patch_file "$orig" "$CHK" "$SFX"; then
    ui_print "   ok $orig"
    NPATCH=$((NPATCH + 1))
  else
    ui_print "   skipped $orig"
  fi
  rm -f "$CHK"
done
[ "$NPATCH" -gt 0 ] || abort "! no audio_effects file can be patched"

# Kitsune Mask keeps extra partitions in a separate root dir
if [ "$(echo "$MAGISK_VER" | awk -F- '{ print $NF}')" = "kitsune" ]; then
  mkdir -p "$MODPATH/root"
  for part in /vendor /odm; do
    [ -d "$MODPATH/system$part" ] && mv -f "$MODPATH/system$part" "$MODPATH/root/"
  done
fi

rm -f "$MODPATH/.tripped" "$MODPATH/.tries" "$MODPATH/disable"
set_perm_recursive "$MODPATH" 0 0 0755 0644
for f in post-fs-data.sh service.sh common.sh restart_audio.sh uninstall.sh; do
  [ -f "$MODPATH/$f" ] && set_perm "$MODPATH/$f" 0 0 0755
done
[ -d "$MODPATH/system/vendor" ] && set_perm_recursive "$MODPATH/system/vendor" 0 0 0755 0644 u:object_r:vendor_file:s0
ui_print " "
ui_print "- Done. Reboot, then open JadOO DSP and choose Native Engine."
