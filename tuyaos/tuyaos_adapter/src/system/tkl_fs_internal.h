/* Private interface. All callbacks run under the recursive TKL filesystem lock.
 * Paths are volume-relative, with an empty string denoting the root. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    bool directory;
    bool readonly;
    uint32_t size;
} fs_stat_t;

typedef struct {
    const char *name;
    bool directory;
} fs_entry_t;

typedef struct {
    size_t file_size, dir_size;
    int (*mount)(void);
    int (*unmount)(void);
    int (*stat)(const char *, fs_stat_t *); /* 0 found, 1 absent, -1 I/O error */
    int (*mkdir)(const char *);
    int (*remove)(const char *);
    int (*rename)(const char *, const char *);
    int (*opendir)(void *, const char *);
    int (*readdir)(void *, fs_entry_t *); /* 0 entry, 1 end, -1 error */
    int (*closedir)(void *);
    int (*open)(void *, const char *, char, bool);
    int (*close)(void *);
    int (*read)(void *, void *, int);
    int (*write)(void *, const void *, int);
    int (*sync)(void *);
    int64_t (*tell)(void *);
    int64_t (*size)(void *);
    int (*seek)(void *, uint32_t);
    int (*truncate)(void *, uint32_t);
} fs_ops_t;

extern const fs_ops_t gd32_fatfs;
extern const fs_ops_t gd32_littlefs;
