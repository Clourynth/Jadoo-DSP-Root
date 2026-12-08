# JadOO DSP Native Engine

Systemless module (Magisk / KernelSU / KernelSU Next / Kitsune, Magic Mount, AML aware) that registers the
audio effect library `libjadoodsp.so` with the audio effect HAL. The JadOO DSP app uses it when
**Native Engine (jadoodsp library)** is selected.

Authors: rudrakshchatterjee3-creator, Clourynth

## What it does
The effect chain (pre EQ, multiband compressor, post EQ, limiter, bass and exciter features, gains)
runs inside the library as an STFT pipeline ported from the AOSP DynamicsProcessing effect, instead of
Android DynamicsProcessing.

## Compatibility
- HIDL audio effect HAL only. AIDL devices are refused during installation.
- 32 bit (armeabi-v7a) and 64 bit (arm64-v8a): the installer detects the audio HAL bitness (lshal / file, as JamesDSP does) and prints it.
- The library is shipped in the module `system/` tree. The audio_effects files are patched at every boot from the live system file and bind-mounted early (post-fs-data), which keeps vendor audio features such as Dolby Atmos working.
- Audio Modification Library: audio_effects files of other modules get the entry too.

## Install
1. Flash the zip in your root manager.
2. Reboot.
3. In JadOO DSP: Settings, Engine, choose **Native Engine (jadoodsp library)**.

## Manual audio restart
`restart_audio.sh` restarts the audio services (audio stops for a second or two). `service.sh` runs it once after boot only when the library is not visible; you can also run it manually:

    su -c sh /data/adb/modules/jadoodsp_fx/restart_audio.sh
