# LEGO MINDSTORMS EV3 Firmware 1.10E — Source Code

[![Build EV3 1.10E Firmware](https://github.com/romdev1/ev3sources/actions/workflows/build-firmware.yml/badge.svg)](https://github.com/romdev1/ev3sources/actions/workflows/build-firmware.yml)

**English** | [Русский](README.ru.md) | [Suomi](README.fi.md)

Reconstructed full source tree and reproducible Docker build environment for **LEGO MINDSTORMS EV3 Firmware 1.10E** (the MakeCode / UF2 USB Mass Storage release), built on top of LEGO's official open-source `lms2012` (1.09) release and binary/disassembly analysis of `LME-EV3_Firmware_1.10E.bin`.

---

## What Changed Between 1.09 and 1.10E

Byte-level and symbol-level comparison between official `1.09` sources and `LME-EV3_Firmware_1.10E.bin` showed that ~98% of the firmware is identical to `1.09`. All actual differences have been restored into this tree:

| Component | Status vs 1.09 | Details |
|---|---|---|
| `lms2012` VM (`lms2012`, `validate`, `c_branch`, `c_compare`, `c_math`, `c_move`, `c_timer`) | Version bump only | `VERS 1.10` + `#define EDUCATIONVERS` in `lms2012/source/lms2012.h`; `BYTECODE_VERSION 1.10` in `lms2012/source/bytecodes.h` (rebuilt binary matches official 1.10E size: **122,762 B**). |
| `c_input`, `c_memory`, `c_output`, `c_sound` | Identical | Rebuilt `.so` binaries match official 1.10E sizes byte-for-byte. |
| `c_com` (`libc_com.so`) | Macro switch only | Compiled with `#define EDUCATIONVERS` (switches Apple MFi strings to `9YZJD9MXPZ` / `com.lego.education.ev3`). Added `#include <linux/i2c.h>` in `c_i2c.c` for standalone toolchain builds. |
| `c_ui` (`libc_ui.so`) | 1 function patched | `dLcdDrawBitmap()` in `c_ui/source/d_lcd.c` clamps negative coordinates (`if (X0 < 0) X0 = 0; if (Y0 < 0) Y0 = 0;`). |
| `uf2d` (`lms2012/uf2d/`) | **New daemon (reconstructed in C)** | Virtual FAT16 / UF2 NBD server on `/dev/nbd0` (65,000 × 512 B blocks), serves `info_uf2.txt`, `index.html`, `dmesg.txt`, virtual folders (`Projects`, `SD Card`, `USB Stick`, `Temporary Logs`, `Permanent Logs`), unpacks `.uf2` files, and auto-runs `.rbf` programs via `ioctl(0x4400746c)` on `/dev/lms_usbdev`. |
| `d_usbdev` (`d_usbdev/Linuxmod_AM1808/`) | **Patched composite USB driver** | Combines LEGO HID (`f_rudolf`) + Linux 2.6.33-rc4 `f_mass_storage` (`file=/dev/nbd0`), adds `Device1Ioctl` (`0x4400746c`), sysfs `lun0/active`, and `shutdown_server()` magic sector `{0x20da6d81, 0x747e09d4}` at offset `50000 * 512`. See `f_mass_storage_ev3_additions.c`. |
| Other 11 kernel modules (`d_*.ko`) | Identical | Unchanged from 1.09. |
| Linux Kernel (`uImage`, 2.6.33-rc4) | 2 `.config` flags | Exact `IKCONFIG` extracted to `open_first/LEGOBoard.config`: `+CONFIG_BLK_DEV_NBD=y` and `+CONFIG_MUSB_PIO_ONLY=y` (replaces TI CPPI41 DMA). |
| U-Boot (`open_first/uBoot`) | Env updated | Extracted from 1.10E (`loadaddr=0xC0700000`, kernel read `0x200000`, `quiet` removed). |
| Rootfs scripts & Wi-Fi (`open_first/rootfs_overlay/`) | Updated | `sys/init` starts `uf2d&` and loads `d_usbdev.ko ... file=/dev/nbd0`; `ev3init.sh` loads `rtl8192cu.ko` (replaces `edimax01.ko`) and sources `/mnt/ramdisk/rc.local`. |

---

## Quick Start: Build with Docker

The included `Dockerfile` installs the **exact original LEGO EV3 cross-compiler** (`Sourcery G++ Lite 2009q1-203`, GCC 4.3.3, glibc 2.8) so binaries are 100% ABI-compatible with the EV3 brick.

### 1. Build the toolchain container (once)
```bash
docker build -t ev3-110e-builder .
```

### 2. Compile all userspace binaries (`libc_*.so`, `lms2012`, `uf2d`)
```bash
# Linux / macOS
docker run --rm -v "$(pwd):/workspace" ev3-110e-builder all

# Windows PowerShell
docker run --rm -v "${PWD}:/workspace" ev3-110e-builder all
```

### 3. Build a complete 16 MB flashable firmware image (`.bin`)
```bash
# Linux / macOS
docker run --rm -v "$(pwd):/workspace" ev3-110e-builder firmware

# Windows PowerShell
docker run --rm -v "${PWD}:/workspace" ev3-110e-builder firmware
```
The resulting 16,384,000-byte flashable image is written to:
```
lms2012/open_first/EV3-1.10E-custom.bin
```

### Automated Builds (GitHub Actions)
Every push to `main`, pull request, or manual run (`Actions → Build EV3 1.10E Firmware → Run workflow`) automatically builds and verifies the 16 MB firmware image and attaches `EV3-1.10E-custom.bin` + its `.sha256` checksum as a downloadable workflow artifact. Pushing a version tag (e.g. `git tag v1.10E && git push origin v1.10E`) automatically creates a GitHub Release with the firmware binary attached.

---

## Rebuilding `d_usbdev.ko` or the Linux Kernel (Optional)

Prebuilt 1.10E `uBoot`, `uImage`, and `d_*.ko` modules are already included so you can edit and rebuild all userspace firmware (`lms2012`, `c_*`, `uf2d`, UI `.rbf`, scripts) immediately.

If you also want to modify the kernel or `d_usbdev.ko`:
1. Obtain the EV3 Linux 2.6.33-rc4 kernel source tree (e.g., from `mindboards/ev3sources`).
2. Build the kernel using `lms2012/open_first/LEGOBoard.config`.
3. Copy `drivers/usb/gadget/f_mass_storage.c` (and `storage_common.c`) from the kernel tree into `lms2012/d_usbdev/Linuxmod_AM1808/` and apply the 6 documented modifications from `lms2012/d_usbdev/Linuxmod_AM1808/f_mass_storage_ev3_additions.c`.
4. Compile `d_usbdev.ko` against the built kernel tree with `arm-none-linux-gnueabi-` (2009q1-203).

---

## License & Credits

- Original `lms2012` firmware: Copyright (C) 2010–2013 The LEGO Group, licensed under **GPL-2.0-or-later** (see [LICENSE](LICENSE)).
- 1.10E reconstructed additions (`uf2d`, `d_usbdev` patches, `dLcdDrawBitmap` fix, portable `Makefile`, `Dockerfile`) are provided under the same **GPL-2.0-or-later** license.
- LEGO® and MINDSTORMS® are trademarks of the LEGO Group, which is not affiliated with this community reconstruction.
