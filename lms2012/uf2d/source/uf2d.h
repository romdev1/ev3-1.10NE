/*
 * uf2d - EV3 1.10E Virtual USB Mass Storage (FAT16 / UF2) NBD Daemon
 *
 * Reconstructed from LME-EV3_Firmware_1.10E.bin (/home/root/lms2012/sys/uf2d).
 * Works in tandem with the modified d_usbdev.ko composite USB gadget driver.
 */

#ifndef UF2D_H
#define UF2D_H

#include <stdint.h>
#include <stddef.h>

/* UF2 block format (512 bytes) */
#define UF2_MAGIC_START0         0x0A324655U /* "UF2\n" */
#define UF2_MAGIC_START1         0x9E5D5157U
#define UF2_MAGIC_END            0x0AB16F30U
#define UF2_FLAG_FILE_CONTAINER  0x00001000U

typedef struct {
    uint32_t magicStart0;
    uint32_t magicStart1;
    uint32_t flags;
    uint32_t targetAddr;
    uint32_t payloadSize;
    uint32_t blockNo;
    uint32_t numBlocks;
    uint32_t fileSize;
    uint8_t  data[476];
    uint32_t magicEnd;
} UF2_Block;

/* Magic sector written by d_usbdev.ko shutdown_server() on USB disconnect */
#define UF2D_SHUTDOWN_MAGIC0     0x20DA6D81U
#define UF2D_SHUTDOWN_MAGIC1     0x747E09D4U

/* ioctl command to inject a 1024-byte HID packet into /dev/lms_usbdev */
#define EV3_USBDEV_IOCTL_INJECT  0x4400746CU /* _IOW('t', 'l', char[1024]) */

/* Virtual NBD block device geometry */
#define NBD_NUM_BLOCKS           65000U
#define NBD_BLOCK_SIZE           512U

/* Shared functions between main.c and fat.c */
void logmsg(const char *fmt, ...);
void init_fat(void);
void read_block(uint32_t block_no, uint8_t *dst);
void write_block(uint32_t block_no, const uint8_t *data);

#endif /* UF2D_H */
