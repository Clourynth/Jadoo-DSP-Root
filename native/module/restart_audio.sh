#!/system/bin/sh
# Restarts the audio server and the audio HAL so they re-read audio_effects.xml.
# Audio stops for a second or two. Run: su -c sh /data/adb/modules/jadoodsp_fx/restart_audio.sh
killall audioserver 2>/dev/null
pkill -f 'android.hardware.audio.service' 2>/dev/null
exit 0
