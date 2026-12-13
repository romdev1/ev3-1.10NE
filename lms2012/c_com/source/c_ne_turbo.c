/*
 * c_ne_turbo.c - LEGO EV3 1.10NE Turbo USB Upload & Songs Management Protocol
 *
 * Implements high-speed pipelined compressed USB HID deployment (0xB0..0xB3)
 * and custom songs management (0xB4..0xB5) directly inside libc_com.so.
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/time.h>
#include <sys/types.h>
#include <unistd.h>

#include "c_com.h"
#include "c_daisy.h"
#include "c_ne_turbo.h"
#include "../../ne_features/tinfl.h"

#define NE_MAX_TRANSFER_SIZE  (4U * 1024U * 1024U)
#define NE_MAX_RAW_SIZE       (6U * 1024U * 1024U)
#define NE_SONGS_DIR          "/mnt/ramdisk/songs"
#define NE_SD_SONGS_DIR       "/media/card/songs"
#define NE_IDLE_TIMEOUT_MS    2500U

/* External helpers from c_com.c */
extern UWORD cComWriteBuffer(UBYTE *pBuffer, UWORD Size);
extern UBYTE cComDirectCommand(UBYTE *pBuffer, UBYTE *pReply);

static char g_ne_pending_run[256] = {0};

static uint32_t ne_now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)((uint64_t)tv.tv_sec * 1000ULL + (uint64_t)tv.tv_usec / 1000ULL);
}

static uint16_t ne_rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t ne_rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void ne_wr16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
}

static void ne_wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFU);
    p[1] = (uint8_t)((v >> 8) & 0xFFU);
    p[2] = (uint8_t)((v >> 16) & 0xFFU);
    p[3] = (uint8_t)((v >> 24) & 0xFFU);
}

static uint16_t ne_usb_pkt_size(void)
{
    return (FULL_SPEED == cDaisyGetUsbUpStreamSpeed()) ? 64U : 1024U;
}

/* Blocking write helper (retries briefly while USB IN endpoint is busy) */
static int ne_usb_send_now(const uint8_t *buf, uint16_t len)
{
    uint8_t pad[1024];
    uint16_t pkt_sz = ne_usb_pkt_size();
    uint32_t start = ne_now_ms();

    if (len > pkt_sz) len = pkt_sz;
    memset(pad, 0, pkt_sz);
    memcpy(pad, buf, len);

    while ((ne_now_ms() - start) < 500U) {
        if (cComWriteBuffer(pad, pkt_sz) > 0) {
            return 0;
        }
        usleep(100);
    }
    return -1;
}

/* Stop any running PXT/user .elf binaries in prjs/ and stop motors */
static void ne_stop_running_user_elfs(void)
{
    DIR *dp = opendir("/proc");
    struct dirent *de;
    pid_t my_pid = getpid();
    pid_t killed[16];
    int nkilled = 0;

    if (dp) {
        while ((de = readdir(dp)) != NULL && nkilled < 16) {
            char cmdpath[64];
            char cmdline[256];
            int fd;
            ssize_t n;
            pid_t pid;

            if (!isdigit((unsigned char)de->d_name[0])) continue;
            pid = (pid_t)atoi(de->d_name);
            if (pid <= 1 || pid == my_pid) continue;

            snprintf(cmdpath, sizeof(cmdpath), "/proc/%d/cmdline", (int)pid);
            fd = open(cmdpath, O_RDONLY);
            if (fd < 0) continue;
            n = read(fd, cmdline, sizeof(cmdline) - 1);
            close(fd);
            if (n <= 0) continue;
            cmdline[n] = '\0';

            if (strstr(cmdline, ".elf") != NULL &&
                (strstr(cmdline, "/prjs/") != NULL || strstr(cmdline, "../prjs/") != NULL)) {
                kill(pid, SIGTERM);
                killed[nkilled++] = pid;
            }
        }
        closedir(dp);
    }

    if (nkilled > 0) {
        /* Wait briefly for graceful exit, then SIGKILL stragglers */
        int wait_ms;
        for (wait_ms = 0; wait_ms < 120; wait_ms += 10) {
            int alive = 0, i;
            for (i = 0; i < nkilled; i++) {
                if (kill(killed[i], 0) == 0) alive = 1;
            }
            if (!alive) break;
            usleep(10000);
        }
        {
            int i;
            for (i = 0; i < nkilled; i++) {
                if (kill(killed[i], 0) == 0) {
                    kill(killed[i], SIGKILL);
                }
            }
        }
        /* Safety: stop motors via /dev/lms_pwm */
        {
            int pfd = open("/dev/lms_pwm", O_WRONLY);
            if (pfd >= 0) {
                uint8_t stop_motors[3] = { 0xA3, 0x0F, 0x00 }; /* opOUTPUT_STOP, all 4 ports, float */
                if (write(pfd, stop_motors, 3) < 0) {
                    /* ignore */
                }
                close(pfd);
            }
        }
    }
}

/* Validate & normalize allowed destination paths for 1.10NE Turbo Deploy */
static int ne_resolve_safe_path(const char *in_path, char *out_path, size_t out_sz)
{
    const char *p = in_path;
    if (!p || !*p || strlen(p) > 200) return -1;

    /* Reject path traversal inside subpaths */
    if (strstr(p, "/../") != NULL || strstr(p, "\\") != NULL) return -1;
    if (strlen(p) >= 3 && strcmp(p + strlen(p) - 3, "/..") == 0) return -1;

    if (strncmp(p, "../prjs/", 8) == 0) {
        snprintf(out_path, out_sz, "/mnt/ramdisk/prjs/%s", p + 8);
        return 0;
    }
    if (strncmp(p, "../songs/", 9) == 0) {
        snprintf(out_path, out_sz, "%s/%s", NE_SONGS_DIR, p + 9);
        return 0;
    }
    if (strncmp(p, "/mnt/ramdisk/prjs/", 18) == 0 ||
        strncmp(p, "/mnt/ramdisk/songs/", 19) == 0 ||
        strncmp(p, "/media/card/songs/", 18) == 0 ||
        strncmp(p, "/media/usb/songs/", 17) == 0) {
        snprintf(out_path, out_sz, "%s", p);
        return 0;
    }
    return -1;
}

static void ne_mkdir_p(const char *filepath)
{
    char tmp[256];
    char *p;
    snprintf(tmp, sizeof(tmp), "%s", filepath);
    for (p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
}

static int ne_write_all_fd(int fd, const uint8_t *buf, size_t len)
{
    while (len > 0) {
        ssize_t n = write(fd, buf, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            return -1;
        }
        buf += n;
        len -= (size_t)n;
    }
    return 0;
}

/* Unpack bundle: [u16 numFiles] { [u16 pathLen][u32 fileSize][u8 modeFlags][path][data] }* */
static UBYTE ne_unpack_bundle(const uint8_t *raw, size_t raw_len,
                              uint32_t *bytes_written_out,
                              char *auto_run_out, size_t auto_run_sz)
{
    size_t pos = 0;
    uint16_t num_files, i;
    uint32_t total_written = 0;

    auto_run_out[0] = '\0';
    if (raw_len < 2) return CORRUPT_FILE;
    num_files = ne_rd16(raw);
    pos = 2;
    if (num_files == 0 || num_files > 64) return CORRUPT_FILE;

    for (i = 0; i < num_files; i++) {
        uint16_t path_len;
        uint32_t file_size;
        uint8_t mode_flags;
        char rel_path[220];
        char abs_path[256];
        int fd;

        if (pos + 7 > raw_len) return CORRUPT_FILE;
        path_len   = ne_rd16(raw + pos);
        file_size  = ne_rd32(raw + pos + 2);
        mode_flags = raw[pos + 6];
        pos += 7;

        if (path_len == 0 || path_len >= sizeof(rel_path) || pos + path_len + file_size > raw_len) {
            return CORRUPT_FILE;
        }
        memcpy(rel_path, raw + pos, path_len);
        rel_path[path_len] = '\0';
        pos += path_len;

        if (ne_resolve_safe_path(rel_path, abs_path, sizeof(abs_path)) < 0) {
            return ILLEGAL_PATH;
        }

        ne_mkdir_p(abs_path);
        /* Unlink first to cleanly avoid ETXTBSY if binary was just executing */
        unlink(abs_path);

        fd = open(abs_path, O_WRONLY | O_CREAT | O_TRUNC, 0777);
        if (fd < 0) {
            return UNKNOWN_ERROR;
        }
        if (file_size > 0 && ne_write_all_fd(fd, raw + pos, file_size) < 0) {
            close(fd);
            return UNKNOWN_ERROR;
        }
        close(fd);

        if (mode_flags & NE_FILE_CHMOD_X) {
            chmod(abs_path, 0777);
        }
        if (mode_flags & NE_FILE_AUTO_RUN) {
            /* Keep relative ../prjs/... path if given, or abs_path */
            snprintf(auto_run_out, auto_run_sz, "%s",
                     (strncmp(rel_path, "../", 3) == 0) ? rel_path : abs_path);
        }

        pos += file_size;
        total_written += file_size;
    }

    *bytes_written_out = total_written;
    return SUCCESS;
}

static void ne_send_window_ack(uint8_t state, uint16_t recv_cnt,
                               const uint8_t *bitmap,
                               uint16_t range_start, uint16_t range_end,
                               uint16_t pkt_sz)
{
    uint8_t rep[1024];
    uint16_t max_missing = (pkt_sz >= 1024) ? 200U : 20U;
    uint16_t miss_cnt = 0;
    uint16_t s;
    uint16_t total_len;

    memset(rep, 0, sizeof(rep));
    rep[2] = 0;
    rep[3] = 0;
    rep[4] = SYSTEM_REPLY;
    rep[5] = NE_CMD_TURBO_ACK;
    rep[6] = state;
    ne_wr16(rep + 7, recv_cnt);

    if (bitmap && range_start <= range_end) {
        for (s = range_start; s <= range_end && miss_cnt < max_missing; s++) {
            if ((bitmap[s >> 3] & (1U << (s & 7U))) == 0) {
                ne_wr16(rep + 11 + miss_cnt * 2U, s);
                miss_cnt++;
            }
        }
    }
    ne_wr16(rep + 9, miss_cnt);
    total_len = (uint16_t)(11U + miss_cnt * 2U);
    ne_wr16(rep, (uint16_t)(total_len - 2U));

    ne_usb_send_now(rep, total_len);
}

/* --- Command Handlers --- */

static void handle_ne_hello(RXBUF *pRxBuf, TXBUF *pTxBuf)
{
    const uint8_t *req = (const uint8_t *)pRxBuf->Buf;
    uint8_t *rep = (uint8_t *)pTxBuf->Buf;
    uint16_t msg_cnt = ne_rd16(req + 2);
    uint16_t cmd_sz  = ne_rd16(req);
    uint8_t flags = (cmd_sz >= 5) ? req[6] : 0;
    uint16_t pkt_sz = ne_usb_pkt_size();
    uint16_t rec_win = (pkt_sz >= 1024) ? 16U : 8U;
    const char *fw_ver = "V1.10NE";
    const char *bname = (const char *)ComInstance.BrickName;
    size_t vlen, blen, pos;

    if (flags & 0x01) {
        ne_stop_running_user_elfs();
    }

    if (!bname || !bname[0]) {
        bname = "EV3";
    }
    vlen = strlen(fw_ver);
    blen = strlen(bname);
    if (blen > 32) blen = 32;

    memset(rep, 0, 64);
    ne_wr16(rep + 2, msg_cnt);
    rep[4] = SYSTEM_REPLY;
    rep[5] = NE_CMD_HELLO;
    rep[6] = SUCCESS;
    rep[7] = 'N';
    rep[8] = 'E';
    rep[9] = 1;       /* Protocol v1 */
    rep[10] = 0x0F;   /* DEFLATE | TURBO_STREAM | SONGS | AUTO_RUN */
    ne_wr16(rep + 11, pkt_sz);
    ne_wr16(rep + 13, rec_win);

    pos = 15;
    memcpy(rep + pos, fw_ver, vlen + 1);
    pos += vlen + 1;
    memcpy(rep + pos, bname, blen);
    rep[pos + blen] = '\0';
    pos += blen + 1;

    ne_wr16(rep, (uint16_t)(pos - 2));
    pTxBuf->BlockLen = (ULONG)pos;
}

static void fill_turbo_done(TXBUF *pTxBuf, uint16_t msg_cnt, UBYTE status,
                            uint32_t elapsed_ms, uint32_t bytes_written, uint8_t auto_run)
{
    uint8_t *rep = (uint8_t *)pTxBuf->Buf;
    memset(rep, 0, 24);
    ne_wr16(rep, 14); /* 16 total - 2 */
    ne_wr16(rep + 2, msg_cnt);
    rep[4] = (status == SUCCESS) ? SYSTEM_REPLY : SYSTEM_REPLY_ERROR;
    rep[5] = NE_CMD_TURBO_DONE;
    rep[6] = status;
    ne_wr32(rep + 7, elapsed_ms);
    ne_wr32(rep + 11, bytes_written);
    rep[15] = auto_run;
    pTxBuf->BlockLen = 16;
}

static void handle_ne_turbo_deploy(RXBUF *pRxBuf, TXBUF *pTxBuf)
{
    const uint8_t *req = (const uint8_t *)pRxBuf->Buf;
    uint16_t msg_cnt = ne_rd16(req + 2);
    uint16_t cmd_sz  = ne_rd16(req);
    uint16_t pkt_sz  = ne_usb_pkt_size();
    uint32_t t_start = ne_now_ms();

    uint8_t flags;
    uint32_t transfer_size, raw_size, expected_crc;
    uint16_t chunk_size, total_chunks;
    uint8_t *rx_buf = NULL;
    uint8_t *bitmap = NULL;
    uint8_t *raw_buf = NULL;
    uint16_t recv_cnt = 0;
    uint32_t last_rx_ms;
    uint8_t ready_pkt[16];
    UBYTE final_status = SUCCESS;
    uint32_t bytes_written = 0;
    char auto_run_path[256];

    auto_run_path[0] = '\0';

    if (cmd_sz < 23) {
        fill_turbo_done(pTxBuf, msg_cnt, SIZE_ERROR, 0, 0, 0);
        return;
    }

    flags         = req[6];
    transfer_size = ne_rd32(req + 7);
    raw_size      = ne_rd32(req + 11);
    expected_crc  = ne_rd32(req + 15);
    chunk_size    = ne_rd16(req + 19);
    total_chunks  = ne_rd16(req + 21);

    if (transfer_size == 0 || transfer_size > NE_MAX_TRANSFER_SIZE ||
        raw_size == 0 || raw_size > NE_MAX_RAW_SIZE ||
        chunk_size == 0 || chunk_size > (pkt_sz - 8U) ||
        total_chunks == 0 ||
        ((uint32_t)total_chunks * (uint32_t)chunk_size) < transfer_size) {
        fill_turbo_done(pTxBuf, msg_cnt, SIZE_ERROR, 0, 0, 0);
        return;
    }

    rx_buf = (uint8_t *)malloc(transfer_size);
    bitmap = (uint8_t *)calloc(((size_t)total_chunks + 7U) / 8U, 1);
    if (!rx_buf || !bitmap) {
        free(rx_buf);
        free(bitmap);
        fill_turbo_done(pTxBuf, msg_cnt, UNKNOWN_ERROR, 0, 0, 0);
        return;
    }

    /* Send READY reply immediately so host begins pipelined streaming */
    memset(ready_pkt, 0, sizeof(ready_pkt));
    ne_wr16(ready_pkt, 7); /* 9 total - 2 */
    ne_wr16(ready_pkt + 2, msg_cnt);
    ready_pkt[4] = SYSTEM_REPLY;
    ready_pkt[5] = NE_CMD_TURBO_DEPLOY;
    ready_pkt[6] = SUCCESS;
    ready_pkt[7] = 'O';
    ready_pkt[8] = 'K';
    if (ne_usb_send_now(ready_pkt, 9) < 0) {
        free(rx_buf);
        free(bitmap);
        fill_turbo_done(pTxBuf, msg_cnt, UNKNOWN_ERROR, ne_now_ms() - t_start, 0, 0);
        return;
    }

    /* Dedicated tight USB HID receive loop (drains every 1ms HS HID report in <50us!) */
    last_rx_ms = ne_now_ms();
    while (recv_cnt < total_chunks) {
        uint8_t pkt[1024];
        ssize_t n = read(ComInstance.Cmdfd, pkt, pkt_sz);
        if (n <= 0) {
            if ((ne_now_ms() - last_rx_ms) > NE_IDLE_TIMEOUT_MS) {
                final_status = UNKNOWN_ERROR;
                goto cleanup;
            }
            usleep(30);
            continue;
        }

        last_rx_ms = ne_now_ms();

        if (pkt[0] == 'N' && pkt[1] == 'T') {
            uint16_t seq = ne_rd16(pkt + 2);
            uint16_t dlen = ne_rd16(pkt + 4);
            uint8_t pflags = pkt[6];
            uint8_t win_len = pkt[7];

            if (seq < total_chunks && dlen > 0 && dlen <= chunk_size) {
                uint32_t off = (uint32_t)seq * (uint32_t)chunk_size;
                if (off + dlen <= transfer_size) {
                    uint8_t mask = (uint8_t)(1U << (seq & 7U));
                    memcpy(rx_buf + off, pkt + 8, dlen);
                    if ((bitmap[seq >> 3] & mask) == 0) {
                        bitmap[seq >> 3] |= mask;
                        recv_cnt++;
                    }
                }
            }

            if (recv_cnt >= total_chunks) {
                /* All chunks arrived! Acknowledge completion of transfer phase */
                ne_send_window_ack(1, recv_cnt, NULL, 0, 0, pkt_sz);
                break;
            } else if (pflags & 0x02) {
                /* SYNC_ALL: report missing chunks across entire stream */
                ne_send_window_ack(0, recv_cnt, bitmap, 0, (uint16_t)(total_chunks - 1), pkt_sz);
            } else if (pflags & 0x01) {
                /* SYNC_WINDOW: report missing chunks in [winStart .. seq] */
                uint16_t wstart = (win_len > 0 && seq + 1 >= win_len)
                                      ? (uint16_t)(seq + 1 - win_len)
                                      : 0U;
                ne_send_window_ack(0, recv_cnt, bitmap, wstart, seq, pkt_sz);
            }
        } else if (pkt[0] == 'N' && pkt[1] == 'P') {
            /* Explicit status poll if host timed out waiting for window ACK */
            uint16_t wstart = ne_rd16(pkt + 2);
            uint16_t wend   = ne_rd16(pkt + 4);
            if (wend >= total_chunks) wend = (uint16_t)(total_chunks - 1);
            if (wstart > wend) wstart = 0;
            ne_send_window_ack(0, recv_cnt, bitmap, wstart, wend, pkt_sz);
        } else if (pkt[0] == 'N' && pkt[1] == 'X') {
            /* Host abort */
            final_status = UNKNOWN_ERROR;
            goto cleanup;
        }
    }

    /* Verify CRC-32 of received stream */
    if (ne_crc32(rx_buf, transfer_size) != expected_crc) {
        final_status = CORRUPT_FILE;
        goto cleanup;
    }

    /* Inflate if compressed */
    if (flags & NE_FLAG_DEFLATE) {
        size_t out_len = 0;
        raw_buf = (uint8_t *)malloc(raw_size);
        if (!raw_buf) {
            final_status = UNKNOWN_ERROR;
            goto cleanup;
        }
        if (ne_inflate_raw(rx_buf, transfer_size, raw_buf, raw_size, &out_len) < 0 ||
            out_len != raw_size) {
            final_status = CORRUPT_FILE;
            goto cleanup;
        }
        free(rx_buf);
        rx_buf = NULL;
    } else {
        raw_buf = rx_buf;
        rx_buf = NULL;
        raw_size = transfer_size;
    }

    /* Unpack bundle to ramdisk/SD */
    if (flags & NE_FLAG_BUNDLE) {
        final_status = ne_unpack_bundle(raw_buf, raw_size, &bytes_written,
                                        auto_run_path, sizeof(auto_run_path));
    } else {
        final_status = CORRUPT_FILE;
    }

    if (final_status == SUCCESS && auto_run_path[0] != '\0') {
        snprintf(g_ne_pending_run, sizeof(g_ne_pending_run), "%s", auto_run_path);
    }

cleanup:
    free(rx_buf);
    free(raw_buf);
    free(bitmap);

    fill_turbo_done(pTxBuf, msg_cnt, final_status,
                    ne_now_ms() - t_start,
                    bytes_written,
                    (final_status == SUCCESS && auto_run_path[0] != '\0') ? 1 : 0);
}

static void handle_ne_list_songs(RXBUF *pRxBuf, TXBUF *pTxBuf)
{
    const uint8_t *req = (const uint8_t *)pRxBuf->Buf;
    uint8_t *rep = (uint8_t *)pTxBuf->Buf;
    uint16_t msg_cnt = ne_rd16(req + 2);
    uint16_t cmd_sz  = ne_rd16(req);
    uint8_t src = (cmd_sz >= 5) ? req[6] : 0;
    const char *dir_path = (src == 1) ? NE_SD_SONGS_DIR : NE_SONGS_DIR;
    uint16_t max_rep = (ne_usb_pkt_size() >= 1024) ? 1000U : 60U;
    uint32_t free_kb = 0;
    uint16_t count = 0;
    size_t pos = 13;
    DIR *dp;
    struct statvfs sv;

    mkdir(NE_SONGS_DIR, 0777);
    if (statvfs((src == 1) ? "/media/card" : "/mnt/ramdisk", &sv) == 0) {
        free_kb = (uint32_t)(((uint64_t)sv.f_bavail * (uint64_t)sv.f_frsize) / 1024ULL);
    }

    memset(rep, 0, max_rep + 20);
    ne_wr16(rep + 2, msg_cnt);
    rep[4] = SYSTEM_REPLY;
    rep[5] = NE_CMD_LIST_SONGS;
    rep[6] = SUCCESS;

    dp = opendir(dir_path);
    if (dp) {
        struct dirent *de;
        while ((de = readdir(dp)) != NULL) {
            char full[256];
            struct stat st;
            size_t nlen;

            if (de->d_name[0] == '.') continue;
            nlen = strlen(de->d_name);
            if (nlen == 0 || nlen > 120) continue;
            snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
            if (stat(full, &st) < 0 || !S_ISREG(st.st_mode)) continue;

            if (pos + 5 + nlen > max_rep) break;
            rep[pos] = (uint8_t)nlen;
            ne_wr32(rep + pos + 1, (uint32_t)st.st_size);
            memcpy(rep + pos + 5, de->d_name, nlen);
            pos += 5 + nlen;
            count++;
        }
        closedir(dp);
    }

    ne_wr16(rep + 7, count);
    ne_wr32(rep + 9, free_kb);
    ne_wr16(rep, (uint16_t)(pos - 2));
    pTxBuf->BlockLen = (ULONG)pos;
}

static void handle_ne_delete_song(RXBUF *pRxBuf, TXBUF *pTxBuf)
{
    const uint8_t *req = (const uint8_t *)pRxBuf->Buf;
    uint8_t *rep = (uint8_t *)pTxBuf->Buf;
    uint16_t msg_cnt = ne_rd16(req + 2);
    uint16_t cmd_sz  = ne_rd16(req);
    char name[128];
    char full[256];
    size_t max_n;
    UBYTE status = ILLEGAL_FILENAME;

    if (cmd_sz > 4) {
        max_n = (size_t)(cmd_sz - 4);
        if (max_n >= sizeof(name)) max_n = sizeof(name) - 1;
        memcpy(name, req + 6, max_n);
        name[max_n] = '\0';

        if (name[0] != '\0' && name[0] != '.' &&
            strchr(name, '/') == NULL && strchr(name, '\\') == NULL &&
            strstr(name, "..") == NULL) {
            snprintf(full, sizeof(full), "%s/%s", NE_SONGS_DIR, name);
            if (unlink(full) == 0 || errno == ENOENT) {
                status = SUCCESS;
            } else {
                status = NO_PERMISSION;
            }
        }
    }

    memset(rep, 0, 12);
    ne_wr16(rep, 5);
    ne_wr16(rep + 2, msg_cnt);
    rep[4] = (status == SUCCESS) ? SYSTEM_REPLY : SYSTEM_REPLY_ERROR;
    rep[5] = NE_CMD_DELETE_SONG;
    rep[6] = status;
    pTxBuf->BlockLen = 7;
}

void cNeHandleSystemCommand(UBYTE SysCmd, RXBUF *pRxBuf, TXBUF *pTxBuf)
{
    switch (SysCmd) {
    case NE_CMD_HELLO:
        handle_ne_hello(pRxBuf, pTxBuf);
        break;
    case NE_CMD_TURBO_DEPLOY:
        handle_ne_turbo_deploy(pRxBuf, pTxBuf);
        break;
    case NE_CMD_LIST_SONGS:
        handle_ne_list_songs(pRxBuf, pTxBuf);
        break;
    case NE_CMD_DELETE_SONG:
        handle_ne_delete_song(pRxBuf, pTxBuf);
        break;
    default:
        break;
    }
}

/* Dispatch queued .rbf launch directly into VM direct-command slot */
void cNePollPendingRun(void)
{
    static const uint8_t hdr[13] = {
        0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x08, 0xC0, 0x08, 0x82, 0x01, 0x00, 0x84
    };
    static const uint8_t tail[8] = {
        0x00, 0x60, 0x64, 0x03, 0x01, 0x60, 0x64, 0x00
    };
    uint8_t run_cmd[320];
    uint8_t dummy_rpl[32];
    size_t flen, pkt_len;

    if (g_ne_pending_run[0] == '\0') {
        return;
    }
    if (ComInstance.ReplyStatus != 0 || !ComInstance.VmReady) {
        return;
    }

    flen = strlen(g_ne_pending_run);
    if (flen > 240) {
        g_ne_pending_run[0] = '\0';
        return;
    }

    memset(run_cmd, 0, sizeof(run_cmd));
    memcpy(run_cmd, hdr, sizeof(hdr));
    memcpy(run_cmd + sizeof(hdr), g_ne_pending_run, flen);
    memcpy(run_cmd + sizeof(hdr) + flen, tail, sizeof(tail));
    pkt_len = flen + 19;
    ne_wr16(run_cmd, (uint16_t)pkt_len);

    g_ne_pending_run[0] = '\0';

    ComInstance.ReplyStatus |= DIR_CMD_NOREPLY;
    ComInstance.CommandReady = cComDirectCommand(run_cmd, dummy_rpl);
    if (!ComInstance.CommandReady) {
        ComInstance.ReplyStatus = 0;
    }
}
