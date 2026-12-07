# JadOO DSP Native Engine

Modul systemless (Magisk / KernelSU) yang mendaftarkan library efek audio `libjadoodsp.so`
ke audio effect HAL. Dipakai oleh aplikasi JadOO DSP saat mode **Native Engine** aktif.

Pembuat: rudrakshchatterjee3-creator, Clourynth

## Pasang
1. Pasang zip lewat manajer modul (Modules, Install).
2. Reboot.
3. Di JadOO DSP: Pengaturan, Engine, aktifkan **Native Engine (jadoodsp library)**.

Modul tidak menulis ke partisi vendor; semuanya hilang bila modul dimatikan dan HP di-reboot.
