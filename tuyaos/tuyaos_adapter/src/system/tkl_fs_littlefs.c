/* Synchronous SPI NOR backend. All caches belong to this volume or its open files. */
#include "gd32h77x_spi_nor.h"
#include "tuya_error_code.h"
#include "gd32_lfs_config.h"
#include "vendor/lfs.h"
#include "tkl_fs_internal.h"
#include <string.h>

enum { CACHE = 256, LOOKAHEAD = 128 };
static lfs_t volume;

/* LittleFS payloads usually start after a few CTZ pointers. A 4096-byte
 * sector then takes sixteen cache fills even for a large sequential read.
 * Fetch the remaining bytes on the second consecutive cache fill only.
 * Access is serialized by the filesystem lock. */
static struct {
    lfs_block_t block;
    lfs_off_t start, next;
    uint8_t data[4096];
} stream;

/* The CTZ search repeatedly follows the same 4-byte links near block
 * starts. Cache exact addresses, without interpreting on-disk structures. */
enum { LINK_SLOTS = 64 };
static struct {
    uint32_t tag;
    uint8_t bytes[4];
} links[LINK_SLOTS];

static void drop_stream(void)
{
    stream.next = 0;
    stream.start = sizeof(stream.data);
}

static void invalidate_reads(void)
{
    drop_stream();
    memset(links, 0, sizeof(links));
}

static uint8_t read_cache[CACHE], prog_cache[CACHE], lookahead[LOOKAHEAD];

typedef struct {
    lfs_file_t file;
    struct lfs_file_config cfg;
    uint8_t cache[CACHE];
} ext_file_t;

typedef struct {
    lfs_dir_t dir;
    struct lfs_info info;
} ext_dir_t;

static int block_read(const struct lfs_config *cfg, lfs_block_t block, lfs_off_t off, void *buf, lfs_size_t size)
{
    uint32_t addr = block * cfg->block_size + off;
    if (size == 4 && off < 64) {
        /* Avoid collisions between power-of-two block strides. Zero is empty. */
        unsigned slot = ((block ^ (block >> 6)) + 13U * (off / 4)) % LINK_SLOTS;
        if (links[slot].tag != addr + 1U) {
            if (gd32h77x_spi_nor_read(addr, buf, size) != OPRT_OK) return LFS_ERR_IO;
            memcpy(links[slot].bytes, buf, size);
            links[slot].tag = addr + 1U;
        } else {
            memcpy(buf, links[slot].bytes, size);
        }
        return 0;
    }
    if (cfg->block_size == sizeof(stream.data) && size == CACHE) {
        if (stream.block == block && off >= stream.start) {
            memcpy(buf, stream.data + off, size);
            return 0;
        }
        if (stream.block == block && stream.next == off && off != 0 && off + size < cfg->block_size) {
            drop_stream();
            if (gd32h77x_spi_nor_read(addr, stream.data + off, cfg->block_size - off) != OPRT_OK)
                return LFS_ERR_IO;
            stream.start = off;
            memcpy(buf, stream.data + off, size);
            return 0;
        }
        drop_stream();
        stream.block = block;
        stream.next = off + size;
    }
    return gd32h77x_spi_nor_read(addr, buf, size) == OPRT_OK ? 0 : LFS_ERR_IO;
}

static int block_prog(const struct lfs_config *cfg, lfs_block_t block, lfs_off_t off, const void *buf, lfs_size_t size)
{
    invalidate_reads();
    return gd32h77x_spi_nor_program(block * cfg->block_size + off, buf, size) == OPRT_OK ? 0 : LFS_ERR_IO;
}

static int block_erase(const struct lfs_config *cfg, lfs_block_t block)
{
    invalidate_reads();
    return gd32h77x_spi_nor_erase(block * cfg->block_size, cfg->block_size) == OPRT_OK ? 0 : LFS_ERR_IO;
}

static int block_sync(const struct lfs_config *cfg)
{
    (void)cfg; /* Program and erase wait for completion and verify data. */
    return 0;
}

static struct lfs_config config = {
    .read = block_read, .prog = block_prog, .erase = block_erase, .sync = block_sync,
    .read_size = 4, .prog_size = CACHE, .block_cycles = 500, .cache_size = CACHE,
    .lookahead_size = LOOKAHEAD, .read_buffer = read_cache, .prog_buffer = prog_cache,
    .lookahead_buffer = lookahead,
};

static int ext_mount(void)
{
    gd32h77x_spi_nor_info_t info;
    if (gd32h77x_spi_nor_get_info(&info) != OPRT_OK || info.page_size != CACHE ||
        !info.erase_size || info.erase_size % CACHE || info.size % info.erase_size ||
        info.size / info.erase_size < 2) return -1;
    invalidate_reads();
    config.block_size = info.erase_size;
    config.block_count = info.size / info.erase_size;
    return lfs_mount(&volume, &config);
}

static int ext_unmount(void) { return lfs_unmount(&volume); }

static int ext_stat(const char *path, fs_stat_t *out)
{
    struct lfs_info info;
    int rc = lfs_stat(&volume, path, &info);
    if (rc != 0) return rc == LFS_ERR_NOENT ? 1 : -1;
    *out = (fs_stat_t){.directory = info.type == LFS_TYPE_DIR, .size = info.size};
    return 0;
}

static int ext_mkdir(const char *p) { return lfs_mkdir(&volume, p); }
static int ext_remove(const char *p) { return lfs_remove(&volume, p); }
static int ext_rename(const char *a, const char *b) { return lfs_rename(&volume, a, b); }
static int ext_opendir(void *d, const char *p) { return lfs_dir_open(&volume, &((ext_dir_t *)d)->dir, p); }
static int ext_closedir(void *d) { return lfs_dir_close(&volume, &((ext_dir_t *)d)->dir); }

static int ext_readdir(void *d, fs_entry_t *entry)
{
    ext_dir_t *ctx = d;
    int rc = lfs_dir_read(&volume, &ctx->dir, &ctx->info);
    if (rc <= 0) return rc == 0 ? 1 : -1;
    entry->name = ctx->info.name;
    entry->directory = ctx->info.type == LFS_TYPE_DIR;
    return 0;
}

static int ext_open(void *ctx, const char *path, char mode, bool update)
{
    ext_file_t *f = ctx;
    int flags = update ? LFS_O_RDWR : (mode == 'r' ? LFS_O_RDONLY : LFS_O_WRONLY);
    if (mode == 'w') flags |= LFS_O_CREAT | LFS_O_TRUNC;
    if (mode == 'a') flags |= LFS_O_CREAT | LFS_O_APPEND;
    f->cfg.buffer = f->cache;
    return lfs_file_opencfg(&volume, &f->file, path, flags, &f->cfg);
}

static int ext_close(void *f) { return lfs_file_close(&volume, f); }
static int ext_read(void *f, void *buf, int len) { return lfs_file_read(&volume, f, buf, len); }
static int ext_write(void *f, const void *buf, int len) { return lfs_file_write(&volume, f, buf, len); }
static int ext_sync(void *f) { return lfs_file_sync(&volume, f); }
static int64_t ext_tell(void *f) { return lfs_file_tell(&volume, f); }
static int64_t ext_size(void *f) { return lfs_file_size(&volume, f); }
static int ext_seek(void *f, uint32_t pos)
{
    return pos <= LFS_FILE_MAX && lfs_file_seek(&volume, f, pos, LFS_SEEK_SET) >= 0 ? 0 : -1;
}
static int ext_truncate(void *f, uint32_t size) { return lfs_file_truncate(&volume, f, size); }

const fs_ops_t gd32_littlefs = {
    .file_size = sizeof(ext_file_t), .dir_size = sizeof(ext_dir_t),
    .mount = ext_mount, .unmount = ext_unmount, .stat = ext_stat,
    .mkdir = ext_mkdir, .remove = ext_remove, .rename = ext_rename,
    .opendir = ext_opendir, .readdir = ext_readdir, .closedir = ext_closedir,
    .open = ext_open, .close = ext_close, .read = ext_read, .write = ext_write, .sync = ext_sync,
    .tell = ext_tell, .size = ext_size, .seek = ext_seek, .truncate = ext_truncate,
};
