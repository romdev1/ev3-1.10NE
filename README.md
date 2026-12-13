# LEGO EV3 Custom Firmware 1.10NE — *A new era for EV3*

[![Build EV3 1.10NE Firmware](https://github.com/romdev1/ev3-1.10NE/actions/workflows/build-firmware.yml/badge.svg)](https://github.com/romdev1/ev3-1.10NE/actions/workflows/build-firmware.yml)

**English** | [Русский](README.ru.md)

Custom community firmware **1.10NE** (*New Era*) for **LEGO EV3**, built on top of reconstructed **EV3 1.10E** sources ([romdev1/ev3sources](https://github.com/romdev1/ev3sources)). Fully backwards-compatible with standard LEGO EV3 software, MakeCode UF2, and BrickCode — while adding custom boot branding, a built-in custom Songs player, and an ultra-fast compressed USB upload protocol.

---

## What's New in 1.10NE

1. **"A new era for EV3" Boot & UI Screen**
   - Replaces **MINDSTORMS** with **"A new era for EV3"** early during Linux boot (`ne_splash` via `/etc/rcS.d/S04ne_splash` + `ev3init.sh`), on VM initialization (`cUiShowBootSplash`), on the program-running screen (`c_ui/source/mindstorms.xbm`), on the shutdown screen (`sys/ui/mindstorms.rgf`), and in the virtual USB drive's `info_uf2.txt`.
2. **Firmware Version `V1.10NE`**
   - Reports **`V1.10NE`** in Brick Info (`Brick Info.rbf` patched from 7 to 16 chars + `FWVERS_SIZE` bumped in `c_ui`) and `GET_VERSION`, while preserving `BYTECODE_VERSION = 1.10` for full compatibility with existing `.rbf` programs.
3. **Custom Songs Player (Brick Apps / Port View Tab)**
   - Adds a native **Songs** app right inside the 3rd Brick Apps tab (next to *Port View*, *Motor Control*, *IR Control*, *Brick Program*).
   - Breaks LEGO's 8-second `.rsf` duration limit — streams unlimited-length audio from:
     - Internal memory: `/mnt/ramdisk/songs` (persisted across reboots)
     - SD Card: `/media/card/songs` and `/media/card`
     - USB Flash Drive: `/media/usb/songs` and `/media/usb`
     - Built-in demo melodies
   - Supports **`.wav`** (8/16-bit PCM & 4-bit Microsoft IMA-ADPCM, mono/stereo, any sample rate resampled on-the-fly to 8 kHz), **`.rsf`** (RAW & ADPCM, including long files), and **`.rtttl` / `.rmd`** melodies.
   - Upload songs directly from **BrickCode** (*Upload Songs (1.10NE)* in the Download menu), via the included standalone browser tool [`tools/songs-uploader.html`](tools/songs-uploader.html) (auto-converts MP3/WAV/OGG/M4A/FLAC to compact 8 kHz IMA-ADPCM WAV at ~4 KB/s!), or onto an SD card / USB drive.
4. **1.10NE Turbo USB Upload Protocol (`0xB0`–`0xB5`)**
   - Dedicated tight-loop WebHID receiver inside `libc_com.so` with pipelined 16-packet windows, selective NACK retransmission, IEEE CRC-32 verification, on-brick RFC 1951 Deflate decompression (`tinfl`), atomic multi-file bundle extraction (`.elf` + `.rbf`), instant old-program termination, and immediate auto-run.
   - Works over a standard USB cable with **zero extra OS drivers** (uses EV3's native USB 2.0 High-Speed 1024-byte HID endpoint) — slashing BrickCode deploys from ~3 s down to **~0.2–0.5 s**!
   - Also accelerates legacy WebHID downloads (removes per-chunk `O_SYNC`) and UF2 drag-and-drop (`uf2d` caches open `fd` and silences per-sector `/dev/kmsg` log spam).

---

## Building with Docker

```bash
# 1. Build the ARMv5 cross-compiler container (once)
docker build -t ev3-110ne-builder .

# 2. Build the complete 16 MB flashable firmware image
# Linux / macOS:
docker run --rm -v "$(pwd):/workspace" ev3-110ne-builder firmware
# Windows PowerShell:
docker run --rm -v "${PWD}:/workspace" ev3-110ne-builder firmware
```

Output flashable firmware image (exact 16,384,000 bytes):
```
lms2012/open_first/EV3-1.10NE-custom.bin
```

---

## License

Based on LEGO `lms2012` open-source firmware and [romdev1/ev3sources](https://github.com/romdev1/ev3sources), licensed under **GPL-2.0-or-later** (see [LICENSE](LICENSE)).
