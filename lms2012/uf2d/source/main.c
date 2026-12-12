/*
 * uf2d/source/main.c
 *
 * NBD (Network Block Device) server and supervisor loop for EV3 1.10E UF2 drive.
 * Reconstructed from LME-EV3_Firmware_1.10E.bin (/home/root/lms2012/sys/uf2d).
 */

#define _GNU_SOURCE
#include <assert.h>
#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/nbd.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "uf2d.h"

#ifndef NBD_SET_SOCK
#define NBD_SET_SOCK        _IO(0xab, 0)
#define NBD_SET_BLKSIZE     _IO(0xab, 1)
#define NBD_DO_IT           _IO(0xab, 3)
#define NBD_CLEAR_SOCK      _IO(0xab, 4)
#define NBD_CLEAR_QUE       _IO(0xab, 5)
#define NBD_SET_SIZE_BLOCKS _IO(0xab, 7)
#endif

static const char *dev_path = "/dev/nbd0";
static int nbd = -1;
static int sp[2];
static int sk = -1;
static struct nbd_request request;
static struct nbd_reply reply;

static uint64_t ntohll_u64(uint64_t v)
{
    uint32_t lo = (uint32_t)(v & 0xffffffffULL);
    uint32_t hi = (uint32_t)(v >> 32);
    return ((uint64_t)ntohl(lo) << 32) | (uint64_t)ntohl(hi);
}

static void set_active(int active)
{
    int fd = open("/sys/devices/platform/musb_hdrc/gadget/lun0/active", O_WRONLY);
    if (fd >= 0) {
        if (write(fd, active ? "1" : "0", 1) < 0) {
            /* ignored */
        }
        close(fd);
    }
}

void logmsg(const char *fmt, ...)
{
    va_list ap;
    char *msg = NULL;
    char *full = NULL;
    int fd;

    va_start(ap, fmt);
    if (vasprintf(&msg, fmt, ap) < 0) {
        va_end(ap);
        return;
    }
    va_end(ap);

    if (asprintf(&full, msg[0] == '<' ? "%s\n" : "<6>%s\n", msg) >= 0) {
        fd = open("/dev/kmsg", O_WRONLY);
        if (fd >= 0) {
            if (write(fd, full, strlen(full)) < 0) {
                /* ignored */
            }
            close(fd);
        }
        free(full);
    }
    free(msg);
}

static void xioctl(unsigned long req, unsigned long arg)
{
    if (ioctl(nbd, req, arg) < 0) {
        logmsg("<4>ioctl(%ud) failed [%s]", (unsigned int)req, strerror(errno));
        exit(1);
    }
}

static void nbd_child(void)
{
    close(sp[0]);
    xioctl(NBD_SET_SOCK, (unsigned long)sp[1]);
    xioctl(NBD_DO_IT, 0);
    xioctl(NBD_CLEAR_QUE, 0);
    xioctl(NBD_CLEAR_SOCK, 0);
    exit(0);
}

static void write_all(int fd, const void *buf, size_t count)
{
    const uint8_t *p = (const uint8_t *)buf;
    while (count > 0) {
        ssize_t n = write(fd, p, count);
        if (n < 0) {
            logmsg("<4>write failed on fd:%d", fd);
            exit(1);
        }
        p += n;
        count -= (size_t)n;
    }
}

static void read_all(int fd, void *buf, size_t count)
{
    uint8_t *p = (uint8_t *)buf;
    while (count > 0) {
        ssize_t n = read(fd, p, count);
        if (n < 0) {
            logmsg("<4>read failed on fd:%d", fd);
            exit(1);
        }
        p += n;
        count -= (size_t)n;
    }
}

static void handle_read(uint32_t block_no, uint32_t num_blocks)
{
    uint8_t buf[NBD_BLOCK_SIZE];
    uint32_t i;

    logmsg("read @%d len=%d", (int)block_no, (int)num_blocks);
    reply.error = 0;
    write_all(sk, &reply, sizeof(reply));

    for (i = 0; i < num_blocks; i++) {
        read_block(block_no + i, buf);
        write_all(sk, buf, sizeof(buf));
    }
}

static void handle_write(uint32_t block_no, uint32_t num_blocks)
{
    uint8_t buf[NBD_BLOCK_SIZE];
    uint32_t i;

    logmsg("write @%d len=%d", (int)block_no, (int)num_blocks);
    for (i = 0; i < num_blocks; i++) {
        read_all(sk, buf, sizeof(buf));
        write_block(block_no + i, buf);
    }

    reply.error = 0;
    write_all(sk, &reply, sizeof(reply));
}

static void runNBD(void)
{
    int err;
    int fd;

    init_fat();

    err = socketpair(AF_UNIX, SOCK_STREAM, 0, sp);
    assert(err >= 0);

    nbd = open(dev_path, O_RDWR);
    assert(nbd >= 0);

    xioctl(BLKFLSBUF, 0);
    xioctl(NBD_SET_BLKSIZE, NBD_BLOCK_SIZE);
    xioctl(NBD_SET_SIZE_BLOCKS, NBD_NUM_BLOCKS);
    xioctl(NBD_CLEAR_SOCK, 0);

    if (fork() == 0) {
        nbd_child();
    }

    /* Trigger kernel block device size/state update */
    fd = open(dev_path, O_RDONLY);
    assert(fd != -1);
    close(fd);

    close(sp[1]);
    sk = sp[0];

    reply.magic = htonl(NBD_REPLY_MAGIC);
    reply.error = 0;

    for (;;) {
        ssize_t nread = read(sk, &request, sizeof(request));
        if (nread < 0) {
            logmsg("<4>nbd read err %s", strerror(errno));
            exit(1);
        }
        if (nread == 0) {
            return;
        }
        assert(nread == (ssize_t)sizeof(request));

        memcpy(reply.handle, request.handle, sizeof(reply.handle));
        reply.error = 0;

        assert(request.magic == htonl(NBD_REQUEST_MAGIC));

        uint32_t len = ntohl(request.len);
        assert((len & 511) == 0);

        uint64_t from = ntohll_u64(request.from);
        assert((from & 511) == 0);

        uint32_t cmd = ntohl(request.type);
        switch (cmd) {
        case NBD_CMD_READ:
            handle_read((uint32_t)(from >> 9), len >> 9);
            break;
        case NBD_CMD_WRITE:
            handle_write((uint32_t)(from >> 9), len >> 9);
            break;
        case NBD_CMD_DISC:
            return;
        default:
            logmsg("<4>invalid cmd: %d", (int)cmd);
            exit(1);
        }
    }
}

int main(int argc, char **argv)
{
    if (daemon(0, 1) < 0) {
        /* continue anyway, matching binary */
    }

    if (argc > 1) {
        dev_path = argv[1];
    }

    for (;;) {
        pid_t pid = fork();
        if (pid == 0) {
            runNBD();
            return 0;
        }

        sleep(1);
        set_active(1);

        int status = 0;
        waitpid(pid, &status, 0);
        set_active(0);

        if (WIFEXITED(status) && WEXITSTATUS(status) == 0) {
            sleep(2);
        } else {
            logmsg("abnormal child return, %d, exit: %d, signal: %d",
                   (int)pid,
                   WIFEXITED(status) ? WEXITSTATUS(status) : -1,
                   WIFSIGNALED(status) ? WTERMSIG(status) : -1);
            sleep(5);
        }
    }
}
