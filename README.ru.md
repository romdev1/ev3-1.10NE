# Кастомная прошивка LEGO EV3 1.10NE — *A new era for EV3*

[![Build EV3 1.10NE Firmware](https://github.com/romdev1/ev3-1.10NE/actions/workflows/build-firmware.yml/badge.svg)](https://github.com/romdev1/ev3-1.10NE/actions/workflows/build-firmware.yml)

[English](README.md) | **Русский**

Кастомная прошивка **1.10NE** (*New Era*) для **LEGO EV3**, созданная на основе исходников **EV3 1.10E** ([romdev1/ev3sources](https://github.com/romdev1/ev3sources)). Полностью совместима со стандартными программами EV3, MakeCode UF2 и BrickCode, добавляя собственный экран загрузки, встроенный плеер пользовательских песен и сверхбыструю загрузку программ по USB-кабелю.

---

## Что нового в 1.10NE

1. **Экран загрузки «A new era for EV3»**
   - Заменяет надпись **MINDSTORMS** на **«A new era for EV3»** на раннем этапе загрузки Linux (`ne_splash` в `/etc/rcS.d/S04ne_splash` и `ev3init.sh`), при запуске `lms2012` (`cUiShowBootSplash`), на экране выполнения программ (`mindstorms.xbm`), экране выключения (`mindstorms.rgf`) и в `info_uf2.txt`.
2. **Версия прошивки `V1.10NE`**
   - Отображается как **`V1.10NE`** в меню *Brick Info* (`Brick Info.rbf` пропатчен для вывода полной строки, буфер `FWVERS_SIZE` расширен) и в `GET_VERSION`, сохраняя совместимость `BYTECODE_VERSION = 1.10`.
3. **Свои песни на EV3 (вкладка приложений рядом с Port View)**
   - В 3-й вкладке блока EV3 (где *Port View*, *Motor Control*, *IR Control*, *Brick Program*) добавлено приложение **Songs**.
   - Снято стандартное ограничение EV3 в 8 секунд — песни любой длительности воспроизводятся из:
     - Внутренней памяти: `/mnt/ramdisk/songs` (сохраняется после выключения)
     - SD-карты: `/media/card/songs` и `/media/card`
     - USB-флешки: `/media/usb/songs` и `/media/usb`
     - Встроенных демо-мелодий
   - Поддерживаются форматы **`.wav`** (8/16-бит PCM и 4-бит Microsoft IMA-ADPCM, моно/стерео, любая частота дискретизации с ресемплингом на лету до 8 кГц), **`.rsf`** (RAW и ADPCM, включая длинные файлы) и мелодии **`.rtttl` / `.rmd`**.
   - Загружать свои треки (включая **MP3, WAV, OGG, M4A, FLAC** с автоматической конвертацией в компактный 8 кГц IMA-ADPCM WAV ~4 КБ/с) можно прямо из **BrickCode** (*Upload Songs (1.10NE)*) или через автономную веб-страницу [`tools/songs-uploader.html`](tools/songs-uploader.html) в Chrome/Edge по USB-кабелю.
4. **Сверхбыстрая загрузка по кабелю `1.10NE Turbo USB` (`0xB0`–`0xB5`)**
   - Выделенный цикл приёма WebHID внутри `libc_com.so` с конвейерными окнами по 16 пакетов, выборочной переотправкой (NACK), проверкой CRC-32, распаковкой сжатия Deflate (RFC 1951) прямо на блоке EV3, мгновенной остановкой старой программы и автозапуском `.rbf`.
   - Не требует установки дополнительных драйверов на Windows/macOS/Linux (используется штатный USB 2.0 High-Speed 1024-байтовый HID-интерфейс EV3).

---

## Сборка через Docker

```bash
# 1. Собрать контейнер с оригинальным компилятором ARMv5 (один раз)
docker build -t ev3-110ne-builder .

# 2. Собрать готовый 16 МБ образ прошивки (.bin)
docker run --rm -v "${PWD}:/workspace" ev3-110ne-builder firmware
```

Готовый образ (ровно 16 384 000 байт) появится по пути:
```
lms2012/open_first/EV3-1.10NE-custom.bin
```

---

## Лицензия

Основано на открытых исходниках LEGO `lms2012` и [romdev1/ev3sources](https://github.com/romdev1/ev3sources), лицензия **GPL-2.0-or-later** ([LICENSE](LICENSE)).
