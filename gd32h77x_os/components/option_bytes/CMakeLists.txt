add_library(gd32h77x_option_bytes STATIC
    gd32h77x_option_bytes.c
)

target_include_directories(gd32h77x_option_bytes
    PUBLIC "${CMAKE_CURRENT_LIST_DIR}/include"
)

target_link_libraries(gd32h77x_option_bytes
    PUBLIC gd32h77x_drivers
    PRIVATE gd32h77x_console
)
