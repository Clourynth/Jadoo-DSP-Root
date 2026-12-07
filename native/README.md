# JadOO DSP native engine

Native Engine for the JadOO DSP app: a legacy-API (HIDL effect HAL) audio effect library plus a systemless
module that registers it (authors: rudrakshchatterjee3-creator, Clourynth).

| Path | What |
|---|---|
| `src/jadoo_fx.c` | the effect library (STFT pipeline: PreEQ, MBC, PostEQ, limiter, gains; all PCM formats) |
| `third_party/essential.h` | AOSP effect API definitions (Apache-2.0) from James34602's Tutorials |
| `test/run_host_test.sh` | 11k-check DSP and protocol test, ASan + UBSan |
| `test/test_patch_xml.sh` | tests of the audio_effects.xml patcher |
| `tools/build_arm64_zig.sh` | arm64 build without the NDK (zig + stub libs) |
| `tools/build_ndk.sh` | arm64 build with the NDK (untested) |
| `module/` | the KernelSU module, see `module/README_ID.md` |

Effect UUID `54f28b42-a800-4422-acde-1a718d016591`, type UUID
`74e90d92-cfc0-4297-802e-07ee6d7630d0`. Parameters are documented at the top of
`src/jadoo_fx.c`.
