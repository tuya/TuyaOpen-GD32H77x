cmake_minimum_required(VERSION 3.20)
project(gd32h77x_firmware LANGUAGES C CXX ASM)

set(GD32H77X_OTA_LINK_SLOT "A" CACHE STRING "GD32H77X OTA link slot")
set_property(CACHE GD32H77X_OTA_LINK_SLOT PROPERTY STRINGS A B)
string(TOUPPER "${GD32H77X_OTA_LINK_SLOT}" GD32H77X_OTA_LINK_SLOT)
if(NOT GD32H77X_OTA_LINK_SLOT MATCHES "^[AB]$")
    message(FATAL_ERROR "GD32H77X_OTA_LINK_SLOT must be A or B")
endif()

include("${BUILD_PARAM_PATH}/build_param.cmake")
if(NOT DEFINED GD32H77X_PROJECT_CONTEXT OR NOT EXISTS "${GD32H77X_PROJECT_CONTEXT}")
    message(FATAL_ERROR "Missing GD32H77X project context: ${GD32H77X_PROJECT_CONTEXT}")
endif()
include("${GD32H77X_PROJECT_CONTEXT}")
set(GD32H77X_PLATFORM_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
if(NOT DEFINED GD32H77X_PROJECT_DIR OR
        NOT EXISTS "${GD32H77X_PROJECT_DIR}/project.cmake")
    message(FATAL_ERROR "Invalid GD32H77X_PROJECT_DIR: ${GD32H77X_PROJECT_DIR}")
endif()
# Resolve the selected platform default or complete board CSV override during
# configure, so every build consumes one layout snapshot for C, linker and
# image verification. Watch both board CSV paths for content and presence
# changes in a warm build tree.
set(GD32H77X_LAYOUT_RESOLVER "${CMAKE_CURRENT_SOURCE_DIR}/gd32h77x_os/tools/firmware/resolve_memory_layout.py")
set(GD32H77X_CHIPS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/gd32h77x_os/chips")
set(GD32H77X_GEOMETRIES "${GD32H77X_CHIPS_ROOT}/geometries.json")
set(GD32H77X_PLATFORM_CHIPS "${GD32H77X_CHIPS_ROOT}/platform_chips.json")
# The registry key is the official DFP device name (for example GD32H77DIW),
# not a board- or capacity-derived name. Keep this in sync with the resolver.
file(READ "${GD32H77X_PLATFORM_CHIPS}" GD32H77X_CHIPS_JSON)
string(JSON GD32H77X_TARGET_CHIP ERROR_VARIABLE GD32H77X_CHIP_ERROR
    GET "${GD32H77X_CHIPS_JSON}" platform_chips "${PLATFORM_CHIP}" target_chip)
if(GD32H77X_CHIP_ERROR)
    message(FATAL_ERROR "No memory layout registered for chip ${PLATFORM_CHIP}: ${GD32H77X_CHIP_ERROR}")
endif()
string(LENGTH "${GD32H77X_TARGET_CHIP}" GD32H77X_TARGET_CHIP_LENGTH)
if(GD32H77X_TARGET_CHIP_LENGTH LESS 3)
    message(FATAL_ERROR "Invalid GD32H77X target chip: ${GD32H77X_TARGET_CHIP}")
endif()
math(EXPR GD32H77X_DEVICE_PREFIX_LENGTH "${GD32H77X_TARGET_CHIP_LENGTH} - 2")
math(EXPR GD32H77X_DEVICE_LAST_INDEX "${GD32H77X_TARGET_CHIP_LENGTH} - 1")
string(SUBSTRING "${GD32H77X_TARGET_CHIP}" 0 ${GD32H77X_DEVICE_PREFIX_LENGTH} GD32H77X_DEVICE_PREFIX)
string(SUBSTRING "${GD32H77X_TARGET_CHIP}" ${GD32H77X_DEVICE_LAST_INDEX} 1 GD32H77X_DEVICE_PACKAGE)
set(GD32H77X_DEVICE_DEFINE "${GD32H77X_DEVICE_PREFIX}X${GD32H77X_DEVICE_PACKAGE}")
message(STATUS "GD32H77X device define: ${GD32H77X_DEVICE_DEFINE} (chip ${PLATFORM_CHIP})")
set(LINKER_TEMPLATE "${CMAKE_CURRENT_SOURCE_DIR}/gd32h77x_os/components/startup/gd32h77x_linker.ld.in")
if(NOT EXISTS "${LINKER_TEMPLATE}")
    message(FATAL_ERROR "Missing GD32H77X linker template: ${LINKER_TEMPLATE}")
endif()
set(GD32H77X_DEFAULT_PARTITIONS "${GD32H77X_CHIPS_ROOT}/${GD32H77X_TARGET_CHIP}/partitions.csv")
set(GD32H77X_DEFAULT_DEVICES "${GD32H77X_CHIPS_ROOT}/${GD32H77X_TARGET_CHIP}/flash_devices.csv")
set(GD32H77X_BOARD_DIR "${OPEN_ROOT}/boards/GD32H77X/${PLATFORM_BOARD}")
set(GD32H77X_BOARD_PLATFORM_CONFIG_DIR "${GD32H77X_BOARD_DIR}/platform_config")
set(GD32H77X_BOARD_PARTITIONS "${GD32H77X_BOARD_PLATFORM_CONFIG_DIR}/partitions.csv")
set(GD32H77X_BOARD_DEVICES "${GD32H77X_BOARD_PLATFORM_CONFIG_DIR}/flash_devices.csv")
set(GD32H77X_BOARD_LAYOUT "${GD32H77X_BOARD_PLATFORM_CONFIG_DIR}/layout.json")
set(GD32H77X_CHIP_LAYOUT "${GD32H77X_CHIPS_ROOT}/${GD32H77X_TARGET_CHIP}/layout.json")
if(NOT EXISTS "${GD32H77X_BOARD_LAYOUT}" AND EXISTS "${GD32H77X_CHIP_LAYOUT}")
    set(GD32H77X_BOARD_LAYOUT "${GD32H77X_CHIP_LAYOUT}")
endif()
set(GD32H77X_DIRECT_BOOT FALSE)
set(GD32H77X_SINGLE_IMAGE FALSE)
if(EXISTS "${GD32H77X_BOARD_LAYOUT}")
    file(READ "${GD32H77X_BOARD_LAYOUT}" GD32H77X_BOARD_LAYOUT_JSON)
    string(JSON GD32H77X_LAYOUT_SCHEMA ERROR_VARIABLE GD32H77X_LAYOUT_SCHEMA_ERROR
        GET "${GD32H77X_BOARD_LAYOUT_JSON}" schema_version)
    if(GD32H77X_LAYOUT_SCHEMA_ERROR OR NOT GD32H77X_LAYOUT_SCHEMA EQUAL 1)
        message(FATAL_ERROR "Invalid layout override schema in ${GD32H77X_BOARD_LAYOUT}")
    endif()
    string(JSON GD32H77X_VECTOR_PARTITION ERROR_VARIABLE GD32H77X_VECTOR_PARTITION_ERROR
        GET "${GD32H77X_BOARD_LAYOUT_JSON}" vector_partition)
    if(GD32H77X_VECTOR_PARTITION_ERROR OR NOT GD32H77X_VECTOR_PARTITION MATCHES "^(boot|primary)$")
        message(FATAL_ERROR "layout.json vector_partition must be boot or primary")
    endif()
    if(GD32H77X_VECTOR_PARTITION STREQUAL "boot")
        set(GD32H77X_DIRECT_BOOT TRUE)
    endif()
    string(JSON GD32H77X_SINGLE_IMAGE_JSON ERROR_VARIABLE GD32H77X_SINGLE_IMAGE_ERROR
        GET "${GD32H77X_BOARD_LAYOUT_JSON}" single_image)
    if(NOT GD32H77X_SINGLE_IMAGE_ERROR)
        if(NOT GD32H77X_SINGLE_IMAGE_JSON MATCHES "^(0|1|ON|OFF|TRUE|FALSE|true|false)$")
            message(FATAL_ERROR "layout.json single_image must be boolean")
        endif()
        if(GD32H77X_SINGLE_IMAGE_JSON MATCHES "^(1|ON|TRUE|true)$")
            set(GD32H77X_SINGLE_IMAGE TRUE)
        endif()
    endif()
    if(GD32H77X_SINGLE_IMAGE AND NOT GD32H77X_DIRECT_BOOT)
        message(FATAL_ERROR "single_image requires vector_partition=boot")
    endif()
endif()
file(GLOB GD32H77X_BOARD_LAYOUT_STATE CONFIGURE_DEPENDS
    "${GD32H77X_BOARD_PARTITIONS}" "${GD32H77X_BOARD_DEVICES}" "${GD32H77X_BOARD_LAYOUT}"
    "${GD32H77X_CHIP_LAYOUT}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${GD32H77X_LAYOUT_RESOLVER}" "${GD32H77X_DEFAULT_PARTITIONS}"
    "${GD32H77X_DEFAULT_DEVICES}"
    "${GD32H77X_GEOMETRIES}" "${GD32H77X_PLATFORM_CHIPS}" "${LINKER}"
    "${BUILD_PARAM_PATH}/build_param.json" "${GD32H77X_PROJECT_CONTEXT}")
if(EXISTS "${GD32H77X_BOARD_PARTITIONS}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GD32H77X_BOARD_PARTITIONS}")
endif()
if(EXISTS "${GD32H77X_BOARD_DEVICES}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GD32H77X_BOARD_DEVICES}")
endif()
if(EXISTS "${GD32H77X_BOARD_LAYOUT}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${GD32H77X_BOARD_LAYOUT}")
endif()
set(GD32H77X_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/memory")
if(TOS_PYTHON)
    set(GD32H77X_PYTHON "${TOS_PYTHON}")
else()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(GD32H77X_PYTHON "${Python3_EXECUTABLE}")
endif()

# Platform-owned configuration is independent from TuyaOpen's Kconfig. The
# generic backend consumes Kconfig defaults, chip defaults and one explicitly
# selected project config. Board discovery and TuyaOpen staging happen in the
# caller before this project is configured.
set(GD32H77X_CONFIG_SCRIPT "${CMAKE_CURRENT_SOURCE_DIR}/platform_config.py")
set(GD32H77X_CONFIG_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated/platform_config")
set(GD32H77X_CONFIG_HEADER "${GD32H77X_CONFIG_DIR}/include/gd32h77x_config.h")
set(GD32H77X_CONFIG_CMAKE "${GD32H77X_CONFIG_DIR}/gd32h77x_config.cmake")
if(NOT DEFINED GD32H77X_PROJECT_CONFIG OR GD32H77X_PROJECT_CONFIG STREQUAL "")
    if(EXISTS "${GD32H77X_PROJECT_DIR}/project.config")
        set(GD32H77X_PROJECT_CONFIG "${GD32H77X_PROJECT_DIR}/project.config")
    else()
        unset(GD32H77X_PROJECT_CONFIG)
    endif()
endif()
if(DEFINED GD32H77X_PROJECT_CONFIG AND NOT EXISTS "${GD32H77X_PROJECT_CONFIG}")
    message(FATAL_ERROR "Missing GD32H77X project config: ${GD32H77X_PROJECT_CONFIG}")
endif()
file(GLOB GD32H77X_CONFIG_INPUTS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/gd32h77x_os/chips/*/*.config")
set(GD32H77X_PROJECT_CONFIG_ARGS)
if(DEFINED GD32H77X_PROJECT_CONFIG)
    list(APPEND GD32H77X_PROJECT_CONFIG_ARGS
        --project-config "${GD32H77X_PROJECT_CONFIG}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${GD32H77X_PROJECT_CONFIG}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${GD32H77X_CONFIG_SCRIPT}" "${CMAKE_CURRENT_SOURCE_DIR}/Kconfig"
    "${CMAKE_CURRENT_SOURCE_DIR}/at_routes.py"
    ${GD32H77X_CONFIG_INPUTS})
execute_process(
    COMMAND "${GD32H77X_PYTHON}" "${GD32H77X_CONFIG_SCRIPT}"
            --platform-root "${CMAKE_CURRENT_SOURCE_DIR}"
            --chip "${PLATFORM_CHIP}" --board "${PLATFORM_BOARD}"
            ${GD32H77X_PROJECT_CONFIG_ARGS}
            --out-dir "${GD32H77X_CONFIG_DIR}"
    RESULT_VARIABLE GD32H77X_CONFIG_RESULT
    OUTPUT_VARIABLE GD32H77X_CONFIG_OUTPUT
    ERROR_VARIABLE GD32H77X_CONFIG_ERROR)
if(NOT GD32H77X_CONFIG_RESULT EQUAL 0)
    message(FATAL_ERROR "GD32H77X platform configuration failed:
${GD32H77X_CONFIG_OUTPUT}${GD32H77X_CONFIG_ERROR}")
endif()
include("${GD32H77X_CONFIG_CMAKE}")

execute_process(
    COMMAND "${GD32H77X_PYTHON}" "${GD32H77X_LAYOUT_RESOLVER}"
            --build-params "${BUILD_PARAM_PATH}" --out-dir "${GD32H77X_GENERATED_DIR}"
    RESULT_VARIABLE GD32H77X_LAYOUT_RESULT
    OUTPUT_VARIABLE GD32H77X_LAYOUT_OUTPUT
    ERROR_VARIABLE GD32H77X_LAYOUT_ERROR)
if(NOT GD32H77X_LAYOUT_RESULT EQUAL 0)
    message(FATAL_ERROR "GD32H77X flash layout resolution failed:\n${GD32H77X_LAYOUT_OUTPUT}${GD32H77X_LAYOUT_ERROR}")
endif()
if(GD32H77X_OTA_LINK_SLOT STREQUAL "B")
    set(GD32H77X_MEMORY_INCLUDE "${GD32H77X_GENERATED_DIR}/gd32h77x_memory_slot_b.ldinc")
    set(GD32H77X_LINKER_MEMORY_INCLUDE "gd32h77x_memory_slot_b.ldinc")
else()
    set(GD32H77X_MEMORY_INCLUDE "${GD32H77X_GENERATED_DIR}/gd32h77x_memory.ldinc")
    set(GD32H77X_LINKER_MEMORY_INCLUDE "gd32h77x_memory.ldinc")
endif()
set(GD32H77X_LAYOUT_HEADER "${GD32H77X_GENERATED_DIR}/include/gd32h77x_memory_layout.h")
set(GD32H77X_LAYOUT_SOURCE "${GD32H77X_GENERATED_DIR}/gd32h77x_memory_layout.c")
set(GD32H77X_RESOLVED_LAYOUT "${GD32H77X_GENERATED_DIR}/resolved_layout.json")
# The board partition table is the single source of truth for code placement.
# A declared ecnvm_code partition makes the resolver emit an executable ECNVM
# linker region; no separate platform feature switch is needed.
file(READ "${GD32H77X_RESOLVED_LAYOUT}" GD32H77X_RESOLVED_LAYOUT_JSON)
string(JSON GD32H77X_ECNVM_LAYOUT_TYPE
    ERROR_VARIABLE GD32H77X_ECNVM_LAYOUT_ERROR
    TYPE "${GD32H77X_RESOLVED_LAYOUT_JSON}" layout partitions ecnvm_code)
if(GD32H77X_ECNVM_LAYOUT_ERROR)
    set(GD32H77X_ECNVM_LAYOUT_ENABLED FALSE)
elseif(GD32H77X_ECNVM_LAYOUT_TYPE STREQUAL "OBJECT")
    set(GD32H77X_ECNVM_LAYOUT_ENABLED TRUE)
else()
    message(FATAL_ERROR "resolved layout ecnvm_code entry is not an object")
endif()
string(JSON GD32H77X_ECNVM_STAGING_LAYOUT_TYPE
    ERROR_VARIABLE GD32H77X_ECNVM_STAGING_LAYOUT_ERROR
    TYPE "${GD32H77X_RESOLVED_LAYOUT_JSON}" layout partitions ecnvm_staging)
if(GD32H77X_ECNVM_STAGING_LAYOUT_ERROR)
    set(GD32H77X_UPGRADE_ENABLED FALSE)
elseif(GD32H77X_ECNVM_STAGING_LAYOUT_TYPE STREQUAL "OBJECT")
    set(GD32H77X_UPGRADE_ENABLED TRUE)
else()
    message(FATAL_ERROR "resolved layout ecnvm_staging entry is not an object")
endif()
if(GD32H77X_UPGRADE_ENABLED)
    add_compile_definitions(GD32H77X_UPGRADE_ENABLED=1)
endif()

if(GD32H77X_ECNVM_LAYOUT_ENABLED)
    # Move the application instruction stream and read-only data into
    # executable ECNVM. The vector location is selected separately below.
    set(CNVM_TEXT_INPUTS "")
    set(ECNVM_OUTPUT_SECTIONS ".ecnvm_text : { *(.text*) *(.rodata*) } > ECNVM\n    ASSERT(SIZEOF(.ecnvm_text) > 0, \"ECNVM linker region declared but ECNVM text is empty\")")
else()
    set(CNVM_TEXT_INPUTS "*(.text*) *(.rodata*)")
    set(ECNVM_OUTPUT_SECTIONS "")
endif()
# Boot layout is data-driven: layout.json selects the vector partition. Direct
# boot uses one APP_FLASH image spanning BOOT + CNVM; boot-table layouts keep
# the legacy 8-byte table and place vectors in CNVM.
set(APP_FLASH_REGION CNVM)
set(APP_FLASH_MEMORY "")
set(BOOTLOADER_SECTION ".bootloader : { KEEP(*(.bootloader.text)) KEEP(*(.bootloader.rodata)) } > BOOT")
set(BOOT_TABLE_SECTION ".boot_table : { KEEP(*(.boot_table)) } > BOOT")
set(BOOT_TABLE_ASSERT "ASSERT(SIZEOF(.boot_table) == 8, \"boot table must contain SP and reset entry\")")
if(GD32H77X_DIRECT_BOOT)
    set(APP_FLASH_REGION APP_FLASH)
    set(BOOTLOADER_SECTION "/DISCARD/ : { *(.bootloader.text) *(.bootloader.rodata) }")
    if(GD32H77X_SINGLE_IMAGE)
        set(APP_FLASH_MEMORY "")
    else()
        set(APP_FLASH_MEMORY "MEMORY { APP_FLASH (rx) : ORIGIN = ORIGIN(BOOT), LENGTH = LENGTH(BOOT) + LENGTH(CNVM) }")
    endif()
    set(BOOT_TABLE_SECTION "/DISCARD/ : { *(.boot_table) }")
    set(BOOT_TABLE_ASSERT "")
endif()
set(LINKER "${GD32H77X_GENERATED_DIR}/gd32h77x_linker.ld")
configure_file("${LINKER_TEMPLATE}" "${LINKER}" @ONLY)
set(GD32H77X_LAYOUT_DEPENDENCIES "${GD32H77X_LAYOUT_RESOLVER}"
    "${GD32H77X_DEFAULT_PARTITIONS}" "${GD32H77X_DEFAULT_DEVICES}"
    "${GD32H77X_GEOMETRIES}" "${GD32H77X_PLATFORM_CHIPS}" "${LINKER_TEMPLATE}"
    "${BUILD_PARAM_PATH}/build_param.json" "${GD32H77X_PROJECT_CONTEXT}")
if(EXISTS "${GD32H77X_BOARD_PARTITIONS}")
    list(APPEND GD32H77X_LAYOUT_DEPENDENCIES "${GD32H77X_BOARD_PARTITIONS}")
endif()
if(EXISTS "${GD32H77X_BOARD_DEVICES}")
    list(APPEND GD32H77X_LAYOUT_DEPENDENCIES "${GD32H77X_BOARD_DEVICES}")
endif()
if(EXISTS "${GD32H77X_BOARD_LAYOUT}")
    list(APPEND GD32H77X_LAYOUT_DEPENDENCIES "${GD32H77X_BOARD_LAYOUT}")
endif()
if(EXISTS "${GD32H77X_CHIP_LAYOUT}")
    list(APPEND GD32H77X_LAYOUT_DEPENDENCIES "${GD32H77X_CHIP_LAYOUT}")
endif()
set(GD32H77X_MEMORY_INCLUDE_A "${GD32H77X_GENERATED_DIR}/gd32h77x_memory.ldinc")
set(GD32H77X_MEMORY_INCLUDE_B "${GD32H77X_GENERATED_DIR}/gd32h77x_memory_slot_b.ldinc")
add_custom_command(
    OUTPUT "${GD32H77X_MEMORY_INCLUDE_A}" "${GD32H77X_MEMORY_INCLUDE_B}"
           "${GD32H77X_LAYOUT_HEADER}" "${GD32H77X_LAYOUT_SOURCE}"
           "${GD32H77X_RESOLVED_LAYOUT}"
    COMMAND "${GD32H77X_PYTHON}" "${GD32H77X_LAYOUT_RESOLVER}"
            --build-params "${BUILD_PARAM_PATH}" --out-dir "${GD32H77X_GENERATED_DIR}"
    DEPENDS ${GD32H77X_LAYOUT_DEPENDENCIES}
    COMMENT "Regenerating resolved GD32H77X memory layout"
    VERBATIM)

set(GD32H77X_OS_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/gd32h77x_os")
set(GD32H77X_GD_ROOT "${GD32H77X_OS_ROOT}/gd32")
set(GD32H77X_COMPONENTS_ROOT "${GD32H77X_OS_ROOT}/components")

# Platform-generated headers are shared by every component. Device selection is
# a platform build input, not a per-component option.
include_directories(
    "${GD32H77X_CONFIG_DIR}/include"
    "${GD32H77X_GENERATED_DIR}/include")
add_compile_definitions(
    ${GD32H77X_DEVICE_DEFINE}
    USE_STDPERIPH_DRIVER
    HXTAL_VALUE=25000000U)
if(GD32H77X_PMU_DEFINE)
    add_compile_definitions(${GD32H77X_PMU_DEFINE})
endif()

# Vendor SDK support is a normal dependency directory. Components are discovered
# by their own CMakeLists; the components root intentionally has no build file.
add_subdirectory("${GD32H77X_GD_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/gd32")
file(GLOB GD32H77X_COMPONENT_CMAKELISTS CONFIGURE_DEPENDS
    "${GD32H77X_COMPONENTS_ROOT}/*/CMakeLists.txt")
list(SORT GD32H77X_COMPONENT_CMAKELISTS)
foreach(component_cmakelists IN LISTS GD32H77X_COMPONENT_CMAKELISTS)
    get_filename_component(component_dir "${component_cmakelists}" DIRECTORY)
    get_filename_component(component_name "${component_dir}" NAME)
    add_subdirectory("${component_dir}" "${CMAKE_CURRENT_BINARY_DIR}/components/${component_name}")
endforeach()

set(GD32H77X_PROJECT_SOURCES)
set(GD32H77X_PROJECT_INCLUDE_DIRS)
set(GD32H77X_PROJECT_LIBRARIES)
set(GD32H77X_PROJECT_LINK_TARGETS)
set(GD32H77X_PROJECT_REQUIRED_SYMBOLS)
set(GD32H77X_PROJECT_COMPILE_DEFINITIONS)
include("${GD32H77X_PROJECT_DIR}/project.cmake")
if(NOT GD32H77X_PROJECT_SOURCES)
    message(FATAL_ERROR "GD32H77X project did not declare GD32H77X_PROJECT_SOURCES: ${GD32H77X_PROJECT_DIR}")
endif()

add_executable(firmware
    ${GD32H77X_PROJECT_SOURCES}
    "${GD32H77X_LAYOUT_SOURCE}")
target_include_directories(firmware PRIVATE
    "${GD32H77X_CONFIG_DIR}/include"
    "${GD32H77X_GENERATED_DIR}/include")
if(GD32H77X_PROJECT_INCLUDE_DIRS)
    target_include_directories(firmware PRIVATE ${GD32H77X_PROJECT_INCLUDE_DIRS})
endif()
if(GD32H77X_OTA_LINK_SLOT STREQUAL "B")
    target_compile_definitions(firmware PRIVATE GD32H77X_OTA_LINK_SLOT_ID=1)
else()
    target_compile_definitions(firmware PRIVATE GD32H77X_OTA_LINK_SLOT_ID=0)
endif()
if(GD32H77X_PROJECT_COMPILE_DEFINITIONS)
    target_compile_definitions(firmware PRIVATE ${GD32H77X_PROJECT_COMPILE_DEFINITIONS})
endif()
target_compile_options(firmware PRIVATE -Wall -Wextra -Werror=implicit-function-declaration)
target_link_libraries(firmware PRIVATE
    ${GD32H77X_PROJECT_LINK_TARGETS}
    -Wl,--start-group
    gd32h77x_startup
    gd32h77x_runtime
    gd32h77x_console
    gd32h77x_drivers
    gd32h77x_at
    gd32h77x_option_bytes
    gd32h77x_upgrade
    ${GD32H77X_PROJECT_LIBRARIES}
    m c gcc
    -Wl,--end-group)
target_link_options(firmware PRIVATE "-T${LINKER}" "-L${GD32H77X_GENERATED_DIR}" -Wl,--gc-sections
    "-Wl,-Map=${CMAKE_CURRENT_BINARY_DIR}/firmware.map" --specs=nosys.specs)
foreach(symbol IN LISTS GD32H77X_PROJECT_REQUIRED_SYMBOLS)
    target_link_options(firmware PRIVATE "-Wl,--require-defined=${symbol}")
endforeach()
set_target_properties(firmware PROPERTIES SUFFIX .elf LINK_DEPENDS
    "${LINKER};${LINKER_TEMPLATE};${GD32H77X_MEMORY_INCLUDE};${GD32H77X_LAYOUT_HEADER};${GD32H77X_LAYOUT_SOURCE};${GD32H77X_RESOLVED_LAYOUT};${GD32H77X_CONFIG_HEADER}")
add_custom_target(gd32h77x_layout DEPENDS
    "${GD32H77X_MEMORY_INCLUDE_A}" "${GD32H77X_MEMORY_INCLUDE_B}"
    "${GD32H77X_LAYOUT_HEADER}" "${GD32H77X_LAYOUT_SOURCE}" "${GD32H77X_RESOLVED_LAYOUT}")
add_dependencies(firmware gd32h77x_layout)
if(GD32H77X_ECNVM_LAYOUT_ENABLED)
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/ecnvm_code.bin"
        COMMAND "${CMAKE_OBJCOPY}" -O binary --gap-fill 0xff
                --only-section=.ecnvm_text "$<TARGET_FILE:firmware>"
                "${CMAKE_CURRENT_BINARY_DIR}/ecnvm_code.bin"
        DEPENDS firmware
        COMMENT "Creating separate GD32H77X ECNVM executable payload"
        VERBATIM)
    add_custom_target(ecnvm_code_image ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/ecnvm_code.bin")
    set(GD32H77X_CNVM_OBJCOPY_ARGS --remove-section=.ecnvm_text)
else()
    set(GD32H77X_CNVM_OBJCOPY_ARGS)
endif()
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/firmware.bin"
    COMMAND "${CMAKE_OBJCOPY}" -O binary --gap-fill 0xff ${GD32H77X_CNVM_OBJCOPY_ARGS} "$<TARGET_FILE:firmware>"
            "${CMAKE_CURRENT_BINARY_DIR}/firmware.bin"
    DEPENDS firmware
    COMMENT "Creating complete GD32H77X flash image"
    VERBATIM
)
add_custom_target(firmware_image ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/firmware.bin")
add_custom_command(TARGET firmware POST_BUILD
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/firmware.map"
    COMMAND "${CMAKE_SIZE}" "$<TARGET_FILE:firmware>"
    COMMAND "${CMAKE_COMMAND}" -E echo "Firmware linked with selected GD32H77X flash layout"
    VERBATIM
)

if(PLATFORM_BOARD STREQUAL "GD32H77EI_DESK_BUDDY" OR
        PLATFORM_BOARD STREQUAL "GD32H779I_DESK_BUDDY")
    set(GD32H77X_HEX_SECTIONS)
    if(PLATFORM_BOARD STREQUAL "GD32H779I_DESK_BUDDY")
        # Preserve the H779I first-stage boot sector when flashing this HEX.
        set(GD32H77X_HEX_SECTIONS --remove-section=.boot_table)
    endif()
    add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/Watch_RTOS.hex"
        COMMAND "${CMAKE_OBJCOPY}" -O ihex ${GD32H77X_HEX_SECTIONS} "$<TARGET_FILE:firmware>"
                "${CMAKE_CURRENT_BINARY_DIR}/Watch_RTOS.hex"
        DEPENDS firmware
        COMMENT "Creating GD-Link Intel HEX image"
        VERBATIM)
    add_custom_target(watch_rtos_hex ALL DEPENDS "${CMAKE_CURRENT_BINARY_DIR}/Watch_RTOS.hex")
endif()
