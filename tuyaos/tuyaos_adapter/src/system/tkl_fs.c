/* GD32H77X TKL filesystem dispatcher. Only registered mount paths own files. */
#include "gd32h77x_config.h"
#include "tkl_fs.h"
#include "tkl_fs_internal.h"
#include "tkl_memory.h"
#include "tkl_mutex.h"
#include "tuya_error_code.h"
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>

enum { MOUNT_LEN = 32, TREE_PATH_LEN = 512 };
typedef struct {
    FS_DEV_TYPE_T type;
    const fs_ops_t *ops;
    char path[MOUNT_LEN];
} volume_t;

static volume_t volumes[] = {
    {DEV_SDCARD, &gd32_fatfs, ""},
#if defined(ENABLE_GD32H77X_EXT_FS) && ENABLE_GD32H77X_EXT_FS
    {DEV_EXT_FLASH, &gd32_littlefs, ""},
#endif
};

typedef struct handle {
    struct handle *next;
    const fs_ops_t *ops;
    int32_t fd; /* -1 for directories */
    bool readable, writable, append;
    fs_entry_t entry;
    _Alignas(uint64_t) unsigned char object[];
} handle_t;

static handle_t *handles;
static _Atomic(TKL_MUTEX_HANDLE) fs_mutex;

/* FatFS is built without FF_FS_REENTRANT. Serialize volume and handle lifetime
 * as well as I/O. Publish the recursive lock once, including concurrent mounts. */
static TKL_MUTEX_HANDLE acquire(void)
{
    TKL_MUTEX_HANDLE lock = atomic_load(&fs_mutex);
    if (!lock) {
        TKL_MUTEX_HANDLE created;
        if (tkl_mutex_create_init(&created) != OPRT_OK) return NULL;
        if (atomic_compare_exchange_strong(&fs_mutex, &lock, created)) lock = created;
        else tkl_mutex_release(created);
    }
    return tkl_mutex_lock(lock) == OPRT_OK ? lock : NULL;
}

static void release(TKL_MUTEX_HANDLE *lock)
{
    if (*lock) tkl_mutex_unlock(*lock);
}

/* The platform uses GCC. Release on all returns, including errors. */
#define FS_GUARD(failure) \
    TKL_MUTEX_HANDLE guard __attribute__((cleanup(release))) = acquire(); \
    if (!guard) return (failure)

static bool valid_path(const char *p)
{
    if (!p || !*p || strpbrk(p, "\\:")) return false;
    while (*p) {
        if (*p == '/') {
            ++p;
            if (*p == '/') return false;
        }
        size_t n = strcspn(p, "/");
        if ((n == 1 && *p == '.') || (n == 2 && !strncmp(p, "..", 2))) return false;
        p += n;
    }
    return true;
}

static bool matches(const char *path, const char *prefix)
{
    size_t n = strlen(prefix);
    return n && !strncmp(path, prefix, n) && (!path[n] || path[n] == '/');
}

static const fs_ops_t *resolve(const char **path)
{
    if (!valid_path(*path)) return NULL;
    const fs_ops_t *sd = NULL;
    for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); ++i) {
        volume_t *v = &volumes[i];
        if (!v->path[0]) continue;
        if (matches(*path, v->path)) {
            *path += strlen(v->path);
            if (**path == '/') ++*path;
            return v->ops;
        }
        if (v->type == DEV_SDCARD) sd = v->ops;
    }
    /* Keep legacy relative SD paths, never fall back for an absolute path. */
    return **path == '/' ? NULL : sd;
}

int32_t tkl_fs_mount(const char *path, FS_DEV_TYPE_T type)
{
    FS_GUARD(-1);
    if (!valid_path(path) || strlen(path) >= MOUNT_LEN || path[strlen(path) - 1] == '/') return -1;
    volume_t *target = NULL;
    for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); ++i) {
        volume_t *v = &volumes[i];
        if (v->type == type) target = v;
        if (!v->path[0]) continue;
        if (v->type == type) return strcmp(v->path, path) ? -1 : 0;
        if (matches(path, v->path) || matches(v->path, path)) return -1;
    }
    if (!target || target->ops->mount() != 0) return -1;
    strcpy(target->path, path);
    return 0;
}

int32_t tkl_fs_unmount(const char *path)
{
    FS_GUARD(-1);
    if (!path || !*path) return -1;
    for (size_t i = 0; i < sizeof(volumes) / sizeof(volumes[0]); ++i) {
        volume_t *v = &volumes[i];
        if (strcmp(v->path, path)) continue;
        for (handle_t *h = handles; h; h = h->next) {
            if (h->ops == v->ops) return -1;
        }
        if (v->ops->unmount() != 0) return -1;
        v->path[0] = 0;
        return 0;
    }
    return -1;
}

static int lookup(const char *path, fs_stat_t *st)
{
    const fs_ops_t *ops = resolve(&path);
    if (!ops) return -1;
    if (*path) return ops->stat(path, st);
    *st = (fs_stat_t){.directory = true};
    return 0;
}

int32_t tkl_fs_is_exist(const char *path, BOOL_T *exists)
{
    FS_GUARD(-1);
    fs_stat_t st;
    int rc = lookup(path, &st);
    if (!exists || rc < 0) return -1;
    *exists = rc == 0;
    return 0;
}

int32_t tkl_fs_mode(const char *path, uint32_t *mode)
{
    FS_GUARD(-1);
    fs_stat_t st;
    if (!mode || lookup(path, &st)) return -1;
    *mode = st.directory ? 0040755U : 0100644U;
    if (st.readonly) *mode &= ~0222U;
    return 0;
}

int32_t tkl_fgetsize(const char *path)
{
    FS_GUARD(-1);
    fs_stat_t st;
    return !lookup(path, &st) && !st.directory && st.size <= INT32_MAX ? (int32_t)st.size : -1;
}

int32_t tkl_faccess(const char *path, int32_t mode)
{
    FS_GUARD(-1);
    fs_stat_t st;
    if ((mode & ~7) || lookup(path, &st) || ((mode & 2) && st.readonly)) return -1;
    return (mode & 1) && !st.directory ? -1 : 0;
}

int32_t tkl_fs_rename(const char *from, const char *to)
{
    FS_GUARD(-1);
    const fs_ops_t *ops = resolve(&from);
    if (!ops || ops != resolve(&to) || !*from || !*to) return -1;
    return ops->rename(from, to) ? -1 : 0;
}

int32_t tkl_fs_mkdir(const char *path)
{
    FS_GUARD(-1);
    const fs_ops_t *ops = resolve(&path);
    return ops && *path && !ops->mkdir(path) ? 0 : -1;
}

int32_t tkl_fs_remove(const char *path)
{
    FS_GUARD(-1);
    const fs_ops_t *ops = resolve(&path);
    return ops && *path && !ops->remove(path) ? 0 : -1;
}

int32_t tkl_fs_mkdir_r(const char *path)
{
    FS_GUARD(-1);
    const fs_ops_t *ops = resolve(&path);
    char tmp[TREE_PATH_LEN];
    if (!ops || strlen(path) >= sizeof(tmp)) return -1;
    strcpy(tmp, path);
    for (char *p = tmp; *p;) {
        p += strcspn(p, "/");
        char end = *p;
        *p = 0;
        fs_stat_t st;
        int rc = ops->stat(tmp, &st);
        if (rc < 0 || (rc == 0 && !st.directory) || (rc == 1 && ops->mkdir(tmp))) return -1;
        if (!end) break;
        *p++ = '/';
    }
    return 0;
}

static int next_entry(const fs_ops_t *ops, void *dir, fs_entry_t *entry)
{
    int rc;
    do {
        rc = ops->readdir(dir, entry);
    } while (!rc && (!strcmp(entry->name, ".") || !strcmp(entry->name, "..")));
    return rc;
}

/* Depth-first traversal with one directory object. Reopen parents after a
 * deletion because the directory cursor may no longer be valid. */
int32_t tkl_fs_remove_r(const char *path)
{
    FS_GUARD(-1);
    const fs_ops_t *ops = resolve(&path);
    char tmp[TREE_PATH_LEN];
    if (!ops || !*path || strlen(path) >= sizeof(tmp)) return -1;
    strcpy(tmp, path);
    size_t root = strlen(tmp);
    if (tmp[root - 1] == '/') tmp[--root] = 0;
    void *dir = tkl_system_calloc(1, ops->dir_size);
    if (!dir) return -1;
    int rc = -1;
    for (;;) {
        fs_stat_t st;
        if (ops->stat(tmp, &st)) break;
        size_t n = strlen(tmp);
        if (st.directory) {
            if (ops->opendir(dir, tmp)) break;
            fs_entry_t entry;
            int result = next_entry(ops, dir, &entry);
            if (!result) {
                if (n + 2 + strlen(entry.name) > sizeof(tmp) || strpbrk(entry.name, "/\\:")) result = -1;
                else {
                    tmp[n] = '/';
                    strcpy(tmp + n + 1, entry.name);
                }
            }
            if (ops->closedir(dir) || result < 0) break;
            if (!result) continue;
        }
        if (ops->remove(tmp)) break;
        if (n == root) {
            rc = 0;
            break;
        }
        *strrchr(tmp, '/') = 0;
    }
    tkl_system_free(dir);
    return rc;
}

static handle_t *find_handle(void *ptr, bool dir)
{
    for (handle_t *h = handles; h; h = h->next) {
        if (ptr == h && (h->fd < 0) == dir) return h;
    }
    return NULL;
}

static handle_t *by_fd(int32_t fd)
{
    for (handle_t *h = handles; h && fd >= 0; h = h->next) {
        if (h->fd == fd) return h;
    }
    return NULL;
}

static void attach(handle_t *h, const fs_ops_t *ops)
{
    h->ops = ops;
    h->next = handles;
    handles = h;
}

static int detach(void *ptr, bool dir)
{
    handle_t **link = &handles;
    while (*link && *link != ptr) link = &(*link)->next;
    handle_t *h = *link;
    if (!h || (h->fd < 0) != dir) return -1;
    int rc = dir ? h->ops->closedir(h->object) : h->ops->close(h->object);
    *link = h->next;
    tkl_system_free(h);
    return rc ? -1 : 0;
}

int32_t tkl_dir_open(const char *path, TUYA_DIR *dir)
{
    FS_GUARD(-1);
    const fs_ops_t *ops = resolve(&path);
    if (!ops || !dir) return -1;
    handle_t *h = tkl_system_calloc(1, sizeof(*h) + ops->dir_size);
    if (!h) return -1;
    if (ops->opendir(h->object, path)) {
        tkl_system_free(h);
        return -1;
    }
    h->fd = -1;
    attach(h, ops);
    *dir = h;
    return 0;
}

int32_t tkl_dir_close(TUYA_DIR dir)
{
    FS_GUARD(-1);
    return detach(dir, true);
}

int32_t tkl_dir_read(TUYA_DIR dir, TUYA_FILEINFO *info)
{
    FS_GUARD(-1);
    handle_t *h = find_handle(dir, true);
    if (!h || !info || next_entry(h->ops, h->object, &h->entry)) return -1;
    *info = &h->entry;
    return 0;
}

int32_t tkl_dir_name(TUYA_FILEINFO info, const char **name)
{
    if (!info || !name) return -1;
    *name = ((fs_entry_t *)info)->name;
    return 0;
}

int32_t tkl_dir_is_directory(TUYA_FILEINFO info, BOOL_T *result)
{
    if (!info || !result) return -1;
    *result = ((fs_entry_t *)info)->directory;
    return 0;
}

int32_t tkl_dir_is_regular(TUYA_FILEINFO info, BOOL_T *result)
{
    if (!info || !result) return -1;
    *result = !((fs_entry_t *)info)->directory;
    return 0;
}

TUYA_FILE tkl_fopen(const char *path, const char *mode)
{
    FS_GUARD(NULL);
    const fs_ops_t *ops = resolve(&path);
    if (!ops || !*path || !mode || !*mode || !strchr("rwa", *mode)) return NULL;
    const char *suffix = mode + 1;
    if (*suffix && strcmp(suffix, "b") && strcmp(suffix, "+") &&
        strcmp(suffix, "b+") && strcmp(suffix, "+b")) return NULL;
    bool update = strchr(suffix, '+') != NULL;
    handle_t *h = tkl_system_calloc(1, sizeof(*h) + ops->file_size);
    if (!h) return NULL;
    if (ops->open(h->object, path, *mode, update)) {
        tkl_system_free(h);
        return NULL;
    }
    h->readable = *mode == 'r' || update;
    h->writable = *mode != 'r' || update;
    h->append = *mode == 'a';
    h->fd = 3;
    while (by_fd(h->fd)) ++h->fd;
    attach(h, ops);
    return h;
}

int32_t tkl_fclose(TUYA_FILE file)
{
    FS_GUARD(-1);
    return detach(file, false);
}

int32_t tkl_fread(void *buf, int32_t bytes, TUYA_FILE file)
{
    FS_GUARD(-1);
    handle_t *h = find_handle(file, false);
    if (!h || !h->readable || !buf || bytes < 0) return -1;
    int n = h->ops->read(h->object, buf, bytes);
    return n < 0 ? -1 : n;
}

int32_t tkl_fwrite(void *buf, int32_t bytes, TUYA_FILE file)
{
    FS_GUARD(-1);
    handle_t *h = find_handle(file, false);
    if (!h || !h->writable || !buf || bytes < 0) return -1;
    if (h->append && tkl_fseek(file, 0, SEEK_END)) return -1;
    int n = h->ops->write(h->object, buf, bytes);
    return n < 0 ? -1 : n;
}

int32_t tkl_fileno(TUYA_FILE file)
{
    FS_GUARD(-1);
    handle_t *h = find_handle(file, false);
    return h ? h->fd : -1;
}

int32_t tkl_fsync(int32_t fd)
{
    FS_GUARD(-1);
    handle_t *h = by_fd(fd);
    return h && !h->ops->sync(h->object) ? 0 : -1;
}

int32_t tkl_fflush(TUYA_FILE file)
{
    FS_GUARD(-1);
    handle_t *h = find_handle(file, false);
    return h && !h->ops->sync(h->object) ? 0 : -1;
}

int32_t tkl_fgetc(TUYA_FILE file)
{
    uint8_t ch;
    return tkl_fread(&ch, 1, file) == 1 ? ch : EOF;
}

char *tkl_fgets(char *buf, int32_t len, TUYA_FILE file)
{
    FS_GUARD(NULL);
    handle_t *h = find_handle(file, false);
    if (!h || !h->readable || !buf || len < 2) return NULL;
    int i = 0;
    while (i < len - 1 && h->ops->read(h->object, buf + i, 1) == 1) {
        if (buf[i++] == '\n') break;
    }
    buf[i] = 0;
    return i ? buf : NULL;
}

int32_t tkl_feof(TUYA_FILE file)
{
    FS_GUARD(0);
    handle_t *h = find_handle(file, false);
    return h && h->ops->tell(h->object) >= h->ops->size(h->object);
}

int32_t tkl_fseek(TUYA_FILE file, int64_t off, int32_t whence)
{
    FS_GUARD(-1);
    handle_t *h = find_handle(file, false);
    if (!h) return -1;
    int64_t base = 0;
    if (whence == SEEK_CUR) base = h->ops->tell(h->object);
    else if (whence == SEEK_END) base = h->ops->size(h->object);
    else if (whence != SEEK_SET) return -1;
    if (base < 0 || off < -base || off > UINT32_MAX - base) return -1;
    return h->ops->seek(h->object, base + off) ? -1 : 0;
}

int64_t tkl_ftell(TUYA_FILE file)
{
    FS_GUARD(-1);
    handle_t *h = find_handle(file, false);
    return h ? h->ops->tell(h->object) : -1;
}

int32_t tkl_ftruncate(int32_t fd, uint64_t length)
{
    FS_GUARD(-1);
    handle_t *h = by_fd(fd);
    if (!h || !h->writable || length > UINT32_MAX) return -1;
    return h->ops->truncate(h->object, length) ? -1 : 0;
}
