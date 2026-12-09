# JadOO DSP (Native Engine branch)

A fork of [JadOO DSP](https://github.com/rudrakshchatterjee3-creator/Jadoo-DSP) whose audio effect chain can run
inside its own native effect library, loaded by the Android audio system through a systemless root module.

[![License: GPL v3](https://img.shields.io/badge/License-GPLv3-blue.svg)](https://www.gnu.org/licenses/gpl-3.0)

- [What is the Native Engine?](#what-is-the-native-engine)
- [Native Engine vs Android Engine](#native-engine-vs-android-engine)
- [Port status](#port-status)
- [Compatibility](#compatibility)
- [Installation](#installation)
- [Releases](#releases)
- [Credits](#credits)
- [License](#license)

---

## What is the Native Engine?

JadOO DSP normally builds its sound chain (pre EQ, multiband compressor, post EQ, limiter and the bass and
exciter features) on top of Android's `DynamicsProcessing` effect, which runs inside the app process.

The **Native Engine** moves that same chain into a native effect library, `libjadoodsp.so`
(module id `jadoodsp_fx`). A small root module registers the library with the audio effect HAL, and the app
attaches it to the global output session (session 0), exactly where the original app attaches
`DynamicsProcessing`. The library is a port of the AOSP `DynamicsProcessing` STFT pipeline, so it follows the
same block, hop and window rules and the same compressor and limiter formulas.

### Why it exists

`DynamicsProcessing` is created and fed by the framework on behalf of the app, and on some devices this causes
**audio stuttering**. Moving the same processing into a native effect that the audio system itself loads
removes the app-side effect framework from the path, which is the problem this engine was built to solve.

The app keeps both engines. You choose one in **Settings → Engine**:

- **Android Engine (DynamicsProcessing):** the original behaviour, no root needed.
- **Native Engine (jadoodsp library):** needs the module from this repository.

## Native Engine vs Android Engine

| | Android Engine (original) | Native Engine |
|---|---|---|
| Where the audio is processed | Android `DynamicsProcessing`, created by the app | `libjadoodsp.so`, loaded by the audio HAL |
| Root | Not needed | Needed (systemless module) |
| Depends on the app process | Yes, the effect lives in it | No, the effect is created by the audio system |
| Stutter caused by the effect framework | Possible on some devices | Avoided in the author's testing, not guaranteed |
| Processing model | AOSP STFT pipeline | Same pipeline, ported to C, output compared with the unmodified AOSP code |
| Frame size | Fixed (42 ms) | 42 ms by default, adjustable (see notes below) |
| Audio HAL support | Any | HIDL effect HAL. AIDL is not compatible yet, at least for now |
| Fallback | None needed | The app falls back to the Android Engine when the module is missing or not usable |

Notes:

- Smaller frames lower the delay but make the low-frequency bands coarser. The same happens in the AOSP code.
- On small frames some users hear skipping. This did not reproduce in the comparison harness and is not yet
  explained.

## Port status

The goal is a 1:1 port of the original behaviour. The comparison harness in
[`native/test/dp_compare`](native/test/dp_compare) runs the unmodified AOSP `DPFrequency` and `DPBase` sources
and `libjadoodsp` on the same input and compares the output sample by sample.

### Ported 1:1 (verified against the AOSP code)

| Feature | Notes |
|---|---|
| STFT pipeline | Block, hop and window selection, overlap-add |
| Input and output gain | |
| 15-band pre EQ | Graphic and parametric bands, surround left/right split, loudness, device correction, HearPrint, SBC pre-emphasis, HDR air boost, Tube tone, clamped to ±15 dB |
| Multiband compressor | Generic band table, including the non-ascending cutoff order the app uses when Analog Bass and DBFB are both on |
| Post EQ | |
| Limiter | Linked channels |
| Call-size dependent latency | Same behaviour as `DPFrequency::processSamples` |
| Session attachment | Global session 0 with re-attach on a new media session, as in the original app |
| Response graph | Computed from the effect configuration in both engines |

Measured difference to the AOSP code is at float rounding level (about −125 dB or lower relative to the signal).

### Ported, but not fully verified

| Feature | What is missing |
|---|---|
| Analog Bass, DBFB, Mobile Bass, Harmonic Exciter, HiRes, HDR | Both engines use the same app-side planner. The engine matches AOSP for plans of this shape, but the app's own plans were not exported into the harness. |
| 32-bit library (armeabi-v7a) | Builds, but has never been executed (no 32-bit host or emulator available) |
| Bluetooth and wired outputs | Not tested |
| Devices other than the author's | Tested only on a Poco X6 Pro (HyperOS, Android 14) with KernelSU Next and Magic Mount-rs |
| Sample rates other than 48 kHz | The code takes the rate from the effect configuration, but only 48 kHz was compared |

### Different on purpose, or not possible

| Item | Reason |
|---|---|
| Effect UUID, name and flags | The library needs an identity of its own, so these cannot match `DynamicsProcessing` |
| Root and a HIDL effect HAL | Registering an effect library needs a module. AIDL effect HALs are not compatible yet, at least for now |
| Tube enhancer always created in library mode | Deliberate change |
| Adjustable frame size slider | An addition to the original app |
| Tiny numeric differences (about 1e-6 at most, limiter scenario) | Float rounding and operation order; inaudible |

## Compatibility

The installer detects the audio HAL bitness (as JamesDSP does) and installs the matching library.

| Environment | Status |
|---|---|
| HIDL audio effect HAL | Supported |
| 64-bit audio library (arm64-v8a) | Supported, tested |
| 32-bit audio library (armeabi-v7a) | Supported; the 32-bit build has not been run on a device yet |
| AIDL audio effect HAL | Not compatible yet, at least for now. The installer stops before changing anything on such a device |
| KernelSU Next with Magic Mount-rs | Tested |
| KernelSU, Magisk, Kitsune Mask | Supported by the installer, not tested by the author |
| APatch | Not tested |
| Audio Modification Library (AML) | Detected; other modules' `audio_effects` files get the entry too |
| Vendor effects such as Dolby Atmos | Kept working in testing: the `audio_effects` files are patched at every boot from the live file and bind-mounted early |

Only one audio mod at a time has been tested.

## Installation

1. Download the module zip from the [Releases](https://github.com/Clourynth/Jadoo-DSP-Root/releases) page.
2. Flash it in your root manager (Magisk, KernelSU, KernelSU Next or Kitsune).
3. Reboot.
4. Install the JadOO DSP APK from the same release.
5. In the app open **Settings → Engine** and choose **Native Engine (jadoodsp library)**.

Updating over a previous module version works without uninstalling it first.

If the library is not visible after boot, the module restarts the audio services once. You can also do it by
hand:

```
su -c sh /data/adb/modules/jadoodsp_fx/restart_audio.sh
```

Audio stops for a second or two during the restart.

Safety: if the module fails to finish booting three times in a row, it disables itself.

To remove it, uninstall the module in your root manager and reboot. The app returns to the Android Engine on
its own.

## Releases

Builds are published on the [Releases page](https://github.com/Clourynth/Jadoo-DSP-Root/releases).

## Credits

- **JadOO DSP** by rudrakshchatterjee3-creator: the original app and audio chain this branch builds on.
- **Native Engine port** by Clourynth, developed with Claude (Anthropic).
- **Android Open Source Project**: `DynamicsProcessing` (`media/libeffects/dynamicsproc`), the reference the
  engine is ported from and compared against. Apache-2.0. A copy is kept in
  [`native/reference/aosp-dynamicsproc`](native/reference/aosp-dynamicsproc), taken from the LineageOS
  mirror (`lineage-22.1`). It is not built.
- **JamesDSP** by James Fung: the module layout, bitness detection and compatibility approach were modelled on
  it, and `native/third_party/essential.h` (effect interface definitions) comes from its sources. Apache-2.0.
- **Eigen**: used only by the comparison harness to build the AOSP reference code. It is not part of the
  shipped module.
- **Zig** (`zig cc`): cross-compiler used for the arm and arm64 builds.

## License

This project is licensed under the **GNU General Public License v3.0**.
The full text is in [`LICENSE`](LICENSE), copied from the upstream JadOO DSP repository.

Third-party code keeps its own license (Apache-2.0 for the AOSP reference sources and `essential.h`), and the
license texts are included next to those files.
