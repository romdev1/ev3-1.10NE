# LEGO MINDSTORMS EV3 Firmware 1.10E — Исходный код

[![Build EV3 1.10E Firmware](https://github.com/romdev1/ev3sources/actions/workflows/build-firmware.yml/badge.svg)](https://github.com/romdev1/ev3sources/actions/workflows/build-firmware.yml)

[English](README.md) | **Русский** | [Suomi](README.fi.md)

Восстановленное полное дерево исходного кода и воспроизводимая среда сборки в Docker для прошивки **LEGO MINDSTORMS EV3 1.10E** (версия с поддержкой Microsoft MakeCode и виртуального USB-накопителя UF2). Проект основан на официально опубликованных исходниках LEGO `lms2012` (1.09) и побайтовом/дизассемблерном анализе оригинального образа `LME-EV3_Firmware_1.10E.bin`.

---

## Что изменилось между 1.09 и 1.10E

Побайтовое сравнение и анализ таблиц символов между официальной версией `1.09` и `LME-EV3_Firmware_1.10E.bin` показали, что около 98% прошивки совпадает с `1.09`. Все реальные отличия восстановлены в этом репозитории:

| Компонент | Статус относительно 1.09 | Подробности |
|---|---|---|
| Виртуальная машина `lms2012` (`lms2012`, `validate`, `c_branch`, `c_compare`, `c_math`, `c_move`, `c_timer`) | Только обновление версии | `VERS 1.10` + `#define EDUCATIONVERS` в `lms2012/source/lms2012.h`; `BYTECODE_VERSION 1.10` в `lms2012/source/bytecodes.h` (пересобранный бинарник совпадает с официальным 1.10E до байта: **122 762 Б**). |
| `c_input`, `c_memory`, `c_output`, `c_sound` | Идентичны | Пересобранные `.so`-библиотеки совпадают с официальными 1.10E по размеру байт-в-байт. |
| `c_com` (`libc_com.so`) | Только переключение макроса | Сборка с `#define EDUCATIONVERS` (переключает строки Apple MFi на `9YZJD9MXPZ` / `com.lego.education.ev3`). Добавлен `#include <linux/i2c.h>` в `c_i2c.c` для автономной сборки без PSP SDK. |
| `c_ui` (`libc_ui.so`) | Изменена 1 функция | В `dLcdDrawBitmap()` (`c_ui/source/d_lcd.c`) добавлено обнуление отрицательных координат (`if (X0 < 0) X0 = 0; if (Y0 < 0) Y0 = 0;`). |
| `uf2d` (`lms2012/uf2d/`) | **Новый демон (восстановлен на C)** | NBD-сервер виртуальной ФС FAT16 / UF2 на `/dev/nbd0` (65 000 × 512 Б), генерирует `info_uf2.txt`, `index.html`, `dmesg.txt`, виртуальные папки (`Projects`, `SD Card`, `USB Stick`, `Temporary Logs`, `Permanent Logs`), распаковывает `.uf2` и автоматически запускает `.rbf` через `ioctl(0x4400746c)` в `/dev/lms_usbdev`. |
| `d_usbdev` (`d_usbdev/Linuxmod_AM1808/`) | **Композитный USB-драйвер** | Объединяет LEGO HID (`f_rudolf`) и `f_mass_storage` из Linux 2.6.33-rc4 (`file=/dev/nbd0`), добавляет `Device1Ioctl` (`0x4400746c`), sysfs-атрибут `lun0/active` и `shutdown_server()` с магическим сектором `{0x20da6d81, 0x747e09d4}` по смещению `50000 * 512`. См. `f_mass_storage_ev3_additions.c`. |
| Остальные 11 модулей ядра (`d_*.ko`) | Идентичны | Без изменений относительно 1.09. |
| Ядро Linux (`uImage`, 2.6.33-rc4) | 2 опции в `.config` | Точный `IKCONFIG` извлечён в `open_first/LEGOBoard.config`: `+CONFIG_BLK_DEV_NBD=y` и `+CONFIG_MUSB_PIO_ONLY=y` (вместо TI CPPI41 DMA). |
| Загрузчик U-Boot (`open_first/uBoot`) | Обновлено окружение | Извлечён из 1.10E (`loadaddr=0xC0700000`, чтение ядра `0x200000`, убран флаг `quiet`). |
| Скрипты rootfs и Wi-Fi (`open_first/rootfs_overlay/`) | Обновлены | `sys/init` запускает `uf2d&` и передаёт `file=/dev/nbd0` в `d_usbdev.ko`; `ev3init.sh` загружает `rtl8192cu.ko` (вместо `edimax01.ko`) и выполняет `/mnt/ramdisk/rc.local`. |

---

## Быстрый старт: сборка через Docker

Прилагаемый `Dockerfile` устанавливает **оригинальный кросс-компилятор LEGO EV3** (`Sourcery G++ Lite 2009q1-203`, GCC 4.3.3, glibc 2.8), благодаря чему собранные бинарники на 100% совместимы по ABI с блоком EV3.

### 1. Сборка Docker-образа с тулчейном (один раз)
```bash
docker build -t ev3-110e-builder .
```

### 2. Компиляция всего userspace (`libc_*.so`, `lms2012`, `uf2d`)
```bash
# Linux / macOS
docker run --rm -v "$(pwd):/workspace" ev3-110e-builder all

# Windows PowerShell
docker run --rm -v "${PWD}:/workspace" ev3-110e-builder all
```

### 3. Сборка полного 16 МБ образа прошивки (`.bin`)
```bash
# Linux / macOS
docker run --rm -v "$(pwd):/workspace" ev3-110e-builder firmware

# Windows PowerShell
docker run --rm -v "${PWD}:/workspace" ev3-110e-builder firmware
```
Готовый образ прошивки размером `16 384 000` байт сохраняется по пути:
```
lms2012/open_first/EV3-1.10E-custom.bin
```

### Автоматическая сборка в GitHub Actions
При каждом пуше в `main`, pull request или ручном запуске (`Actions → Build EV3 1.10E Firmware → Run workflow`) автоматически собирается и проверяется 16 МБ образ прошивки, а `EV3-1.10E-custom.bin` и его контрольная сумма `.sha256` загружаются в артефакты сборки. При пуше тега версии (например, `git tag v1.10E && git push origin v1.10E`) автоматически создаётся **GitHub Release** с прикреплённым бинарным образом.

---

## Пересборка `d_usbdev.ko` или ядра Linux (опционально)

Готовые `uBoot`, `uImage` и модули `d_*.ko` из 1.10E уже включены в репозиторий, поэтому редактировать и пересобирать весь userspace (`lms2012`, `c_*`, `uf2d`, UI `.rbf`, скрипты) можно сразу.

Если потребуется изменить само ядро или `d_usbdev.ko`:
1. Получите дерево исходного кода ядра EV3 Linux 2.6.33-rc4 (например, из `mindboards/ev3sources`).
2. Соберите ядро с конфигом `lms2012/open_first/LEGOBoard.config`.
3. Скопируйте `drivers/usb/gadget/f_mass_storage.c` (и `storage_common.c`) из дерева ядра в `lms2012/d_usbdev/Linuxmod_AM1808/` и примените 6 правок, описанных в `lms2012/d_usbdev/Linuxmod_AM1808/f_mass_storage_ev3_additions.c`.
4. Соберите `d_usbdev.ko` против собранного дерева ядра тулчейном `arm-none-linux-gnueabi-` (2009q1-203).

---

## Лицензия и благодарности

- Оригинальная прошивка `lms2012`: Copyright (C) 2010–2013 The LEGO Group, распространяется под лицензией **GPL-2.0-or-later** (см. [LICENSE](LICENSE)).
- Восстановленные изменения 1.10E (`uf2d`, правки `d_usbdev`, исправление `dLcdDrawBitmap`, переносной `Makefile`, `Dockerfile`) распространяются под той же лицензией **GPL-2.0-or-later**.
- LEGO® и MINDSTORMS® являются товарными знаками The LEGO Group; проект является независимой реконструкцией сообщества и не аффилирован с The LEGO Group.
