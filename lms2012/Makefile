# Portable Makefile for LEGO EV3 Custom Firmware 1.10NE (ARMv5 / AM1808)
# Uses Sourcery G++ Lite 2009q1-203 (arm-none-linux-gnueabi-gcc 4.3.3, glibc 2.8)

CROSS_COMPILE ?= arm-none-linux-gnueabi-
CC            := $(CROSS_COMPILE)gcc
STRIP         := $(CROSS_COMPILE)strip

EV3_EXTRA_INC ?= /opt/ev3-include
BUILD_DIR     ?= /tmp/ev3-build
SYSROOT_LIB   := $(BUILD_DIR)/sysroot/lib
OUT_ROOT      := lms2012/Linux_AM1808
OUT_SYS       := $(OUT_ROOT)/sys
OUT_LIB       := $(OUT_SYS)/lib

COMMON_INC := \
	-Ilms2012/source \
	-Ic_com/source \
	-Ic_input/source \
	-Ic_memory/source \
	-Ic_output/source \
	-Ic_sound/source \
	-Ic_ui/source \
	-I$(EV3_EXTRA_INC) \
	-I$(EV3_EXTRA_INC)/libusb-1.0

CFLAGS_LIB := $(COMMON_INC) -O0 -fPIC -Wall -fmessage-length=0
CFLAGS_VM  := $(COMMON_INC) -O0 -Wall -fmessage-length=0
CFLAGS_UF2 := -Os -Wall -Wextra

LIBS_ALL := \
	$(OUT_LIB)/libc_input.so \
	$(OUT_LIB)/libc_output.so \
	$(OUT_LIB)/libc_memory.so \
	$(OUT_LIB)/libc_sound.so \
	$(OUT_LIB)/libc_ui.so \
	$(OUT_LIB)/libc_com.so

VM_BIN        := $(OUT_SYS)/lms2012
UF2D_BIN      := $(OUT_SYS)/uf2d
NE_SPLASH_BIN := $(OUT_SYS)/ne_splash
NE_SONGS_BIN  := $(OUT_SYS)/ne_songs
FW_BIN        := open_first/EV3-1.10NE-custom.bin

.PHONY: all libs vm uf2d ne_apps sysroot firmware clean

all: sysroot libs vm uf2d ne_apps
	@echo "=== EV3 1.10NE userspace build complete ==="

# Extract target ARM shared libraries (libbluetooth, libdbus-1, libusb-1.0)
# directly from LEGO's official rootfs archive for exact ABI linking
sysroot: $(SYSROOT_LIB)/.stamp

$(SYSROOT_LIB)/.stamp: open_first/lmsfs_without_telnet.tar.bz2
	@mkdir -p $(SYSROOT_LIB)
	tar -xjf $< -C $(BUILD_DIR)/sysroot \
		usr/lib/libbluetooth.so.3.10.1 usr/lib/libbluetooth.so.3 \
		usr/lib/libdbus-1.so.3.4.0 usr/lib/libdbus-1.so.3 \
		usr/lib/libusb-1.0.so.0.0.0 usr/lib/libusb-1.0.so.0
	ln -sf ../usr/lib/libbluetooth.so.3 $(SYSROOT_LIB)/libbluetooth.so
	ln -sf ../usr/lib/libbluetooth.so.3 $(SYSROOT_LIB)/libbluetooth.so.3
	ln -sf ../usr/lib/libdbus-1.so.3 $(SYSROOT_LIB)/libdbus-1.so
	ln -sf ../usr/lib/libdbus-1.so.3 $(SYSROOT_LIB)/libdbus-1.so.3
	ln -sf ../usr/lib/libusb-1.0.so.0 $(SYSROOT_LIB)/libusb-1.0.so
	ln -sf ../usr/lib/libusb-1.0.so.0 $(SYSROOT_LIB)/libusb-1.0.so.0
	touch $@

libs: $(LIBS_ALL)

$(OUT_LIB)/libc_input.so: c_input/source/c_input.c
	@mkdir -p $(OUT_LIB)
	$(CC) $(CFLAGS_LIB) -shared -o $@ $^

$(OUT_LIB)/libc_output.so: c_output/source/c_output.c
	@mkdir -p $(OUT_LIB)
	$(CC) $(CFLAGS_LIB) -shared -o $@ $^

$(OUT_LIB)/libc_memory.so: c_memory/source/c_memory.c
	@mkdir -p $(OUT_LIB)
	$(CC) $(CFLAGS_LIB) -shared -o $@ $^

$(OUT_LIB)/libc_sound.so: c_sound/source/c_sound.c
	@mkdir -p $(OUT_LIB)
	$(CC) $(CFLAGS_LIB) -shared -o $@ $^

$(OUT_LIB)/libc_ui.so: c_ui/source/c_ui.c c_ui/source/d_lcd.c c_ui/source/d_terminal.c
	@mkdir -p $(OUT_LIB)
	$(CC) $(CFLAGS_LIB) -shared -o $@ $^

C_COM_SRCS := \
	c_com/source/c_bt.c \
	c_com/source/c_com.c \
	c_com/source/c_daisy.c \
	c_com/source/c_i2c.c \
	c_com/source/c_md5.c \
	c_com/source/c_ne_turbo.c \
	c_com/source/c_wifi.c \
	c_com/source/os_internal.c \
	c_com/source/os_unix.c \
	c_com/source/wpa_ctrl.c \
	ne_features/tinfl.c

$(OUT_LIB)/libc_com.so: $(C_COM_SRCS) | sysroot
	@mkdir -p $(OUT_LIB)
	$(CC) $(CFLAGS_LIB) -shared -o $@ $^ -L$(SYSROOT_LIB) -Wl,-rpath-link,$(SYSROOT_LIB) -lbluetooth -ldbus-1 -lusb-1.0

VM_SRCS := \
	lms2012/source/c_branch.c \
	lms2012/source/c_compare.c \
	lms2012/source/c_math.c \
	lms2012/source/c_move.c \
	lms2012/source/c_timer.c \
	lms2012/source/lms2012.c \
	lms2012/source/validate.c

vm: $(VM_BIN)

$(VM_BIN): $(VM_SRCS) $(LIBS_ALL) | sysroot
	@mkdir -p $(OUT_SYS)
	$(CC) $(CFLAGS_VM) -o $(OUT_ROOT)/lms2012 $(VM_SRCS) \
		-L$(OUT_LIB) -L$(SYSROOT_LIB) -Wl,-rpath-link,$(OUT_LIB):$(SYSROOT_LIB) \
		-lrt -lusb-1.0 -ldbus-1 -lbluetooth -lm \
		-lc_sound -lc_output -lc_ui -lc_com -lc_input -lc_memory
	cp $(OUT_ROOT)/lms2012 $@

uf2d: $(UF2D_BIN)

$(UF2D_BIN): uf2d/source/main.c uf2d/source/fat.c uf2d/source/uf2d.h
	@mkdir -p $(OUT_SYS)
	$(CC) $(CFLAGS_UF2) -o $@ uf2d/source/main.c uf2d/source/fat.c
	$(STRIP) $@

ne_apps: $(NE_SPLASH_BIN) $(NE_SONGS_BIN)

$(NE_SPLASH_BIN): ne_features/ne_splash.c ne_features/ne_fb.h c_ui/source/mindstorms.xbm
	@mkdir -p $(OUT_SYS)
	$(CC) -Os -Wall -Wextra -o $@ ne_features/ne_splash.c
	$(STRIP) $@

$(NE_SONGS_BIN): ne_features/ne_songs.c ne_features/ne_fb.h
	@mkdir -p $(OUT_SYS)
	$(CC) -Os -Wall -Wextra -o $@ ne_features/ne_songs.c
	$(STRIP) $@

# Pack complete flashable 16MB EV3 1.10NE firmware image (open_first/EV3-1.10NE-custom.bin)
firmware: all
	@echo "=== Building EV3 1.10NE cramfs rootfs and 16MB firmware image ==="
	@rm -rf $(BUILD_DIR)/fs $(BUILD_DIR)/ud
	@mkdir -p $(BUILD_DIR)/fs $(BUILD_DIR)/ud
	tar -xjf open_first/lmsfs_without_telnet.tar.bz2 -C $(BUILD_DIR)/fs
	cp -a $(OUT_ROOT)/. $(BUILD_DIR)/fs/home/root/lms2012/
	cp open_first/rootfs_overlay/etc/fstab $(BUILD_DIR)/fs/etc/fstab
	cp open_first/rootfs_overlay/etc/hostname $(BUILD_DIR)/fs/etc/hostname
	cp open_first/rootfs_overlay/etc/init.d/ev3init.sh $(BUILD_DIR)/fs/etc/init.d/ev3init.sh
	cp open_first/rootfs_overlay/etc/init.d/ne_splash $(BUILD_DIR)/fs/etc/init.d/ne_splash
	sed -i 's/\r$$//' $(BUILD_DIR)/fs/etc/fstab $(BUILD_DIR)/fs/etc/hostname \
		$(BUILD_DIR)/fs/etc/init.d/ev3init.sh $(BUILD_DIR)/fs/etc/init.d/ne_splash \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/init $(BUILD_DIR)/fs/home/root/lms2012/sys/ctrl \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/run $(BUILD_DIR)/fs/home/root/lms2012/sys/exit
	chmod 755 $(BUILD_DIR)/fs/etc/init.d/ev3init.sh $(BUILD_DIR)/fs/etc/init.d/ne_splash
	ln -sf ../init.d/ne_splash $(BUILD_DIR)/fs/etc/rcS.d/S04ne_splash
	rm -f $(BUILD_DIR)/fs/lib/modules/2.6.33-rc4/kernel/drivers/net/wireless/edimax01.ko
	cp open_first/rootfs_overlay/lib/modules/2.6.33-rc4/kernel/drivers/net/wireless/rtl8192cu.ko \
		$(BUILD_DIR)/fs/lib/modules/2.6.33-rc4/kernel/drivers/net/wireless/rtl8192cu.ko
	mkdir -p $(BUILD_DIR)/fs/media/card $(BUILD_DIR)/fs/media/usb
	mv $(BUILD_DIR)/fs/home/root/lms2012/apps $(BUILD_DIR)/ud/
	mv $(BUILD_DIR)/fs/home/root/lms2012/prjs $(BUILD_DIR)/ud/
	mv $(BUILD_DIR)/fs/home/root/lms2012/sys/settings $(BUILD_DIR)/ud/
	mkdir -p $(BUILD_DIR)/ud/bluetooth $(BUILD_DIR)/ud/prjs/BrkDL_SAVE $(BUILD_DIR)/ud/songs
	ln -s /mnt/ramdisk/apps/ $(BUILD_DIR)/fs/home/root/lms2012/apps
	ln -s /mnt/ramdisk/prjs/ $(BUILD_DIR)/fs/home/root/lms2012/prjs
	ln -s /mnt/ramdisk/songs/ $(BUILD_DIR)/fs/home/root/lms2012/songs
	ln -s /mnt/ramdisk/settings/ $(BUILD_DIR)/fs/home/root/lms2012/sys/settings
	rm -f $(BUILD_DIR)/fs/home/root/.ash_history \
		$(BUILD_DIR)/fs/home/root/lms2012/d_iic_test \
		$(BUILD_DIR)/fs/home/root/lms2012/makefile \
		$(BUILD_DIR)/fs/home/root/lms2012/objects.mk \
		$(BUILD_DIR)/fs/home/root/lms2012/sources.mk \
		$(BUILD_DIR)/fs/home/root/lms2012/source/subdir.mk \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/10-lms.rules \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/gdbinit \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/lib/dummy
	sed -i 's/\#\//\//g' $(BUILD_DIR)/fs/home/root/lms2012/sys/exit
	chmod 755 $(BUILD_DIR)/fs/home/root/lms2012 \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/uf2d \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/ne_splash \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/ne_songs \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/init \
		$(BUILD_DIR)/fs/home/root/lms2012/sys/lms2012
	(cd $(BUILD_DIR)/ud && tar -zcf ../fs/etc/def_sett.tgz .)
	mkfs.cramfs $(BUILD_DIR)/fs open_first/EV3.cramfs.bin
	(cd open_first && perl scripts/make_image.pl 0x0 ./uBoot 0x50000 ./uImage 0x250000 ./EV3.cramfs.bin 0xCB0000 "" 0xFA0000 ./EV3-1.10NE-custom.bin)
	@rm -rf $(BUILD_DIR)/fs $(BUILD_DIR)/ud
	@echo "=== Created $(FW_BIN) ==="

clean:
	rm -rf $(BUILD_DIR) open_first/EV3.cramfs.bin $(FW_BIN)
