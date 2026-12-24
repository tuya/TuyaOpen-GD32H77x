add_library(${EXAMPLE_LIB})
target_sources(${EXAMPLE_LIB} PRIVATE ${CMAKE_CURRENT_LIST_DIR}/src/spi_nor_probe.c)
