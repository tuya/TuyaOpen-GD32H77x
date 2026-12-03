add_library(gd32h77x_upgrade STATIC
    gd32h77x_upgrade.c
    gd32h77x_upgrade_boot.c
    gd32h77x_upgrade_test.c
)

target_include_directories(gd32h77x_upgrade
    PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include"
)

target_link_libraries(gd32h77x_upgrade
    PUBLIC gd32h77x_drivers
    PRIVATE gd32h77x_console gd32h77x_gd32_sdk
)
