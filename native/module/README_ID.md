# JadOO DSP Native Engine - Tahap 1

Tahap ini **hanya membuktikan satu hal**: library `libjadoodsp.so` bisa didaftarkan
ke audio effect HAL di HP dan dimuat oleh sistem. Belum ada efek yang aktif, belum
ada perubahan di aplikasi Jadoo, dan suara tidak akan berubah.

## Yang dilakukan modul
1. Menyalin isi `/vendor/lib64/soundfx` ke folder kerja, menambahkan library, lalu
   bind-mount hasilnya kembali ke `/vendor/lib64/soundfx`.
2. Menyalin `audio_effects*.xml`, menambahkan satu baris `<library>` dan satu baris
   `<effect>` (UUID `54f28b42-a800-4422-acde-1a718d016591`), lalu bind-mount.
   File yang hasil patch-nya tidak lolos validasi **tidak disentuh**.
3. Tidak ada yang ditulis ke partisi vendor. Semua hilang kalau modul dimatikan
   dan HP di-reboot.

## Pasang
1. Pasang zip lewat KernelSU Next (Modules, Install).
2. Reboot.

## Cek hasilnya
```sh
su -c 'dumpsys media.audio_flinger' | grep -i -B1 -A4 jadoo
su -c 'cat /data/adb/modules/jadoodsp_fx/jadoodsp.log'
```
Berhasil kalau `dumpsys` menampilkan `Library jadoodsp` dengan path
`/vendor/lib64/soundfx/libjadoodsp.so` dan efek `JadOO DSP` dengan UUID di atas.

Kalau library belum muncul, jalankan sekali:
```sh
su -c 'sh /data/adb/modules/jadoodsp_fx/restart_audio.sh'
```
Suara terputus sebentar. Lalu cek `dumpsys` lagi.

## Kirim kembali kalau gagal
```sh
su -c 'cat /data/adb/modules/jadoodsp_fx/jadoodsp.log'
su -c 'logcat -d' | grep -iE 'jadoo|libjadoodsp|audioserver.*(died|crash)|avc.*(soundfx|jadoo)'
```

## Pengaman
- Tiga kali boot berturut-turut yang tidak sampai stabil (satu menit setelah boot
  selesai, `audioserver` hidup) akan menghentikan modul dari melakukan mount.
  Hapus `.tripped` dan `.tries` di folder modul, atau pasang ulang zip, untuk
  mengaktifkannya lagi.
- Mematikan modul di manager lalu reboot mengembalikan semuanya seperti semula.

## Yang BELUM terbukti
Modul ini belum pernah dijalankan di HP. Library lulus 1591 pengecekan di
komputer (protokol effect, semua format PCM, rampa gain), tapi pemuatannya oleh
HAL MediaTek/HyperOS, aturan SELinux, dan perilaku `sed`/`mount`/`chcon` toybox di
Android baru bisa dipastikan setelah dicoba.
