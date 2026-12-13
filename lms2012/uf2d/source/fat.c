/*
 * uf2d/source/fat.c
 *
 * Virtual FAT16 filesystem and UF2 container handler for EV3 1.10E.
 * Reconstructed from LME-EV3_Firmware_1.10E.bin (/home/root/lms2012/sys/uf2d).
 */

#include <assert.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#include "uf2d.h"

/* Cluster type flags */
#define CL_FLAG_TEXT  1U   /* Inline text stored in Cluster.data[] */
#define CL_FLAG_UF2   2U   /* Regular file exposed on-the-fly as UF2 blocks */
#define CL_FLAG_DIR   4U   /* Virtual directory cluster */
#define CL_FLAG_CONT  8U   /* Continuation of previous file in a multi-file UF2 */
#define CL_FLAG_RAW   16U  /* Raw file read directly (512 B/sector, '\n'-padded) */

#define FAT_SECTORS_PER_FAT  254U
#define FAT_ROOT_SECTORS     4U
#define FAT_FIRST_ROOT_SEC   (1U + 2U * FAT_SECTORS_PER_FAT)            /* 509 (0x1fd) */
#define FAT_FIRST_DATA_SEC   (FAT_FIRST_ROOT_SEC + FAT_ROOT_SECTORS)    /* 513 (0x201) */

#define MAX_UF2_BLOCKS       8000U

typedef struct Cluster Cluster;
typedef struct DirEntry DirEntry;

struct DirEntry {
    uint32_t  start_cluster;
    uint8_t   attrs;
    uint32_t  size;
    uint32_t  num_dents;
    time_t    ctime;
    time_t    mtime;
    DirEntry *next;
    Cluster  *cluster;
    char      short_name[12]; /* 11-char 8.3 name + NUL */
    char      long_name[];
};

struct Cluster {
    uint32_t    flags;
    uint32_t    num_clusters;
    struct stat st;
    Cluster    *dir_next;
    Cluster    *next;
    DirEntry   *dents;
    DirEntry   *entry;
    char        data[]; /* virtual path or inline text */
};

typedef struct {
    const char *vname;
    const char *rpath;
    uint32_t    flags;
} DirMapping;

/* Virtual folder <-> EV3 filesystem mappings */
static const DirMapping dir_mappings[] = {
    { "Projects",       "/mnt/ramdisk/prjs/BrkProg_SAVE", CL_FLAG_UF2 },
    { "Songs",          "/mnt/ramdisk/songs",             CL_FLAG_RAW },
    { "SD Card",        "/media/card/myapps",             CL_FLAG_UF2 },
    { "USB Stick",      "/media/usb/myapps",              CL_FLAG_UF2 },
    { "Temporary Logs", "/tmp/logs",                      CL_FLAG_RAW },
    { "Permanent Logs", "/mnt/ramdisk/logs",              CL_FLAG_RAW },
    { NULL,             NULL,                             0 }
};

/*
 * FAT16 Boot Sector header (62 bytes, copied to sector 0, followed by 0x55 0xAA at 510..511)
 */
static const uint8_t boot_sector_hdr[62] = {
    0xeb, 0x3c, 0x90,                               /* JumpInstruction */
    'U', 'F', '2', ' ', 'U', 'F', '2', ' ',         /* OEMInfo */
    0x00, 0x02,                                     /* SectorSize = 512 */
    0x01,                                           /* SectorsPerCluster = 1 */
    0x01, 0x00,                                     /* ReservedSectors = 1 */
    0x02,                                           /* FATCopies = 2 */
    0x40, 0x00,                                     /* RootDirectoryEntries = 64 */
    0xe6, 0xfd,                                     /* TotalSectors16 = 64998 */
    0xf8,                                           /* MediaDescriptor = 0xF8 */
    0xfe, 0x00,                                     /* SectorsPerFAT = 254 */
    0x01, 0x00,                                     /* SectorsPerTrack = 1 */
    0x01, 0x00,                                     /* Heads = 1 */
    0x00, 0x00, 0x00, 0x00,                         /* HiddenSectors = 0 */
    0x00, 0x00, 0x00, 0x00,                         /* TotalSectors32 = 0 */
    0x00,                                           /* DriveNumber = 0 */
    0x00,                                           /* Reserved = 0 */
    0x29,                                           /* ExtendedBootSignature = 0x29 */
    0x42, 0x00, 0x42, 0x00,                         /* VolumeSerialNumber = 0x00420042 */
    'E', 'V', '3', 0, 0, 0, 0, 0, 0, 0, 0,          /* VolumeLabel */
    'F', 'A', 'T', '1', '6', ' ', ' ', ' '          /* FilesystemIdentifier */
};

static const char info_uf2_text[] =
    "UF2 Bootloader v0.1.0 F\r\n"
    "Model: EV3 1.10NE - A new era for EV3\r\n"
    "Board-ID: LEGO-EV3-v0\r\n";

static const char index_html_text[] =
    "<!doctype html>\n"
    "<html><body><script>\n"
    "location.replace(\"https://makecode.com/lego\");\n"
    "</script></body></html>\n";

/*
 * EV3 Direct Command templates injected into /dev/lms_usbdev via Device1Ioctl:
 *   run_cmd_hdr + "<path.rbf>" + run_cmd_tail -> opFILE(LOAD_IMAGE, 1, path) + opPROGRAM_START(1, ...)
 *   stop_cmd                                  -> opPROGRAM_STOP(1)
 */
static const uint8_t run_cmd_hdr[13] = {
    0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x08, 0xc0, 0x08, 0x82, 0x01, 0x00, 0x84
};
static const uint8_t run_cmd_tail[8] = {
    0x00, 0x60, 0x64, 0x03, 0x01, 0x60, 0x64, 0x00
};
static const uint8_t stop_cmd[7] = {
    0x05, 0x00, 0x00, 0x00, 0x3f, 0x3d, 0x02
};

/* Global FAT & UF2 write state */
static uint32_t  next_cluster = 2;
static Cluster  *clusters_head = NULL;
static Cluster  *clusters_tail = NULL;
static DirEntry *root_dents = NULL;

static uint32_t  last_dir_flags = 0;
static char      path_buf[300];
static uint32_t  write_count = 0;
static uint32_t  uf2_total_blocks = 0;
static uint32_t  uf2_written_blocks = 0;
static uint8_t   uf2_written_bitmap[MAX_UF2_BLOCKS / 8];
static char      run_filename[300];
static int       cached_fd = -1;
static char      cached_path[300];
static uint32_t  cached_size = 0;

static void close_cached_fd(void)
{
    if (cached_fd >= 0) {
        close(cached_fd);
        cached_fd = -1;
        cached_path[0] = '\0';
        cached_size = 0;
    }
}

static size_t base_len(const char *s)
{
    size_t i = 0;
    while (s[i] != '\0' && s[i] != '.') {
        i++;
    }
    return i;
}

static int same_base(const char *a, const char *b)
{
    size_t i = 0;
    for (;;) {
        char ca = a[i];
        char cb = b[i];
        if ((ca == '.' || ca == '\0') && (cb == '.' || cb == '\0')) {
            return 1;
        }
        if (ca != cb) {
            return 0;
        }
        i++;
    }
}

static void read_fat_sector(uint16_t *dst, int start_idx)
{
    int idx = -start_idx;
    uint32_t cl_no = 2;
    Cluster *cl;

    if (idx >= 0) {
        *dst++ = 0xfff0;
    }
    idx++;
    if (idx > 255) {
        return;
    }

    if (idx >= 0) {
        *dst++ = 0xffff;
    }
    idx++;
    if (idx == 256) {
        return;
    }

    for (cl = clusters_head; cl != NULL; cl = cl->next) {
        uint32_t i;
        for (i = 0; i + 1 < cl->num_clusters; i++) {
            if (idx >= 0) {
                *dst++ = (uint16_t)(cl_no + 1);
            }
            idx++;
            cl_no++;
            if (idx > 255) {
                return;
            }
        }

        if (cl->next && (cl->next->flags & CL_FLAG_CONT)) {
            if (idx >= 0) {
                *dst++ = (uint16_t)(cl_no + 1);
            }
        } else {
            if (idx >= 0) {
                *dst++ = 0xffff;
            }
        }
        idx++;
        cl_no++;
        if (idx > 255) {
            return;
        }
    }
}

static const char *write_lfn_chars(const char *src, uint8_t *dst, int count)
{
    int i;
    for (i = 0; i < count; i++, dst += 2) {
        if (src == NULL) {
            dst[0] = 0xff;
            dst[1] = 0xff;
        } else {
            uint8_t ch = (uint8_t)*src++;
            dst[0] = ch;
            dst[1] = 0x00;
            if (ch == 0) {
                src = NULL;
            }
        }
    }
    return src;
}

static uint8_t lfn_checksum(const uint8_t *short_name)
{
    uint8_t sum = 0;
    int i;
    for (i = 0; i < 11; i++) {
        sum = (uint8_t)(((sum & 1U) << 7) + (sum >> 1) + short_name[i]);
    }
    return sum;
}

static void add_cluster(Cluster *cl, DirEntry *ent)
{
    next_cluster += cl->num_clusters;

    if (clusters_head == NULL) {
        clusters_head = cl;
    } else {
        clusters_tail->next = cl;
    }
    clusters_tail = cl;

    if (cl->st.st_ctime != 0) {
        if (ent->ctime == 0 || cl->st.st_ctime < ent->ctime) {
            ent->ctime = cl->st.st_ctime;
        }
    }
    if (cl->st.st_mtime > ent->mtime) {
        ent->mtime = cl->st.st_mtime;
    }

    cl->entry = ent;
    logmsg("add cluster: flags=%d size=%d numcl=%d",
           (int)cl->flags, (int)cl->st.st_size, (int)cl->num_clusters);
}

static int is_fat_char(int c)
{
    if (c == 0) {
        return 0;
    }
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
        return 1;
    }
    return strchr("_-", c) != NULL;
}

static void make_short_part(char *dst, const char *src, int len)
{
    int i;
    for (i = 0; i < len; i++) {
        unsigned char c = (unsigned char)*src;
        if (is_fat_char(c)) {
            dst[i] = (char)toupper(c);
            src++;
        } else {
            if (c == '.') {
                src = "";
            }
            dst[i] = (*src == '\0') ? ' ' : '_';
            while (*src != '\0' && !is_fat_char((unsigned char)*src)) {
                src++;
            }
        }
    }
}

static void dedup_short_names(DirEntry *list)
{
    DirEntry *e;
    for (e = list; e != NULL; e = e->next) {
        int suffix = 1;
        DirEntry *p;
restart:
        for (p = list; p != NULL && p != e; p = p->next) {
            if (strcmp(p->short_name, e->short_name) == 0) {
                char numbuf[16];
                sprintf(numbuf, "~%d", suffix++);
                size_t nlen = strlen(numbuf);
                memcpy(e->short_name + (8 - nlen), numbuf, nlen);
                goto restart;
            }
        }
        logmsg("setname: %s [%s] cl=%s @ %d sz=%d dents=%d",
               e->long_name,
               e->short_name,
               e->cluster ? e->cluster->data : "(no data)",
               (int)e->start_cluster,
               (int)e->size,
               (int)e->num_dents);
    }
}

static void run_rbf_program(void)
{
    uint8_t buf[1024];
    int fd;
    size_t flen;
    size_t pkt_len;

    memset(buf, 0, sizeof(buf));
    fd = open("/dev/lms_usbdev", O_RDWR);

    memcpy(buf, run_cmd_hdr, sizeof(run_cmd_hdr));
    strcpy((char *)buf + sizeof(run_cmd_hdr), run_filename);
    flen = strlen(run_filename);
    memcpy(buf + sizeof(run_cmd_hdr) + flen, run_cmd_tail, sizeof(run_cmd_tail));

    pkt_len = flen + 19;
    buf[0] = (uint8_t)(pkt_len & 0xff);
    buf[1] = (uint8_t)((pkt_len >> 8) & 0xff);

    if (fd >= 0) {
        ioctl(fd, EV3_USBDEV_IOCTL_INJECT, buf);
        close(fd);
    }
}

static void alarm_handler(int sig)
{
    (void)sig;
    close_cached_fd();
    if (run_filename[0] != '\0') {
        run_rbf_program();
    }
    exit(0);
}

static void stop_running_program(void)
{
    uint8_t buf[1024];
    int fd;

    memset(buf, 0, sizeof(buf));
    memcpy(buf, stop_cmd, sizeof(stop_cmd));
    fd = open("/dev/lms_usbdev", O_RDWR);
    if (fd >= 0) {
        ioctl(fd, EV3_USBDEV_IOCTL_INJECT, buf);
        close(fd);
    }
}

static Cluster *alloc_cluster(size_t extra_len)
{
    size_t sz = sizeof(Cluster) + extra_len + 1;
    Cluster *cl = (Cluster *)malloc(sz);
    memset(cl, 0, sz);
    return cl;
}

static DirEntry *alloc_dirent(const char *name)
{
    size_t nlen = strlen(name);
    size_t sz = sizeof(DirEntry) + nlen + 1;
    DirEntry *ent = (DirEntry *)malloc(sz);
    const char *dot;

    memset(ent, 0, sz);
    ent->start_cluster = next_cluster;
    ent->next = NULL;
    ent->num_dents = (uint32_t)((nlen + 13) / 13) + 1;
    strcpy(ent->long_name, name);

    make_short_part(ent->short_name, name, 8);
    dot = name;
    while (*dot != '\0' && *dot != '.') {
        dot++;
    }
    make_short_part(ent->short_name + 8, (*dot == '.') ? (dot + 1) : "", 3);
    return ent;
}

static void add_root_raw_file(const char *name, const char *real_path, int size)
{
    DirEntry *ent = alloc_dirent(name);
    Cluster *cl;

    ent->size = (uint32_t)size;
    ent->next = root_dents;
    root_dents = ent;

    cl = alloc_cluster(strlen(real_path));
    if (stat(real_path, &cl->st) < 0) {
        time_t now = time(NULL);
        cl->st.st_mtime = now;
        cl->st.st_ctime = now;
    }
    cl->flags = CL_FLAG_RAW;
    strcpy(cl->data, real_path);
    cl->num_clusters = (uint32_t)((size + 255) / 256);
    cl->st.st_size = size;
    add_cluster(cl, ent);
}

static DirEntry *addRootText(const char *name, const char *text)
{
    DirEntry *ent = alloc_dirent(name);
    int sz;

    ent->next = root_dents;
    root_dents = ent;

    sz = (int)strlen(text);
    ent->size = (uint32_t)sz;
    if (sz > 0) {
        assert(sz <= 512);
        Cluster *cl = alloc_cluster((size_t)sz);
        time_t now = time(NULL);
        cl->flags = CL_FLAG_TEXT;
        cl->st.st_mtime = now;
        cl->st.st_ctime = now;
        strcpy(cl->data, text);
        cl->st.st_size = sz;
        cl->num_clusters = 1;
        add_cluster(cl, ent);
    }
    return ent;
}

static char *map_virtual_path(const char *vpath)
{
    size_t i = 0;
    const char *rest = "";
    int idx;

    while (i < sizeof(path_buf)) {
        char c = vpath[i];
        if (c == '\0' || c == '/') {
            path_buf[i] = '\0';
            rest = vpath + i;
            break;
        }
        path_buf[i] = c;
        i++;
    }

    for (idx = 0; dir_mappings[idx].vname != NULL; idx++) {
        if (strcmp(dir_mappings[idx].vname, path_buf) == 0) {
            strcpy(path_buf, dir_mappings[idx].rpath);
            strcat(path_buf, rest);
            last_dir_flags = dir_mappings[idx].flags;
            return path_buf;
        }
    }
    return NULL;
}

void write_block(uint32_t block_no, const uint8_t *data)
{
    const UF2_Block *blk = (const UF2_Block *)data;
    const uint32_t *words = (const uint32_t *)data;
    (void)block_no;

    /* Check for disconnect notification written by d_usbdev.ko shutdown_server() */
    if (words[0] == UF2D_SHUTDOWN_MAGIC0 && words[1] == UF2D_SHUTDOWN_MAGIC1) {
        close_cached_fd();
        logmsg("restart req, #wr=%d", (int)write_count);
        if (write_count != 0) {
            exit(0);
        }
        return;
    }

    write_count++;

    /* Only handle valid UF2 blocks */
    if (blk->magicStart0 != UF2_MAGIC_START0 ||
        blk->magicStart1 != UF2_MAGIC_START1 ||
        blk->magicEnd != UF2_MAGIC_END) {
        return;
    }

    /* Extract filename embedded after payload in UF2 file container */
    char *fname = NULL;
    size_t fname_len = 0;
    uint8_t *mut = (uint8_t *)data;
    mut[507] = '\0'; /* ensure NUL termination before magicEnd */
    if (blk->payloadSize <= 466) {
        fname = (char *)(mut + 32 + blk->payloadSize);
        fname_len = strlen(fname);
    }

    if ((blk->flags & UF2_FLAG_FILE_CONTAINER) &&
        blk->fileSize <= (64U * 1024U * 1024U) &&
        blk->targetAddr < blk->fileSize &&
        fname_len > 0 && fname_len <= 150) {
        const char *first_slash = strchr(fname, '/');
        const char *last_slash = strrchr(fname, '/');
        const char *base = last_slash ? (last_slash + 1) : fname;

        size_t out_len = strlen(dir_mappings[0].rpath) + strlen(base) + 2;
        char *default_path = (char *)malloc(out_len);
        char *target_path = default_path;

        sprintf(default_path, "%s/%s", dir_mappings[0].rpath, base);

        /* If filename has exactly one '/', allow mapping to virtual folder */
        if (first_slash != NULL && base == first_slash + 1) {
            char *mapped = map_virtual_path(fname);
            if (mapped != NULL) {
                target_path = mapped;
            }
        }

        /* Fast path: reuse already-open fd for sequential blocks of the same file */
        if (cached_fd < 0 || strcmp(cached_path, target_path) != 0) {
            close_cached_fd();

            /* Ensure parent directory exists */
            char *dir_sep = strrchr(target_path, '/');
            if (dir_sep) {
                *dir_sep = '\0';
                mkdir(target_path, 0777);
                *dir_sep = '/';
            }

            cached_fd = open(target_path, O_WRONLY | O_CREAT, 0777);
            if (cached_fd < 0 && errno == ETXTBSY) {
                unlink(target_path);
                cached_fd = open(target_path, O_WRONLY | O_CREAT, 0777);
            }
            if (cached_fd >= 0) {
                snprintf(cached_path, sizeof(cached_path), "%s", target_path);
                cached_size = blk->fileSize;
                if (ftruncate(cached_fd, (off_t)blk->fileSize) < 0) {
                    /* ignored */
                }
            }
        } else if (cached_size != blk->fileSize) {
            cached_size = blk->fileSize;
            if (ftruncate(cached_fd, (off_t)blk->fileSize) < 0) {
                /* ignored */
            }
        }

        if (cached_fd >= 0) {
            lseek(cached_fd, (off_t)blk->targetAddr, SEEK_SET);
            if (write(cached_fd, blk->data, blk->payloadSize) < 0) {
                /* ignored */
            }

            size_t tlen = strlen(target_path);
            if (tlen > 4 && strcmp(target_path + tlen - 4, ".rbf") == 0) {
                strcpy(run_filename, target_path);
            }
        }

        free(default_path);
    }

    /* Track UF2 multi-block transfer completion */
    if (blk->numBlocks == 0) {
        return;
    }

    if (uf2_total_blocks != blk->numBlocks) {
        if (blk->numBlocks < MAX_UF2_BLOCKS && uf2_total_blocks == 0) {
            uf2_total_blocks = blk->numBlocks;
        } else {
            uf2_total_blocks = 0xffffffffU;
        }
    }

    if (blk->blockNo >= MAX_UF2_BLOCKS) {
        return;
    }

    uint8_t mask = (uint8_t)(1U << (blk->blockNo & 7U));
    if ((uf2_written_bitmap[blk->blockNo >> 3] & mask) == 0) {
        uf2_written_bitmap[blk->blockNo >> 3] |= mask;
        uf2_written_blocks++;
    }

    if (uf2_written_blocks >= uf2_total_blocks) {
        close_cached_fd();
        if (run_filename[0] != '\0') {
            stop_running_program();
        }
        signal(SIGALRM, alarm_handler);
        alarm(1);
    }
}

static Cluster *readDir(const char *vdir)
{
    const char *real_dir = map_virtual_path(vdir);
    DIR *dp = opendir(real_dir);
    struct dirent *de;
    Cluster *list = NULL;

    if (dp == NULL) {
        return NULL;
    }

    while ((de = readdir(dp)) != NULL) {
        size_t plen = strlen(vdir) + 1 + strlen(de->d_name);
        Cluster *cl = alloc_cluster(plen);
        int err;

        cl->flags = last_dir_flags;
        cl->dir_next = list;
        sprintf(cl->data, "%s/%s", vdir, de->d_name);

        err = stat(map_virtual_path(cl->data), &cl->st);
        assert(err >= 0);

        if (S_ISREG(cl->st.st_mode) && strlen(cl->data) <= 149) {
            if (cl->flags & CL_FLAG_RAW) {
                cl->num_clusters = (uint32_t)((cl->st.st_size + 511) / 512);
            } else {
                cl->num_clusters = (uint32_t)((cl->st.st_size + 255) / 256);
            }
            list = cl;
        } else {
            free(cl);
        }
    }

    closedir(dp);
    return list;
}

static void add_virtual_dir(const char *vdir)
{
    Cluster *list = readDir(vdir);
    Cluster *cl;
    DirEntry *dents = NULL;
    int total_dents = 0;
    time_t dir_ctime = 0;
    time_t dir_mtime = 0;

    for (cl = list; cl != NULL; cl = cl->dir_next) {
        /* Skip if already added to global cluster list as part of another UF2 group */
        if (cl->next != NULL || cl == clusters_tail) {
            continue;
        }

        const char *fname = strchr(cl->data, '/') + 1;
        size_t blen = base_len(fname);
        char *uf2_name = NULL;
        const char *entry_name = fname;

        if (cl->flags & CL_FLAG_UF2) {
            uf2_name = (char *)malloc(blen + 5);
            memcpy(uf2_name, fname, blen);
            strcpy(uf2_name + blen, ".uf2");
            entry_name = uf2_name;
        }

        DirEntry *ent = alloc_dirent(entry_name);
        if (cl->flags & CL_FLAG_UF2) {
            ent->size = cl->num_clusters * 512;
        } else {
            ent->size = (uint32_t)cl->st.st_size;
        }
        ent->next = dents;
        ent->cluster = cl;
        add_cluster(cl, ent);

        /* Group additional files sharing the same basename into one .uf2 */
        if (cl->flags & CL_FLAG_UF2) {
            Cluster *other;
            for (other = cl->dir_next; other != NULL; other = other->dir_next) {
                if (same_base(cl->data, other->data)) {
                    other->flags |= CL_FLAG_CONT;
                    ent->size += other->num_clusters * 512;
                    add_cluster(other, ent);
                }
            }
        }

        if (dir_mtime == 0) {
            dir_mtime = ent->mtime;
            dir_ctime = ent->ctime;
        } else {
            if (ent->mtime > dir_mtime) {
                dir_mtime = ent->mtime;
            }
            if (ent->ctime < dir_ctime) {
                dir_ctime = ent->ctime;
            }
        }

        total_dents += (int)ent->num_dents;
        dents = ent;

        free(uf2_name);
    }

    if (total_dents > 0) {
        dedup_short_names(dents);

        DirEntry *dir_ent = alloc_dirent(vdir);
        Cluster *dir_cl = alloc_cluster(0);

        dir_cl->num_clusters = (uint32_t)((total_dents + 16) / 16);
        dir_cl->dents = dents;
        dir_ent->cluster = dir_cl;
        add_cluster(dir_cl, dir_ent);

        dir_ent->attrs = 0x10; /* ATTR_DIRECTORY */
        dir_cl->flags = CL_FLAG_DIR;
        dir_ent->next = root_dents;
        dir_ent->mtime = dir_mtime;
        dir_ent->ctime = dir_ctime;
        root_dents = dir_ent;
    }
}

void init_fat(void)
{
    int i;
    DirEntry *vol;

    addRootText("info_uf2.txt", info_uf2_text);
    addRootText("index.html", index_html_text);
    add_root_raw_file("dmesg.txt", "/tmp/dmesg.txt", 128 * 1024);

    for (i = 0; dir_mappings[i].vname != NULL; i++) {
        add_virtual_dir(dir_mappings[i].vname);
    }

    dedup_short_names(root_dents);

    /* Volume label entry (placed at head of root directory) */
    vol = addRootText("EV3", "");
    vol->attrs = 0x28; /* ATTR_VOLUME_ID | ATTR_ARCHIVE */
    vol->num_dents = 1;
}

static void unix_to_fat_time(time_t t, uint16_t *date_out, uint16_t *time_out)
{
    struct tm tm;
    localtime_r(&t, &tm);

    if (time_out != NULL) {
        *time_out = (uint16_t)((tm.tm_hour << 11) | (tm.tm_min << 5) | (tm.tm_sec / 2));
    }
    if (date_out != NULL) {
        int year = tm.tm_year - 80;
        if (year < 0) {
            year = 0;
        }
        *date_out = (uint16_t)((year << 9) | ((tm.tm_mon + 1) << 5) | tm.tm_mday);
    }
}

static void read_dir_sector(uint8_t *dst, DirEntry *dents, int sector_idx)
{
    int slot = -16 * sector_idx;
    DirEntry *e;

    for (e = dents; e != NULL; e = e->next) {
        if (slot > 15) {
            return;
        }

        int i;
        for (i = 0; i < (int)e->num_dents; i++, slot++) {
            if (slot < 0 || slot > 15) {
                continue;
            }

            if (i == (int)e->num_dents - 1) {
                /* Standard 8.3 directory entry */
                memcpy(dst, e->short_name, 11);
                dst[11] = e->attrs;
                dst[26] = (uint8_t)(e->start_cluster & 0xff);
                dst[27] = (uint8_t)((e->start_cluster >> 8) & 0xff);
                dst[28] = (uint8_t)(e->size & 0xff);
                dst[29] = (uint8_t)((e->size >> 8) & 0xff);
                dst[30] = (uint8_t)((e->size >> 16) & 0xff);
                dst[31] = (uint8_t)((e->size >> 24) & 0xff);

                unix_to_fat_time(e->mtime, (uint16_t *)(dst + 24), (uint16_t *)(dst + 22));
                unix_to_fat_time(e->ctime, (uint16_t *)(dst + 16), (uint16_t *)(dst + 14));
            } else {
                /* VFAT Long File Name (LFN) entry */
                int lfn_idx = (int)e->num_dents - 2 - i;
                uint8_t seq = (uint8_t)(lfn_idx + 1);
                const char *name_part = e->long_name + lfn_idx * 13;

                dst[0] = (i == 0) ? (uint8_t)(seq | 0x40) : seq;
                dst[11] = 0x0f; /* ATTR_LONG_NAME */
                dst[12] = 0;
                dst[13] = lfn_checksum((const uint8_t *)e->short_name);
                dst[26] = 0;
                dst[27] = 0;

                name_part = write_lfn_chars(name_part, dst + 1, 5);
                name_part = write_lfn_chars(name_part, dst + 14, 6);
                write_lfn_chars(name_part, dst + 28, 2);
            }

            dst += 32;
        }
    }
}

static void read_data_cluster(uint8_t *dst, uint32_t cluster_idx)
{
    uint32_t orig_idx = cluster_idx;
    Cluster *cl;

    for (cl = clusters_head; cl != NULL; cl = cl->next) {
        if (cluster_idx < cl->num_clusters) {
            break;
        }
        cluster_idx -= cl->num_clusters;
    }

    if (cl == NULL) {
        return;
    }

    if (cl->dents != NULL) {
        read_dir_sector(dst, cl->dents, (int)cluster_idx);
        return;
    }

    if (cl->flags & CL_FLAG_TEXT) {
        strcpy((char *)dst, cl->data);
        return;
    }

    if (cl->flags & CL_FLAG_RAW) {
        const char *path = (cl->data[0] == '/') ? cl->data : map_virtual_path(cl->data);
        int fd;

        memset(dst, '\n', NBD_BLOCK_SIZE);
        fd = open(path, O_RDONLY);
        if (fd < 0) {
            return;
        }
        lseek(fd, (off_t)(cluster_idx * NBD_BLOCK_SIZE), SEEK_SET);
        if (read(fd, dst, NBD_BLOCK_SIZE) < 0) {
            /* ignored */
        }
        close(fd);
        return;
    }

    if (cl->flags & CL_FLAG_UF2) {
        UF2_Block *blk = (UF2_Block *)dst;
        int fd;
        ssize_t nread = -1;
        size_t flen;

        blk->magicStart0 = UF2_MAGIC_START0;
        blk->magicStart1 = UF2_MAGIC_START1;
        blk->flags = UF2_FLAG_FILE_CONTAINER;
        blk->targetAddr = cluster_idx * 256U;
        blk->payloadSize = 256U;
        blk->blockNo = (orig_idx + 2U) - cl->entry->start_cluster;
        blk->numBlocks = cl->entry->size / 512U;
        blk->fileSize = (uint32_t)cl->st.st_size;
        blk->magicEnd = UF2_MAGIC_END;

        fd = open(map_virtual_path(cl->data), O_RDONLY);
        if (fd >= 0) {
            lseek(fd, (off_t)blk->targetAddr, SEEK_SET);
            nread = read(fd, blk->data, 256);
            close(fd);
        }
        blk->payloadSize = (uint32_t)nread;

        flen = strlen(cl->data);
        if (blk->payloadSize < 475U - flen) {
            strcpy((char *)(blk->data + blk->payloadSize), cl->data);
        }
    }
}

void read_block(uint32_t block_no, uint8_t *dst)
{
    memset(dst, 0, NBD_BLOCK_SIZE);

    if (block_no == 0) {
        memcpy(dst, boot_sector_hdr, sizeof(boot_sector_hdr));
        dst[510] = 0x55;
        dst[511] = 0xaa;
        return;
    }

    if (block_no <= 2U * FAT_SECTORS_PER_FAT) {
        uint32_t fat_sec = block_no - 1U;
        if (fat_sec >= FAT_SECTORS_PER_FAT) {
            fat_sec -= FAT_SECTORS_PER_FAT;
        }
        read_fat_sector((uint16_t *)dst, (int)(fat_sec * 256U));
        return;
    }

    if (block_no < FAT_FIRST_DATA_SEC) {
        read_dir_sector(dst, root_dents, (int)(block_no - FAT_FIRST_ROOT_SEC));
        return;
    }

    read_data_cluster(dst, block_no - FAT_FIRST_DATA_SEC);
}
