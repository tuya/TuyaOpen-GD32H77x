/* Private namespace for the platform copy. Never export these flags to TAL KV. */
#pragma once
#define LFS_NO_MALLOC
#define LFS_NO_DEBUG
#define LFS_NO_WARN
#define LFS_NO_ERROR

#define lfs_format gd32_lfs_format
#define lfs_mount gd32_lfs_mount
#define lfs_unmount gd32_lfs_unmount
#define lfs_remove gd32_lfs_remove
#define lfs_rename gd32_lfs_rename
#define lfs_stat gd32_lfs_stat
#define lfs_getattr gd32_lfs_getattr
#define lfs_setattr gd32_lfs_setattr
#define lfs_removeattr gd32_lfs_removeattr
#define lfs_file_open gd32_lfs_file_open
#define lfs_file_opencfg gd32_lfs_file_opencfg
#define lfs_file_close gd32_lfs_file_close
#define lfs_file_sync gd32_lfs_file_sync
#define lfs_file_read gd32_lfs_file_read
#define lfs_file_write gd32_lfs_file_write
#define lfs_file_seek gd32_lfs_file_seek
#define lfs_file_truncate gd32_lfs_file_truncate
#define lfs_file_tell gd32_lfs_file_tell
#define lfs_file_rewind gd32_lfs_file_rewind
#define lfs_file_size gd32_lfs_file_size
#define lfs_mkdir gd32_lfs_mkdir
#define lfs_dir_open gd32_lfs_dir_open
#define lfs_dir_close gd32_lfs_dir_close
#define lfs_dir_read gd32_lfs_dir_read
#define lfs_dir_seek gd32_lfs_dir_seek
#define lfs_dir_tell gd32_lfs_dir_tell
#define lfs_dir_rewind gd32_lfs_dir_rewind
#define lfs_fs_stat gd32_lfs_fs_stat
#define lfs_fs_size gd32_lfs_fs_size
#define lfs_fs_traverse gd32_lfs_fs_traverse
#define lfs_fs_gc gd32_lfs_fs_gc
#define lfs_fs_mkconsistent gd32_lfs_fs_mkconsistent
#define lfs_fs_grow gd32_lfs_fs_grow
#define lfs_migrate gd32_lfs_migrate
#define lfs_crc gd32_lfs_crc
