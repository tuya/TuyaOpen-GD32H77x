/* FatFS drive 0 is the existing SD card backend. */
#include "ff.h"
#include "tkl_fs_internal.h"

static FATFS volume;
typedef struct {
    DIR dir;
    FILINFO info;
} sd_dir_t;

static int sd_mount(void)
{
    if (f_mount(&volume, "", 1) == FR_OK) return 0;
    (void)f_mount(NULL, "", 0);
    return -1;
}

static int sd_unmount(void) { return f_mount(NULL, "", 0); }

static int sd_stat(const char *path, fs_stat_t *out)
{
    FILINFO info;
    FRESULT rc = f_stat(path, &info);
    if (rc != FR_OK) return rc == FR_NO_FILE || rc == FR_NO_PATH ? 1 : -1;
    *out = (fs_stat_t){.directory = (info.fattrib & AM_DIR) != 0,
                       .readonly = (info.fattrib & AM_RDO) != 0, .size = info.fsize};
    return 0;
}

static int sd_mkdir(const char *p) { return f_mkdir(p); }
static int sd_remove(const char *p) { return f_unlink(p); }
static int sd_rename(const char *a, const char *b) { return f_rename(a, b); }
static int sd_opendir(void *d, const char *p) { return f_opendir(&((sd_dir_t *)d)->dir, p); }
static int sd_closedir(void *d) { return f_closedir(&((sd_dir_t *)d)->dir); }

static int sd_readdir(void *d, fs_entry_t *entry)
{
    sd_dir_t *ctx = d;
    if (f_readdir(&ctx->dir, &ctx->info) != FR_OK) return -1;
    if (!ctx->info.fname[0]) return 1;
    entry->name = ctx->info.fname;
    entry->directory = (ctx->info.fattrib & AM_DIR) != 0;
    return 0;
}

static int sd_open(void *f, const char *path, char mode, bool update)
{
    BYTE flags = update ? FA_READ | FA_WRITE : (mode == 'r' ? FA_READ : FA_WRITE);
    if (mode == 'w') flags |= FA_CREATE_ALWAYS;
    if (mode == 'a') flags |= FA_OPEN_APPEND;
    return f_open(f, path, flags);
}

static int sd_close(void *f) { return f_close(f); }
static int sd_read(void *f, void *buf, int len)
{
    UINT n;
    return f_read(f, buf, len, &n) == FR_OK ? (int)n : -1;
}
static int sd_write(void *f, const void *buf, int len)
{
    UINT n;
    return f_write(f, buf, len, &n) == FR_OK ? (int)n : -1;
}
static int sd_sync(void *f) { return f_sync(f); }
static int64_t sd_tell(void *f) { return f_tell((FIL *)f); }
static int64_t sd_size(void *f) { return f_size((FIL *)f); }
static int sd_seek(void *f, uint32_t pos) { return f_lseek(f, pos); }
static int sd_truncate(void *f, uint32_t size)
{
    if (f_lseek(f, size) != FR_OK || sd_tell(f) != size) return -1;
    return f_truncate(f);
}

const fs_ops_t gd32_fatfs = {
    .file_size = sizeof(FIL), .dir_size = sizeof(sd_dir_t),
    .mount = sd_mount, .unmount = sd_unmount, .stat = sd_stat,
    .mkdir = sd_mkdir, .remove = sd_remove, .rename = sd_rename,
    .opendir = sd_opendir, .readdir = sd_readdir, .closedir = sd_closedir,
    .open = sd_open, .close = sd_close, .read = sd_read, .write = sd_write, .sync = sd_sync,
    .tell = sd_tell, .size = sd_size, .seek = sd_seek, .truncate = sd_truncate,
};
