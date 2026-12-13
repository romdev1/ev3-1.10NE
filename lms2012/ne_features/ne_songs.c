/*
 * ne_songs.c - LEGO EV3 1.10NE Custom Songs Player App
 * Located in the Brick Apps (Port View) tab as "Songs".
 *
 * Plays custom songs from:
 *   - /mnt/ramdisk/songs/   (Internal EV3 storage - upload via BrickCode / USB / UF2)
 *   - /media/card/songs/    (SD Card)
 *   - /media/card/          (SD Card root)
 *   - /media/usb/songs/     (USB Flash Drive)
 *   - /home/root/lms2012/sys/ne_songs_builtin/ (Built-in demo melodies)
 *
 * Supported formats (unlimited duration, pure integer ARMv5 decoding):
 *   - .wav   (8-bit PCM, 16-bit PCM, 4-bit IMA-ADPCM; mono/stereo; any sample rate)
 *   - .rsf   (LEGO EV3 RAW 0x0100 & ADPCM 0x0101; supports long files > 64KB)
 *   - .rtttl / .rmd (Monophonic ringtone/melody text files)
 */
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>

#include "ne_fb.h"

/* EV3 /dev/lms_ui button indices */
#define BTN_UP     0
#define BTN_ENTER  1
#define BTN_DOWN   2
#define BTN_RIGHT  3
#define BTN_LEFT   4
#define BTN_BACK   5
#define BTN_COUNT  6

/* EV3 LED patterns */
#define LED_GREEN       '1'
#define LED_ORANGE      '3'
#define LED_GREEN_PULSE '7'

/* EV3 /dev/lms_sound commands */
#define SND_BREAK   0
#define SND_TONE    1
#define SND_PLAY    2
#define SND_SERVICE 4
#define SND_CHUNK   250

#define MAX_SONGS   128

typedef enum {
    FMT_WAV   = 1,
    FMT_RSF   = 2,
    FMT_RTTTL = 3
} SongFmt;

typedef struct {
    char path[256];
    char name[64];
    char tag[6];   /* "INT", "SD", "USB", "DEMO" */
    SongFmt fmt;
    uint32_t size;
} SongEntry;

static NeFb g_fb;
static int g_ui_fd = -1;
static volatile uint8_t *g_btns = NULL;
static uint8_t g_prev_btns[BTN_COUNT];
static int g_snd_fd = -1;
static int g_vol = 6; /* 1..8 */

static SongEntry g_songs[MAX_SONGS];
static int g_song_count = 0;

/* IMA-ADPCM tables (shared by WAV IMA-ADPCM & LEGO RSF ADPCM) */
static const int16_t ima_step_table[89] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878,
    2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894,
    6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818,
    18500, 20350, 22385, 24623, 27086, 29794, 32767
};

static const int8_t ima_index_table[16] = {
    -1, -1, -1, -1, 2, 4, 6, 8,
    -1, -1, -1, -1, 2, 4, 6, 8
};

/* LEGO RSF ADPCM step table (from c_sound.h) */
static const int16_t lego_step_table[49] = {
    7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31,
    34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143,
    157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544,
    598, 658, 724
};

static uint32_t now_ms(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (uint32_t)((uint64_t)tv.tv_sec * 1000ULL + (uint64_t)tv.tv_usec / 1000ULL);
}

static void set_led(char pattern)
{
    if (g_ui_fd >= 0) {
        if (write(g_ui_fd, &pattern, 1) < 0) {
            /* ignore */
        }
    }
}

static void snd_break(void)
{
    uint8_t cmd = SND_BREAK;
    int fd = open("/dev/lms_sound", O_WRONLY);
    if (fd >= 0) {
        if (write(fd, &cmd, 1) < 0) {
            /* ignore */
        }
        close(fd);
    }
}

static void snd_start_pcm(void)
{
    /* Use hardware level 8 and do smooth software volume scaling around 128 */
    uint8_t cmd[2] = { SND_PLAY, 8 };
    if (g_snd_fd >= 0) {
        close(g_snd_fd);
    }
    g_snd_fd = open("/dev/lms_sound", O_WRONLY);
    if (g_snd_fd >= 0) {
        if (write(g_snd_fd, cmd, 2) < 0) {
            /* ignore */
        }
    }
}

static int snd_write_pcm(const uint8_t *samples, int count)
{
    uint8_t buf[SND_CHUNK + 1];
    int i;
    if (g_snd_fd < 0 || count <= 0) return 0;
    if (count > SND_CHUNK) count = SND_CHUNK;
    buf[0] = SND_SERVICE;
    for (i = 0; i < count; i++) {
        int s = (int)samples[i] - 128;
        s = 128 + (s * g_vol) / 8;
        if (s < 0) s = 0;
        if (s > 255) s = 255;
        buf[i + 1] = (uint8_t)s;
    }
    return (int)write(g_snd_fd, buf, (size_t)(count + 1));
}

static void snd_play_tone(uint16_t freq, uint16_t dur_ms)
{
    uint8_t cmd[6];
    int fd;
    int lvl = (g_vol * 13 + 4) / 8;
    if (lvl < 1) lvl = 1;
    if (lvl > 13) lvl = 13;
    cmd[0] = SND_TONE;
    cmd[1] = (uint8_t)lvl;
    cmd[2] = (uint8_t)(freq & 0xFF);
    cmd[3] = (uint8_t)(freq >> 8);
    cmd[4] = (uint8_t)(dur_ms & 0xFF);
    cmd[5] = (uint8_t)(dur_ms >> 8);
    fd = open("/dev/lms_sound", O_WRONLY);
    if (fd >= 0) {
        if (write(fd, cmd, 6) < 0) {
            /* ignore */
        }
        close(fd);
    }
}

/* Returns bitmask of newly-pressed buttons (edge-triggered) */
static uint8_t poll_button_edges(void)
{
    uint8_t edges = 0;
    int i;
    if (!g_btns) return 0;
    for (i = 0; i < BTN_COUNT; i++) {
        uint8_t cur = g_btns[i] ? 1 : 0;
        if (cur && !g_prev_btns[i]) {
            edges |= (uint8_t)(1U << i);
        }
        g_prev_btns[i] = cur;
    }
    return edges;
}

static void wait_buttons_released(void)
{
    int loops = 0;
    if (!g_btns) return;
    while (loops < 50) {
        int any = 0, i;
        for (i = 0; i < BTN_COUNT; i++) {
            if (g_btns[i]) any = 1;
        }
        if (!any) break;
        usleep(10000);
        loops++;
    }
    for (loops = 0; loops < BTN_COUNT; loops++) {
        g_prev_btns[loops] = g_btns[loops] ? 1 : 0;
    }
}

/* --- Song Scanning --- */

static int ends_with_ci(const char *s, const char *suf)
{
    size_t sl = strlen(s), fl = strlen(suf);
    size_t i;
    if (sl < fl) return 0;
    for (i = 0; i < fl; i++) {
        if (tolower((unsigned char)s[sl - fl + i]) != tolower((unsigned char)suf[i])) {
            return 0;
        }
    }
    return 1;
}

static void scan_dir(const char *dir_path, const char *tag)
{
    DIR *dp = opendir(dir_path);
    struct dirent *de;
    if (!dp) return;

    while ((de = readdir(dp)) != NULL && g_song_count < MAX_SONGS) {
        SongFmt fmt = 0;
        char full[256];
        struct stat st;
        size_t nlen;
        const char *dot;

        if (de->d_name[0] == '.') continue;
        if (ends_with_ci(de->d_name, ".wav")) {
            fmt = FMT_WAV;
        } else if (ends_with_ci(de->d_name, ".rsf")) {
            fmt = FMT_RSF;
        } else if (ends_with_ci(de->d_name, ".rtttl") || ends_with_ci(de->d_name, ".rmd")) {
            fmt = FMT_RTTTL;
        } else {
            continue;
        }

        snprintf(full, sizeof(full), "%s/%s", dir_path, de->d_name);
        if (stat(full, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size < 8) {
            continue;
        }

        SongEntry *e = &g_songs[g_song_count++];
        strncpy(e->path, full, sizeof(e->path) - 1);
        e->path[sizeof(e->path) - 1] = '\0';

        dot = strrchr(de->d_name, '.');
        nlen = dot ? (size_t)(dot - de->d_name) : strlen(de->d_name);
        if (nlen >= sizeof(e->name)) nlen = sizeof(e->name) - 1;
        memcpy(e->name, de->d_name, nlen);
        e->name[nlen] = '\0';

        strncpy(e->tag, tag, sizeof(e->tag) - 1);
        e->tag[sizeof(e->tag) - 1] = '\0';
        e->fmt = fmt;
        e->size = (uint32_t)st.st_size;
    }
    closedir(dp);
}

static int cmp_song(const void *a, const void *b)
{
    const SongEntry *sa = (const SongEntry *)a;
    const SongEntry *sb = (const SongEntry *)b;
    /* Show user songs (INT/SD/USB) before DEMO */
    int da = (strcmp(sa->tag, "DEMO") == 0) ? 1 : 0;
    int db = (strcmp(sb->tag, "DEMO") == 0) ? 1 : 0;
    if (da != db) return da - db;
    return strcasecmp(sa->name, sb->name);
}

static void scan_all_songs(void)
{
    g_song_count = 0;
    mkdir("/mnt/ramdisk/songs", 0777);
    scan_dir("/mnt/ramdisk/songs", "INT");
    scan_dir("/media/card/songs", "SD");
    scan_dir("/media/card", "SD");
    scan_dir("/media/usb/songs", "USB");
    scan_dir("/media/usb", "USB");
    scan_dir("/home/root/lms2012/sys/ne_songs_builtin", "DEMO");
    if (g_song_count > 1) {
        qsort(g_songs, (size_t)g_song_count, sizeof(SongEntry), cmp_song);
    }
}

/* --- UI Rendering --- */

static void draw_list_screen(int sel, int scroll)
{
    char hdr[36];
    int i, visible = 7;

    ne_fb_clear(&g_fb);

    /* Top bar */
    ne_fb_fill_rect(&g_fb, 0, 0, NE_LCD_W, 14, 1);
    snprintf(hdr, sizeof(hdr), "SONGS (%d)  VOL:%d%%", g_song_count, (g_vol * 100) / 8);
    ne_fb_text(&g_fb, 4, 3, hdr, 0, 1);

    if (g_song_count == 0) {
        ne_fb_text_centered(&g_fb, 42, "No songs found!", 1, 1);
        ne_fb_text_centered(&g_fb, 58, "Upload .mp3/.wav/.rsf", 1, 1);
        ne_fb_text_centered(&g_fb, 70, "via BrickCode or SD", 1, 1);
        ne_fb_text_centered(&g_fb, 86, "Folder: /songs", 1, 1);
    } else {
        for (i = 0; i < visible; i++) {
            int idx = scroll + i;
            int y = 18 + i * 14;
            int is_sel = (idx == sel);
            char line[32];
            char short_name[21];

            if (idx >= g_song_count) break;
            if (is_sel) {
                ne_fb_fill_rect(&g_fb, 2, y - 2, NE_LCD_W - 8, 12, 1);
            }

            strncpy(short_name, g_songs[idx].name, 19);
            short_name[19] = '\0';
            snprintf(line, sizeof(line), "%s", short_name);
            ne_fb_text(&g_fb, 6, y, line, is_sel ? 0 : 1, 1);

            /* Right-aligned source tag */
            snprintf(line, sizeof(line), "[%s]", g_songs[idx].tag);
            ne_fb_text(&g_fb, NE_LCD_W - 8 - (int)strlen(line) * 6, y, line, is_sel ? 0 : 1, 1);
        }

        /* Scrollbar */
        if (g_song_count > visible) {
            int bar_h = (96 * visible) / g_song_count;
            int bar_y;
            if (bar_h < 10) bar_h = 10;
            bar_y = 16 + ((96 - bar_h) * scroll) / (g_song_count - visible);
            ne_fb_rect(&g_fb, NE_LCD_W - 5, 16, 4, 96, 1);
            ne_fb_fill_rect(&g_fb, NE_LCD_W - 4, bar_y, 2, bar_h, 1);
        }
    }

    /* Bottom controls bar */
    ne_fb_fill_rect(&g_fb, 0, 116, NE_LCD_W, 1, 1);
    ne_fb_text(&g_fb, 3, 119, "OK:Play </>:Vol BK:Exit", 1, 1);

    ne_fb_flush(&g_fb);
}

static void draw_player_screen(const SongEntry *s, const char *fmt_info,
                               uint32_t cur_sec, uint32_t tot_sec,
                               int paused, int level_bar)
{
    char buf[40];
    char title[28];
    int pct = 0;

    ne_fb_clear(&g_fb);

    /* Header */
    ne_fb_fill_rect(&g_fb, 0, 0, NE_LCD_W, 14, 1);
    snprintf(buf, sizeof(buf), "%s  VOL:%d%%", paused ? "PAUSED" : "NOW PLAYING", (g_vol * 100) / 8);
    ne_fb_text(&g_fb, 4, 3, buf, 0, 1);

    /* Song title */
    strncpy(title, s->name, 26);
    title[26] = '\0';
    ne_fb_text_centered(&g_fb, 26, title, 1, 1);

    /* Format & source info */
    snprintf(buf, sizeof(buf), "[%s] %s", s->tag, fmt_info);
    ne_fb_text_centered(&g_fb, 40, buf, 1, 1);

    /* Animated simple visualizer bars */
    {
        int b;
        int bx = 34;
        for (b = 0; b < 11; b++) {
            int bh = paused ? 2 : (2 + ((level_bar * ((b * 7 + 3) % 5 + 1)) / 5));
            if (bh > 18) bh = 18;
            ne_fb_fill_rect(&g_fb, bx + b * 10, 72 - bh, 7, bh, 1);
        }
    }

    /* Progress bar */
    if (tot_sec > 0) {
        pct = (int)((cur_sec * 100U) / tot_sec);
        if (pct > 100) pct = 100;
    }
    ne_fb_rect(&g_fb, 10, 80, NE_LCD_W - 20, 10, 1);
    if (pct > 0) {
        int fw = ((NE_LCD_W - 24) * pct) / 100;
        ne_fb_fill_rect(&g_fb, 12, 82, fw, 6, 1);
    }

    /* Time mm:ss / mm:ss */
    snprintf(buf, sizeof(buf), "%02u:%02u / %02u:%02u",
             (unsigned)(cur_sec / 60), (unsigned)(cur_sec % 60),
             (unsigned)(tot_sec / 60), (unsigned)(tot_sec % 60));
    ne_fb_text_centered(&g_fb, 95, buf, 1, 1);

    /* Bottom controls */
    ne_fb_fill_rect(&g_fb, 0, 114, NE_LCD_W, 1, 1);
    ne_fb_text(&g_fb, 2, 118, "OK:Pause ^v:Vol </>:Trk", 1, 1);

    ne_fb_flush(&g_fb);
}

/* Playback control return codes: 0=finished, 1=back(stop), 2=prev, 3=next */
static int check_player_controls(int *paused)
{
    uint8_t e = poll_button_edges();
    if (e & (1U << BTN_BACK)) return 1;
    if (e & (1U << BTN_LEFT)) return 2;
    if (e & (1U << BTN_RIGHT)) return 3;
    if (e & (1U << BTN_ENTER)) {
        *paused = !(*paused);
        set_led(*paused ? LED_ORANGE : LED_GREEN_PULSE);
        if (*paused) {
            snd_break();
        }
    }
    if (e & (1U << BTN_UP)) {
        if (g_vol < 8) g_vol++;
    }
    if (e & (1U << BTN_DOWN)) {
        if (g_vol > 1) g_vol--;
    }
    return 0;
}

/* Helper to push a 250-sample 8kHz block while handling pause/controls/UI */
static int push_pcm_block(const SongEntry *s, const char *fmt_info,
                          const uint8_t *block, int count,
                          uint32_t *samples_played, uint32_t total_samples,
                          int *paused, uint32_t *last_ui_ms)
{
    int level = 0;
    int i;
    for (i = 0; i < count; i++) {
        int d = (int)block[i] - 128;
        if (d < 0) d = -d;
        if (d > level) level = d;
    }
    level = (level * 18) / 128;

    for (;;) {
        int ctrl = check_player_controls(paused);
        if (ctrl != 0) return ctrl;

        uint32_t t = now_ms();
        if (t - *last_ui_ms >= 150) {
            *last_ui_ms = t;
            draw_player_screen(s, fmt_info,
                               *samples_played / 8000U,
                               total_samples / 8000U,
                               *paused, level);
        }

        if (*paused) {
            usleep(15000);
            continue;
        }

        if (g_snd_fd < 0) {
            snd_start_pcm();
        }

        int wr = snd_write_pcm(block, count);
        if (wr > 0) {
            *samples_played += (uint32_t)count;
            return 0;
        }
        usleep(8000);
    }
}

/* --- WAV Playback (PCM 8/16-bit & Microsoft 4-bit IMA-ADPCM, any sample rate) --- */

static uint16_t rd16(const uint8_t *p)
{
    return (uint16_t)(p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int16_t ima_decode_nibble(uint8_t nibble, int *pred, int *idx)
{
    int step = ima_step_table[*idx];
    int diff = step >> 3;
    if (nibble & 1) diff += step >> 2;
    if (nibble & 2) diff += step >> 1;
    if (nibble & 4) diff += step;
    if (nibble & 8) *pred -= diff;
    else *pred += diff;
    if (*pred > 32767) *pred = 32767;
    if (*pred < -32768) *pred = -32768;
    *idx += ima_index_table[nibble & 0x0F];
    if (*idx < 0) *idx = 0;
    if (*idx > 88) *idx = 88;
    return (int16_t)*pred;
}

static int play_wav(const SongEntry *s)
{
    FILE *fp = fopen(s->path, "rb");
    uint8_t hdr[12];
    uint16_t audio_fmt = 0, channels = 0, block_align = 0, bits = 0;
    uint32_t sample_rate = 8000, data_size = 0;
    long data_offset = -1;
    char fmt_info[32];
    int paused = 0;
    uint32_t last_ui = 0;
    uint32_t samples_out = 0;
    uint32_t total_out_samples = 0;
    uint8_t out_blk[SND_CHUNK];
    int out_pos = 0;
    int ret = 0;

    if (!fp) return 0;
    if (fread(hdr, 1, 12, fp) != 12 ||
        memcmp(hdr, "RIFF", 4) != 0 || memcmp(hdr + 8, "WAVE", 4) != 0) {
        fclose(fp);
        return 0;
    }

    /* Walk RIFF chunks */
    for (;;) {
        uint8_t ch[8];
        uint32_t csz;
        if (fread(ch, 1, 8, fp) != 8) break;
        csz = rd32(ch + 4);
        if (memcmp(ch, "fmt ", 4) == 0 && csz >= 16) {
            uint8_t fbuf[32];
            size_t to_rd = csz < sizeof(fbuf) ? csz : sizeof(fbuf);
            if (fread(fbuf, 1, to_rd, fp) != to_rd) break;
            audio_fmt   = rd16(fbuf + 0);
            channels    = rd16(fbuf + 2);
            sample_rate = rd32(fbuf + 4);
            block_align = rd16(fbuf + 12);
            bits        = rd16(fbuf + 14);
            if (csz > to_rd) fseek(fp, (long)(csz - to_rd), SEEK_CUR);
        } else if (memcmp(ch, "data", 4) == 0) {
            data_offset = ftell(fp);
            data_size = csz;
            break;
        } else {
            fseek(fp, (long)(csz + (csz & 1U)), SEEK_CUR);
        }
    }

    if (data_offset < 0 || sample_rate == 0 || channels == 0 || channels > 2) {
        fclose(fp);
        return 0;
    }
    if (!((audio_fmt == 1 && (bits == 8 || bits == 16)) ||
          (audio_fmt == 0x0011 && bits == 4 && block_align >= 4 * channels))) {
        fclose(fp);
        return 0;
    }

    snprintf(fmt_info, sizeof(fmt_info), "WAV %s %uHz",
             audio_fmt == 0x0011 ? "ADPCM" : "PCM", (unsigned)sample_rate);

    /* Estimate total 8kHz output samples */
    if (audio_fmt == 1) {
        uint32_t bytes_per_frame = (uint32_t)channels * (bits / 8U);
        uint32_t in_frames = bytes_per_frame ? (data_size / bytes_per_frame) : 0;
        total_out_samples = (uint32_t)(((uint64_t)in_frames * 8000ULL) / sample_rate);
    } else {
        uint32_t samples_per_blk = 1 + ((block_align - 4U * channels) * 2U) / channels;
        uint32_t blocks = block_align ? (data_size / block_align) : 0;
        uint32_t in_frames = blocks * samples_per_blk;
        total_out_samples = (uint32_t)(((uint64_t)in_frames * 8000ULL) / sample_rate);
    }

    fseek(fp, data_offset, SEEK_SET);
    set_led(LED_GREEN_PULSE);
    snd_start_pcm();
    draw_player_screen(s, fmt_info, 0, total_out_samples / 8000U, 0, 0);
    last_ui = now_ms();

    /* Fixed-point 16.16 resampler to 8000 Hz */
    uint32_t step = (uint32_t)(((uint64_t)sample_rate << 16) / 8000ULL);
    uint32_t phase = 0;

    if (audio_fmt == 1) {
        /* PCM 8-bit or 16-bit */
        uint8_t rbuf[4096];
        uint32_t rem = data_size;
        uint32_t bpf = (uint32_t)channels * (bits / 8U);
        uint32_t chunk_bytes = (sizeof(rbuf) / bpf) * bpf;
        int16_t prev_s = 0;
        int first_sample = 1;

        while (rem > 0) {
            size_t want = rem < chunk_bytes ? rem : chunk_bytes;
            size_t got = fread(rbuf, 1, want, fp);
            uint32_t frames = (uint32_t)(got / bpf);
            uint32_t fi;
            if (frames == 0) break;
            rem -= (uint32_t)got;

            for (fi = 0; fi < frames; fi++) {
                int32_t s16 = 0;
                const uint8_t *p = rbuf + fi * bpf;
                if (bits == 8) {
                    int32_t v0 = ((int32_t)p[0] - 128) << 8;
                    if (channels == 2) {
                        int32_t v1 = ((int32_t)p[1] - 128) << 8;
                        s16 = (v0 + v1) >> 1;
                    } else {
                        s16 = v0;
                    }
                } else {
                    int32_t v0 = (int16_t)rd16(p);
                    if (channels == 2) {
                        int32_t v1 = (int16_t)rd16(p + 2);
                        s16 = (v0 + v1) >> 1;
                    } else {
                        s16 = v0;
                    }
                }

                if (first_sample) {
                    prev_s = (int16_t)s16;
                    first_sample = 0;
                }

                while (phase < 65536U) {
                    int32_t interp = prev_s + (((s16 - prev_s) * (int32_t)phase) >> 16);
                    int u8 = (interp >> 8) + 128;
                    if (u8 < 0) u8 = 0;
                    if (u8 > 255) u8 = 255;
                    out_blk[out_pos++] = (uint8_t)u8;
                    phase += step;

                    if (out_pos >= SND_CHUNK) {
                        ret = push_pcm_block(s, fmt_info, out_blk, out_pos,
                                             &samples_out, total_out_samples,
                                             &paused, &last_ui);
                        out_pos = 0;
                        if (ret != 0) goto wav_done;
                    }
                }
                phase -= 65536U;
                prev_s = (int16_t)s16;
            }
        }
    } else {
        /* Microsoft 4-bit IMA-ADPCM (format 0x0011) */
        uint8_t *blk_buf = (uint8_t *)malloc(block_align);
        uint32_t rem = data_size;
        int16_t prev_s = 0;
        int first_sample = 1;

        if (blk_buf) {
            while (rem >= block_align) {
                if (fread(blk_buf, 1, block_align, fp) != block_align) break;
                rem -= block_align;

                int pred[2] = {0, 0}, idx[2] = {0, 0};
                int ch;
                for (ch = 0; ch < channels; ch++) {
                    pred[ch] = (int16_t)rd16(blk_buf + ch * 4);
                    idx[ch] = blk_buf[ch * 4 + 2];
                    if (idx[ch] < 0) idx[ch] = 0;
                    if (idx[ch] > 88) idx[ch] = 88;
                }

                /* Emit first sample from block header */
                {
                    int32_t s16 = (channels == 2) ? ((pred[0] + pred[1]) >> 1) : pred[0];
                    if (first_sample) {
                        prev_s = (int16_t)s16;
                        first_sample = 0;
                    }
                    while (phase < 65536U) {
                        int32_t interp = prev_s + (((s16 - prev_s) * (int32_t)phase) >> 16);
                        int u8 = (interp >> 8) + 128;
                        if (u8 < 0) u8 = 0;
                        if (u8 > 255) u8 = 255;
                        out_blk[out_pos++] = (uint8_t)u8;
                        phase += step;
                        if (out_pos >= SND_CHUNK) {
                            ret = push_pcm_block(s, fmt_info, out_blk, out_pos,
                                                 &samples_out, total_out_samples,
                                                 &paused, &last_ui);
                            out_pos = 0;
                            if (ret != 0) { free(blk_buf); goto wav_done; }
                        }
                    }
                    phase -= 65536U;
                    prev_s = (int16_t)s16;
                }

                /* Decode remaining 4-byte-per-channel interleaved chunks */
                uint32_t pos = 4U * channels;
                while (pos + 4U * channels <= block_align) {
                    int16_t ch_s[2][8];
                    int k;
                    for (ch = 0; ch < channels; ch++) {
                        for (k = 0; k < 4; k++) {
                            uint8_t b = blk_buf[pos + k];
                            ch_s[ch][k * 2 + 0] = ima_decode_nibble(b & 0x0F, &pred[ch], &idx[ch]);
                            ch_s[ch][k * 2 + 1] = ima_decode_nibble((b >> 4) & 0x0F, &pred[ch], &idx[ch]);
                        }
                        pos += 4;
                    }
                    for (k = 0; k < 8; k++) {
                        int32_t s16 = (channels == 2) ? ((ch_s[0][k] + ch_s[1][k]) >> 1) : ch_s[0][k];
                        while (phase < 65536U) {
                            int32_t interp = prev_s + (((s16 - prev_s) * (int32_t)phase) >> 16);
                            int u8 = (interp >> 8) + 128;
                            if (u8 < 0) u8 = 0;
                            if (u8 > 255) u8 = 255;
                            out_blk[out_pos++] = (uint8_t)u8;
                            phase += step;
                            if (out_pos >= SND_CHUNK) {
                                ret = push_pcm_block(s, fmt_info, out_blk, out_pos,
                                                     &samples_out, total_out_samples,
                                                     &paused, &last_ui);
                                out_pos = 0;
                                if (ret != 0) { free(blk_buf); goto wav_done; }
                            }
                        }
                        phase -= 65536U;
                        prev_s = (int16_t)s16;
                    }
                }
            }
            free(blk_buf);
        }
    }

    if (out_pos > 0) {
        ret = push_pcm_block(s, fmt_info, out_blk, out_pos,
                             &samples_out, total_out_samples,
                             &paused, &last_ui);
    }
    if (ret == 0) {
        /* Let the last 90ms ring buffer drain */
        usleep(100000);
    }

wav_done:
    snd_break();
    if (g_snd_fd >= 0) { close(g_snd_fd); g_snd_fd = -1; }
    fclose(fp);
    return ret;
}

/* --- RSF Playback (LEGO EV3 RAW 0x0100 & ADPCM 0x0101, unlimited length) --- */

static uint8_t lego_adpcm_step(uint8_t delta, int *valprev, int *index)
{
    int step = lego_step_table[*index];
    int vpdiff = step >> 3;
    int sign = delta & 8;
    delta &= 7;
    if (delta & 4) vpdiff += step;
    if (delta & 2) vpdiff += step >> 1;
    if (delta & 1) vpdiff += step >> 2;
    if (sign) *valprev -= vpdiff;
    else *valprev += vpdiff;
    if (*valprev > 255) *valprev = 255;
    if (*valprev < 0) *valprev = 0;
    *index += ima_index_table[delta | sign];
    if (*index < 0) *index = 0;
    if (*index > 48) *index = 48;
    return (uint8_t)(*valprev);
}

static int play_rsf(const SongEntry *s)
{
    FILE *fp = fopen(s->path, "rb");
    uint8_t hdr[8];
    uint16_t fmt, hdr_len;
    uint32_t data_len, total_samples;
    uint32_t samples_out = 0;
    int paused = 0;
    uint32_t last_ui = 0;
    int ret = 0;
    const char *fmt_info;

    if (!fp) return 0;
    if (fread(hdr, 1, 8, fp) != 8) {
        fclose(fp);
        return 0;
    }
    fmt = (uint16_t)(((uint16_t)hdr[0] << 8) | hdr[1]);
    hdr_len = (uint16_t)(((uint16_t)hdr[2] << 8) | hdr[3]);
    /* Support extended long RSF beyond 65535 bytes */
    data_len = (s->size > 8 && (s->size - 8 > hdr_len || hdr_len == 0xFFFF))
                   ? (s->size - 8)
                   : (uint32_t)hdr_len;

    if (fmt != 0x0100 && fmt != 0x0101) {
        fclose(fp);
        return 0;
    }
    fmt_info = (fmt == 0x0101) ? "RSF ADPCM 8kHz" : "RSF RAW 8kHz";
    total_samples = (fmt == 0x0101) ? (data_len * 2U) : data_len;

    set_led(LED_GREEN_PULSE);
    snd_start_pcm();
    draw_player_screen(s, fmt_info, 0, total_samples / 8000U, 0, 0);
    last_ui = now_ms();

    int valprev = 0x7F, index = 20;
    uint32_t rem = data_len;
    while (rem > 0) {
        uint8_t out_blk[SND_CHUNK];
        int out_n = 0;
        if (fmt == 0x0101) {
            uint8_t in_buf[125];
            size_t want = rem < sizeof(in_buf) ? rem : sizeof(in_buf);
            size_t got = fread(in_buf, 1, want, fp);
            size_t i;
            if (got == 0) break;
            rem -= (uint32_t)got;
            for (i = 0; i < got; i++) {
                out_blk[out_n++] = lego_adpcm_step((in_buf[i] >> 4) & 0x0F, &valprev, &index);
                out_blk[out_n++] = lego_adpcm_step(in_buf[i] & 0x0F, &valprev, &index);
            }
        } else {
            size_t want = rem < SND_CHUNK ? rem : SND_CHUNK;
            size_t got = fread(out_blk, 1, want, fp);
            if (got == 0) break;
            rem -= (uint32_t)got;
            out_n = (int)got;
        }
        ret = push_pcm_block(s, fmt_info, out_blk, out_n,
                             &samples_out, total_samples,
                             &paused, &last_ui);
        if (ret != 0) break;
    }

    if (ret == 0) usleep(100000);
    snd_break();
    if (g_snd_fd >= 0) { close(g_snd_fd); g_snd_fd = -1; }
    fclose(fp);
    return ret;
}

/* --- RTTTL Melody Playback --- */

typedef struct {
    uint16_t freq;   /* 0 = rest */
    uint16_t dur_ms;
} MelodyNote;

/* Frequencies for octave 4 (C4..B4) */
static const uint16_t note_freq_o4[12] = {
    262, 277, 294, 311, 330, 349, 370, 392, 415, 440, 466, 494
};

static int parse_rtttl(const char *path, MelodyNote *notes, int max_notes, uint32_t *tot_ms_out)
{
    FILE *fp = fopen(path, "r");
    char buf[8192];
    size_t n;
    const char *p, *colon1, *colon2;
    int def_dur = 4, def_oct = 6, bpm = 63;
    int count = 0;
    uint32_t tot_ms = 0;

    if (!fp) return 0;
    n = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[n] = '\0';

    colon1 = strchr(buf, ':');
    if (!colon1) return 0;
    colon2 = strchr(colon1 + 1, ':');
    if (!colon2) return 0;

    /* Parse defaults section: d=...,o=...,b=... */
    p = colon1 + 1;
    while (p < colon2) {
        while (p < colon2 && (*p == ' ' || *p == ',' || *p == '\t')) p++;
        if (p + 2 < colon2 && p[1] == '=') {
            char key = (char)tolower((unsigned char)p[0]);
            int val = atoi(p + 2);
            if (key == 'd' && val > 0) def_dur = val;
            else if (key == 'o' && val >= 4 && val <= 7) def_oct = val;
            else if (key == 'b' && val > 0) bpm = val;
        }
        while (p < colon2 && *p != ',') p++;
    }

    /* Parse notes */
    p = colon2 + 1;
    uint32_t whole_ms = (uint32_t)((60000U * 4U) / (uint32_t)bpm);
    while (*p && count < max_notes) {
        int dur = 0, oct = def_oct, dotted = 0, semi = -1;
        uint32_t ms;

        while (*p && (*p == ' ' || *p == ',' || *p == '\r' || *p == '\n' || *p == '\t')) p++;
        if (!*p) break;

        while (isdigit((unsigned char)*p)) {
            dur = dur * 10 + (*p - '0');
            p++;
        }
        if (dur == 0) dur = def_dur;

        switch (tolower((unsigned char)*p)) {
        case 'c': semi = 0; break;
        case 'd': semi = 2; break;
        case 'e': semi = 4; break;
        case 'f': semi = 5; break;
        case 'g': semi = 7; break;
        case 'a': semi = 9; break;
        case 'b': case 'h': semi = 11; break;
        case 'p': semi = -2; break;
        default: p++; continue;
        }
        p++;
        if (*p == '#') {
            if (semi >= 0 && semi < 11) semi++;
            p++;
        }
        if (*p == '.') {
            dotted = 1;
            p++;
        }
        if (isdigit((unsigned char)*p)) {
            oct = *p - '0';
            p++;
        }
        if (*p == '.') {
            dotted = 1;
            p++;
        }

        ms = whole_ms / (uint32_t)dur;
        if (dotted) ms += ms / 2U;
        if (ms < 20) ms = 20;

        uint16_t freq = 0;
        if (semi >= 0) {
            uint32_t f = note_freq_o4[semi];
            if (oct > 4) f <<= (oct - 4);
            else if (oct < 4) f >>= (4 - oct);
            if (f < 250) f = 250;
            if (f > 8000) f = 8000;
            freq = (uint16_t)f;
        }
        notes[count].freq = freq;
        notes[count].dur_ms = (uint16_t)ms;
        tot_ms += ms;
        count++;

        while (*p && *p != ',' && *p != '\r' && *p != '\n') p++;
    }

    *tot_ms_out = tot_ms;
    return count;
}

static int play_rtttl(const SongEntry *s)
{
    static MelodyNote notes[1024];
    uint32_t tot_ms = 0, elapsed_ms = 0;
    int n = parse_rtttl(s->path, notes, 1024, &tot_ms);
    int i, paused = 0, ret = 0;
    uint32_t last_ui = 0;

    if (n <= 0) return 0;
    set_led(LED_GREEN_PULSE);
    draw_player_screen(s, "RTTTL Melody", 0, tot_ms / 1000U, 0, 8);
    last_ui = now_ms();

    for (i = 0; i < n; i++) {
        uint32_t note_ms = notes[i].dur_ms;
        uint32_t play_ms = (note_ms > 30) ? (note_ms - 20) : note_ms;
        uint32_t waited = 0;

        while (paused) {
            ret = check_player_controls(&paused);
            if (ret != 0) goto rtttl_done;
            uint32_t t = now_ms();
            if (t - last_ui >= 150) {
                last_ui = t;
                draw_player_screen(s, "RTTTL Melody", elapsed_ms / 1000U, tot_ms / 1000U, 1, 0);
            }
            usleep(15000);
        }

        if (notes[i].freq > 0) {
            snd_play_tone(notes[i].freq, (uint16_t)play_ms);
        }

        while (waited < note_ms) {
            ret = check_player_controls(&paused);
            if (ret != 0) goto rtttl_done;
            if (paused) {
                snd_break();
                break;
            }
            uint32_t t = now_ms();
            if (t - last_ui >= 120) {
                last_ui = t;
                int bar = notes[i].freq ? (4 + ((notes[i].freq - 250) % 14)) : 1;
                draw_player_screen(s, "RTTTL Melody",
                                   (elapsed_ms + waited) / 1000U,
                                   tot_ms / 1000U, 0, bar);
            }
            usleep(10000);
            waited += 10;
        }
        elapsed_ms += note_ms;
    }

rtttl_done:
    snd_break();
    return ret;
}

static int play_song(const SongEntry *s)
{
    switch (s->fmt) {
    case FMT_WAV:   return play_wav(s);
    case FMT_RSF:   return play_rsf(s);
    case FMT_RTTTL: return play_rtttl(s);
    default:        return 0;
    }
}

int main(void)
{
    int sel = 0, scroll = 0;
    const int visible = 7;

    if (ne_fb_open(&g_fb, 0) < 0) {
        return 1;
    }

    g_ui_fd = open("/dev/lms_ui", O_RDWR | O_SYNC);
    if (g_ui_fd >= 0) {
        void *m = mmap(NULL, BTN_COUNT, PROT_READ | PROT_WRITE, MAP_SHARED, g_ui_fd, 0);
        if (m != MAP_FAILED) {
            g_btns = (volatile uint8_t *)m;
        }
    }

    set_led(LED_GREEN);
    wait_buttons_released();
    scan_all_songs();
    draw_list_screen(sel, scroll);

    for (;;) {
        uint8_t e = poll_button_edges();

        if (e & (1U << BTN_BACK)) {
            break;
        }
        if (g_song_count > 0) {
            if (e & (1U << BTN_UP)) {
                sel = (sel > 0) ? (sel - 1) : (g_song_count - 1);
                if (sel < scroll) scroll = sel;
                if (sel >= scroll + visible) scroll = sel - visible + 1;
                draw_list_screen(sel, scroll);
            } else if (e & (1U << BTN_DOWN)) {
                sel = (sel + 1 < g_song_count) ? (sel + 1) : 0;
                if (sel < scroll) scroll = sel;
                if (sel >= scroll + visible) scroll = sel - visible + 1;
                draw_list_screen(sel, scroll);
            } else if (e & (1U << BTN_LEFT)) {
                if (g_vol > 1) g_vol--;
                draw_list_screen(sel, scroll);
            } else if (e & (1U << BTN_RIGHT)) {
                if (g_vol < 8) g_vol++;
                draw_list_screen(sel, scroll);
            } else if (e & (1U << BTN_ENTER)) {
                wait_buttons_released();
                for (;;) {
                    int r = play_song(&g_songs[sel]);
                    if (r == 1) {
                        /* BACK pressed: return to song list */
                        break;
                    } else if (r == 2) {
                        /* LEFT: previous song */
                        sel = (sel > 0) ? (sel - 1) : (g_song_count - 1);
                    } else if (r == 3 || r == 0) {
                        /* RIGHT or finished: next song (stop after last if auto-advanced? cycle cleanly) */
                        if (r == 0 && sel + 1 >= g_song_count) {
                            break;
                        }
                        sel = (sel + 1 < g_song_count) ? (sel + 1) : 0;
                    }
                    if (sel < scroll) scroll = sel;
                    if (sel >= scroll + visible) scroll = sel - visible + 1;
                    wait_buttons_released();
                }
                set_led(LED_GREEN);
                wait_buttons_released();
                draw_list_screen(sel, scroll);
            }
        }
        usleep(15000);
    }

    snd_break();
    set_led(LED_GREEN);
    if (g_btns) {
        munmap((void *)g_btns, BTN_COUNT);
    }
    if (g_ui_fd >= 0) {
        close(g_ui_fd);
    }
    ne_fb_close(&g_fb);
    return 0;
}
