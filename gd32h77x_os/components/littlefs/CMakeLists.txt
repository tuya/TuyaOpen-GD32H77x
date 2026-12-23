add_library(gd32h77x_littlefs STATIC EXCLUDE_FROM_ALL vendor/lfs.c vendor/lfs_util.c)
target_compile_options(gd32h77x_littlefs PRIVATE -include "${CMAKE_CURRENT_SOURCE_DIR}/gd32_lfs_config.h")
target_include_directories(gd32h77x_littlefs INTERFACE "${CMAKE_CURRENT_SOURCE_DIR}")
