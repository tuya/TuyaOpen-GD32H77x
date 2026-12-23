/* Production filesystems, simulated media. No physical flash access. */
#include <assert.h>
#include <pthread.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "tkl_fs.h"
#include "tkl_mutex.h"
#include "tkl_memory.h"
#include "gd32h77x_spi_nor.h"
#include "gd32_lfs_config.h"
#include "vendor/lfs.h"
#include "ff.h"
#include "diskio.h"

static uint8_t nor[128 * 4096], sd[4096 * 512];
static unsigned modifications;
void *tkl_system_calloc(size_t n, size_t size) { return calloc(n, size); }
void tkl_system_free(void *p) { free(p); }
void *ff_memalloc(UINT n) { return malloc(n); }
void ff_memfree(void *p) { free(p); }

OPERATE_RET tkl_mutex_create_init(TKL_MUTEX_HANDLE *lock)
{
    pthread_mutexattr_t attr;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    *lock = malloc(sizeof(pthread_mutex_t));
    assert(*lock && !pthread_mutex_init(*lock, &attr));
    pthread_mutexattr_destroy(&attr);
    return 0;
}
OPERATE_RET tkl_mutex_lock(TKL_MUTEX_HANDLE m) { return pthread_mutex_lock(m); }
OPERATE_RET tkl_mutex_unlock(TKL_MUTEX_HANDLE m) { return pthread_mutex_unlock(m); }
OPERATE_RET tkl_mutex_release(TKL_MUTEX_HANDLE m)
{
    pthread_mutex_destroy(m);
    free(m);
    return 0;
}

DSTATUS disk_initialize(BYTE drive) { return drive != 0; }
DSTATUS disk_status(BYTE drive) { return drive != 0; }
DRESULT disk_read(BYTE drive, BYTE *buf, LBA_t sector, UINT count)
{
    assert(!drive && sector < 4096 && count <= 4096 - sector);
    memcpy(buf, sd + sector * 512, count * 512);
    return RES_OK;
}
DRESULT disk_write(BYTE drive, const BYTE *buf, LBA_t sector, UINT count)
{
    assert(!drive && sector < 4096 && count <= 4096 - sector);
    memcpy(sd + sector * 512, buf, count * 512);
    return RES_OK;
}
DRESULT disk_ioctl(BYTE drive, BYTE cmd, void *buf)
{
    assert(!drive);
    if (cmd == GET_SECTOR_COUNT) *(LBA_t *)buf = 4096;
    else if (cmd == GET_BLOCK_SIZE) *(DWORD *)buf = 1;
    else if (cmd != CTRL_SYNC) return RES_PARERR;
    return RES_OK;
}

OPERATE_RET gd32h77x_spi_nor_get_info(gd32h77x_spi_nor_info_t *info)
{
    *info = (gd32h77x_spi_nor_info_t){0xc84019, sizeof(nor), 256, 4096};
    return 0;
}
static unsigned reads, bursts;
OPERATE_RET gd32h77x_spi_nor_read(uint32_t addr, void *buf, uint32_t len)
{
    assert(addr < sizeof(nor) && len <= sizeof(nor) - addr);
    ++reads;
    if (len > 256) ++bursts;
    memcpy(buf, nor + addr, len);
    return 0;
}
OPERATE_RET gd32h77x_spi_nor_program(uint32_t addr, const void *buf, uint32_t len)
{
    assert(addr < sizeof(nor) && len <= sizeof(nor) - addr && !(addr % 256) && !(len % 256));
    ++modifications;
    for (uint32_t i = 0; i < len; ++i) nor[addr + i] &= ((const uint8_t *)buf)[i];
    return 0;
}
OPERATE_RET gd32h77x_spi_nor_erase(uint32_t addr, uint32_t len)
{
    assert(addr < sizeof(nor) && !(addr % 4096) && len == 4096);
    ++modifications;
    memset(nor + addr, 0xff, len);
    return 0;
}

static int rd(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, void *p, lfs_size_t n)
{
    return gd32h77x_spi_nor_read(b * c->block_size + o, p, n);
}
static int prog(const struct lfs_config *c, lfs_block_t b, lfs_off_t o, const void *p, lfs_size_t n)
{
    return gd32h77x_spi_nor_program(b * c->block_size + o, p, n);
}
static int erase(const struct lfs_config *c, lfs_block_t b)
{
    return gd32h77x_spi_nor_erase(b * c->block_size, c->block_size);
}
static int sync_disk(const struct lfs_config *c) { (void)c; return 0; }

static void prepare_image(void)
{
    lfs_t fs;
    uint8_t r[256], w[256], a[128];
    struct lfs_config cfg = {
        .read = rd, .prog = prog, .erase = erase, .sync = sync_disk,
        .read_size = 16, .prog_size = 256, .block_size = 4096, .block_count = sizeof(nor) / 4096,
        .cache_size = 256, .lookahead_size = sizeof(a), .block_cycles = 500,
        .read_buffer = r, .prog_buffer = w, .lookahead_buffer = a,
    };
    assert(!lfs_format(&fs, &cfg));
}

static void *round_trip(void *name)
{
    uint8_t data[513], check[513];
    memset(data, ((char *)name)[1], sizeof(data));
    TUYA_FILE f = tkl_fopen(name, "w+b");
    assert(f);
    for (int i = 0; i < 80; ++i) {
        data[0] = i;
        assert(tkl_fwrite(data, sizeof(data), f) == sizeof(data));
    }
    assert(!tkl_fsync(tkl_fileno(f)));
    assert(tkl_ftell(f) == 80 * sizeof(data));
    assert(tkl_fseek(f, INT64_MIN, SEEK_CUR) < 0);
    assert(!tkl_fseek(f, 0, SEEK_SET));
    for (int i = 0; i < 80; ++i) {
        data[0] = i;
        assert(tkl_fread(check, sizeof(check), f) == sizeof(data) && !memcmp(check, data, sizeof(data)));
    }
    assert(tkl_feof(f));
    assert(!tkl_ftruncate(tkl_fileno(f), 2));
    assert(!tkl_fclose(f));
    f = tkl_fopen(name, "ab");
    assert(f && !tkl_fseek(f, 0, SEEK_SET));
    assert(tkl_fwrite("abc\n", 4, f) == 4 && !tkl_fflush(f) && !tkl_fclose(f));
    return NULL;
}

static void verify(const char *path)
{
    assert(tkl_fgetsize(path) == 6);
    TUYA_FILE f = tkl_fopen(path, "r");
    char line[8];
    assert(f && tkl_fgetc(f) == 0 && tkl_fgetc(f) == path[1]);
    assert(tkl_fgets(line, sizeof(line), f) && !strcmp(line, "abc\n"));
    assert(tkl_fwrite(line, 1, f) < 0 && tkl_ftruncate(tkl_fileno(f), 0) < 0);
    assert(!tkl_fclose(f));
}

static void stream_reads(void)
{
    uint8_t data[16411], out[sizeof(data) + 1];
    const char *path = "/extflash/a/stream";
    for (unsigned pass = 0; pass < 2; ++pass) {
        for (size_t i = 0; i < sizeof(data); ++i) data[i] = (uint8_t)(pass + i * 23 + i / 251);
        TUYA_FILE f = tkl_fopen(path, "wb");
        assert(f && tkl_fwrite(data, sizeof(data), f) == sizeof(data) && !tkl_fclose(f));
        f = tkl_fopen(path, "rb");
        reads = bursts = 0;
        assert(f && tkl_fread(out + 1, sizeof(data), f) == sizeof(data));
        assert(!memcmp(data, out + 1, sizeof(data)));
        assert(bursts >= 4 && reads < 40);
        assert(!tkl_fseek(f, 4041, SEEK_SET));
        assert(tkl_fread(out, 8193, f) == 8193 && !memcmp(data + 4041, out, 8193));
        assert(!tkl_fclose(f));
    }
}

int main(void)
{
    uint8_t work[4096];
    assert(f_mkfs("", NULL, work, sizeof(work)) == FR_OK);
    assert(!tkl_fs_mount("/sdcard", DEV_SDCARD));
    memset(nor, 0xff, sizeof(nor));
    memcpy(nor, "WUI1", 4);
    assert(tkl_fs_mount("/extflash", DEV_EXT_FLASH) < 0 && !modifications);
    assert(!tkl_fopen("/extflash/lost", "w") && !tkl_fopen("/sdcard2/lost", "w"));
    prepare_image();
    assert(!tkl_fs_mount("/extflash", DEV_EXT_FLASH));
    assert(tkl_fs_mount("/other", DEV_EXT_FLASH) < 0 && tkl_fs_mount("/kv", DEV_INNER_FLASH) < 0);
    assert(!tkl_fopen("/extflash/../sdcard/bad", "w"));
    assert(!tkl_fs_mkdir_r("/extflash/a/b") && !tkl_fs_mkdir_r("/sdcard/a/b"));
    stream_reads();
    pthread_t threads[3];
    char *paths[] = {"/extflash/a/b/test", "/sdcard/a/b/test", "/extflash/a/b/data"};
    for (int i = 0; i < 3; ++i) assert(!pthread_create(&threads[i], NULL, round_trip, paths[i]));
    for (int i = 0; i < 3; ++i) assert(!pthread_join(threads[i], NULL));
    assert(tkl_fs_rename(paths[0], paths[1]) < 0);
    TUYA_DIR dir;
    TUYA_FILEINFO info;
    BOOL_T result;
    const char *name;
    assert(!tkl_dir_open("/extflash", &dir) && !tkl_dir_read(dir, &info));
    assert(!tkl_dir_name(info, &name) && !strcmp(name, "a"));
    assert(!tkl_dir_is_directory(info, &result) && result);
    assert(tkl_fs_unmount("/extflash") < 0 && !tkl_dir_close(dir));
    TUYA_FILE file = tkl_fopen(paths[1], "rb");
    assert(file && tkl_fs_unmount("/sdcard") < 0 && !tkl_fs_unmount("/extflash"));
    assert(!tkl_fclose(file) && !tkl_fs_unmount("/sdcard"));
    assert(!tkl_fs_mount("/extflash", DEV_EXT_FLASH) && !tkl_fs_mount("/sdcard", DEV_SDCARD));
    for (int i = 0; i < 3; ++i) verify(paths[i]);
    assert(!tkl_fs_rename(paths[0], "/extflash/a/log"));
    assert(!tkl_fs_remove_r("/extflash/a") && !tkl_fs_remove_r("/sdcard/a"));
    assert(!tkl_fs_is_exist("/extflash/a", &result) && !result);
    assert(tkl_fs_remove_r("/extflash/") < 0);
    assert(!tkl_fs_unmount("/extflash") && !tkl_fs_unmount("/sdcard"));
    return 0;
}
