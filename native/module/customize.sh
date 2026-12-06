# JadOO DSP Native Engine - installer checks (KernelSU / KernelSU Next / Magisk)

[ "$IS64BIT" = "true" ] || abort "! 32-bit only device: not supported"
[ "$ARCH" = "arm64" ] || abort "! arm64 required, this device reports: $ARCH"
[ "$API" -ge 29 ] || abort "! Android 10 or newer required (API $API found)"

# This build speaks the legacy (HIDL) effect interface. On an AIDL audio HAL it
# would never load, so refuse instead of installing something inert.
if service list 2>/dev/null | grep -q 'android.hardware.audio.effect.IFactory'; then
  abort "! AIDL audio effect HAL detected. This build only supports the legacy HAL."
fi

[ -d /vendor/lib64/soundfx ] || abort "! /vendor/lib64/soundfx not found (32-bit audio HAL?)"
FOUND_XML=0
for f in /vendor/etc/audio_effects*.xml /odm/etc/audio_effects*.xml; do
  [ -f "$f" ] && FOUND_XML=1
done
[ "$FOUND_XML" = "1" ] || abort "! no audio_effects*.xml found in /vendor/etc or /odm/etc"

ui_print "- JadOO DSP Native Engine v0.2.0"
ui_print "  Pre gain, post gain and Mobile Bass. Applied only while the JadOO DSP app"
ui_print "  is set to Library mode. Reboot to load the new library."

# a reinstall clears the safety trip from a previous problem boot
rm -f "$MODPATH/.tripped" "$MODPATH/.tries"

set_perm_recursive "$MODPATH" 0 0 0755 0644
set_perm "$MODPATH/payload/libjadoodsp.so" 0 0 0644 u:object_r:vendor_file:s0
for f in post-fs-data.sh service.sh common.sh restart_audio.sh uninstall.sh; do
  [ -f "$MODPATH/$f" ] && set_perm "$MODPATH/$f" 0 0 0755
done
