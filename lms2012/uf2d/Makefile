CROSS_COMPILE ?= arm-none-linux-gnueabi-
CC            := $(CROSS_COMPILE)gcc
STRIP         := $(CROSS_COMPILE)strip
CFLAGS        ?= -Os -Wall -Wextra

TARGET := ../lms2012/Linux_AM1808/sys/uf2d
SRCS   := source/main.c source/fat.c

all: $(TARGET)

$(TARGET): $(SRCS) source/uf2d.h
	$(CC) $(CFLAGS) -o $@ $(SRCS)
	$(STRIP) $@

clean:
	rm -f $(TARGET)

.PHONY: all clean
