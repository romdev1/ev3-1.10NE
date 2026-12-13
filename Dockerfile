FROM ubuntu:22.04

ENV DEBIAN_FRONTEND=noninteractive

# Enable i386 runtime so the original 32-bit CodeSourcery 2009q1-203 (GCC 4.3.3)
# cross-compiler runs natively, matching LEGO EV3's glibc 2.8 & ARMv5 EABI target.
RUN dpkg --add-architecture i386 && \
    apt-get update && \
    apt-get install -y --no-install-recommends \
        ca-certificates \
        curl \
        bzip2 \
        tar \
        make \
        perl \
        file \
        util-linux \
        libc6:i386 \
        libstdc++6:i386 \
        zlib1g:i386 \
        libbluetooth-dev \
        libdbus-1-dev \
        libusb-1.0-0-dev && \
    rm -rf /var/lib/apt/lists/*

# Install exact LEGO EV3 toolchain: Sourcery G++ Lite 2009q1-203 (GCC 4.3.3, glibc 2.8)
ARG TOOLCHAIN_URL="https://raw.githubusercontent.com/RunningFruits/arm-none-linux-gnueabi-gcc-files/master/arm-2009q1-203-arm-none-linux-gnueabi-i686-pc-linux-gnu.tar.bz2"
ARG TOOLCHAIN_FALLBACK="https://people.freebsd.org/~danfe/arm-none-linux-gnueabi-gcc-files/arm-2009q1-203-arm-none-linux-gnueabi-i686-pc-linux-gnu.tar.bz2"

RUN mkdir -p /opt/arm-2009q1 && \
    (curl -fSL "$TOOLCHAIN_URL" -o /tmp/toolchain.tar.bz2 || curl -fSL "$TOOLCHAIN_FALLBACK" -o /tmp/toolchain.tar.bz2) && \
    tar -xjf /tmp/toolchain.tar.bz2 -C /opt/arm-2009q1 --strip-components=1 && \
    rm -f /tmp/toolchain.tar.bz2

# Copy architecture-independent headers (bluetooth, dbus, libusb) into a clean
# EV3 include directory and provide 32-bit little-endian dbus-arch-deps.h for ARMv5
RUN mkdir -p /opt/ev3-include && \
    cp -r /usr/include/bluetooth /opt/ev3-include/ && \
    cp -r /usr/include/dbus-1.0/dbus /opt/ev3-include/ && \
    cp -r /usr/include/libusb-1.0 /opt/ev3-include/ && \
    cp /usr/lib/x86_64-linux-gnu/dbus-1.0/include/dbus/dbus-arch-deps.h /opt/ev3-include/dbus/dbus-arch-deps.h && \
    sed -i 's/typedef long dbus_int64_t;/typedef long long dbus_int64_t;/' /opt/ev3-include/dbus/dbus-arch-deps.h && \
    sed -i 's/typedef unsigned long dbus_uint64_t;/typedef unsigned long long dbus_uint64_t;/' /opt/ev3-include/dbus/dbus-arch-deps.h && \
    sed -i 's/#define DBUS_INT64_CONSTANT(val)  (val##L)/#define DBUS_INT64_CONSTANT(val)  (val##LL)/' /opt/ev3-include/dbus/dbus-arch-deps.h && \
    sed -i 's/#define DBUS_UINT64_CONSTANT(val) (val##UL)/#define DBUS_UINT64_CONSTANT(val) (val##ULL)/' /opt/ev3-include/dbus/dbus-arch-deps.h && \
    sed -i 's/#define DBUS_INT64_MODIFIER "l"/#define DBUS_INT64_MODIFIER "ll"/' /opt/ev3-include/dbus/dbus-arch-deps.h

ENV PATH="/opt/arm-2009q1/bin:${PATH}"
ENV CROSS_COMPILE="arm-none-linux-gnueabi-"
ENV EV3_EXTRA_INC="/opt/ev3-include"

# Helper entrypoint that stages sources into Linux tmpfs/ext4 (/tmp/src) so the
# 32-bit CodeSourcery 2009q1 compiler and tar/mkfs.cramfs work seamlessly even
# when /workspace is a Windows/macOS host bind mount (64-bit inodes / no symlinks).
RUN printf '#!/bin/sh\n\
set -e\n\
TARGET="${*:-all}"\n\
rm -rf /tmp/src\n\
cp -r /workspace/lms2012 /tmp/src\n\
cd /tmp/src\n\
make -B $TARGET\n\
cp -f lms2012/Linux_AM1808/lms2012 /workspace/lms2012/lms2012/Linux_AM1808/lms2012\n\
cp -f lms2012/Linux_AM1808/sys/lms2012 /workspace/lms2012/lms2012/Linux_AM1808/sys/lms2012\n\
cp -f lms2012/Linux_AM1808/sys/uf2d /workspace/lms2012/lms2012/Linux_AM1808/sys/uf2d\n\
cp -f lms2012/Linux_AM1808/sys/ne_splash /workspace/lms2012/lms2012/Linux_AM1808/sys/ne_splash\n\
cp -f lms2012/Linux_AM1808/sys/ne_songs /workspace/lms2012/lms2012/Linux_AM1808/sys/ne_songs\n\
cp -f lms2012/Linux_AM1808/sys/lib/*.so /workspace/lms2012/lms2012/Linux_AM1808/sys/lib/\n\
if [ -f open_first/EV3-1.10NE-custom.bin ]; then\n\
  cp -f open_first/EV3-1.10NE-custom.bin /workspace/lms2012/open_first/EV3-1.10NE-custom.bin\n\
fi\n\
' > /usr/local/bin/ev3-build && chmod +x /usr/local/bin/ev3-build

WORKDIR /workspace/lms2012

ENTRYPOINT ["/usr/local/bin/ev3-build"]
CMD ["all"]
