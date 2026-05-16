cmake_minimum_required(VERSION 3.13...3.23)

include(pico_sdk_import.cmake)

project(RP2040_GB C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

option(PICO_GB_USE_ST7789 "Build for ST7789 240x240 SPI display" OFF)
option(PICO_GB_ST7789_USE_CS "Drive ST7789 chip select on GP21" OFF)
option(PICO_GB_DIAGNOSTIC_BOOT "Build a minimal diagnostic firmware" OFF)
option(PICO_GB_ENABLE_LOCAL_STORAGE "Enable flash-backed ROM storage and USB disk mode" OFF)
option(PICO_GB_ENABLE_USB_DISK_MODE "Enable USB disk mode using the existing storage backend" OFF)
option(PICO_GB_DISABLE_OVERCLOCK "Skip the 266MHz overclock in main firmware" OFF)
option(PICO_GB_DISABLE_AUDIO "Skip audio bring-up in main firmware" OFF)
option(PICO_GB_STOP_AFTER_SELECTOR "Stop after the ROM selector in main firmware" OFF)

if(PICO_GB_ENABLE_LOCAL_STORAGE)
        set(PICO_FLASH_SIZE_BYTES 4194304 CACHE STRING "Flash size in bytes for Pico-GB local-storage builds" FORCE)
endif()

if(PICO_GB_ENABLE_LOCAL_STORAGE OR PICO_GB_ENABLE_USB_DISK_MODE)
        set(PICO_GB_ENABLE_USB_DISK_MODE_STACK ON)
else()
        set(PICO_GB_ENABLE_USB_DISK_MODE_STACK OFF)
endif()

pico_sdk_init()

add_subdirectory(ext/FatFs_SPI build)

set(RP2040_GB_LCD_SOURCE src/mk_ili9225.c)
set(RP2040_GB_LCD_DEFINES)
set(RP2040_GB_MAIN_SOURCE src/main.c)

if(PICO_GB_USE_ST7789)
    set(RP2040_GB_LCD_SOURCE src/mk_st7789.c)
    list(APPEND RP2040_GB_LCD_DEFINES PICO_GB_LCD_ST7789=1)
        if(PICO_GB_ST7789_USE_CS)
                list(APPEND RP2040_GB_LCD_DEFINES PICO_GB_ST7789_USE_CS=1)
        endif()
endif()

if(PICO_GB_DIAGNOSTIC_BOOT)
    set(RP2040_GB_MAIN_SOURCE src/diag_boot.c)
endif()

add_executable(RP2040_GB
        ${RP2040_GB_MAIN_SOURCE}
        ${RP2040_GB_LCD_SOURCE}
        src/pico_boy_splash.c
        ext/minigb_apu/minigb_apu.c
        ext/i2s/i2s.c
)

if(PICO_GB_ENABLE_LOCAL_STORAGE)
    add_executable(RP2040_GB_storage_tool
        src/storage_tool.c
                src/storage_tool_hw_config_stubs.c
        ${RP2040_GB_LCD_SOURCE}
        src/storage.c
        src/storage_flash.c
        src/usb_descriptors.c
        src/usb_msc_disk_mode.c)
endif()

if(PICO_GB_ENABLE_LOCAL_STORAGE)
    target_sources(RP2040_GB PRIVATE
        src/storage.c
                src/storage_flash.c)
endif()

if(PICO_GB_ENABLE_USB_DISK_MODE_STACK)
        target_sources(RP2040_GB PRIVATE
                src/usb_descriptors.c
                src/usb_msc_disk_mode.c)
endif()

pico_generate_pio_header(RP2040_GB ${CMAKE_CURRENT_LIST_DIR}/ext/i2s/audio_i2s.pio)

target_include_directories(RP2040_GB BEFORE PRIVATE diag_include)

target_include_directories(RP2040_GB PRIVATE inc ext/minigb_apu ext/i2s)

if(PICO_GB_ENABLE_LOCAL_STORAGE)
        target_include_directories(RP2040_GB_storage_tool BEFORE PRIVATE diag_include)
        target_include_directories(RP2040_GB_storage_tool PRIVATE inc)
endif()

target_link_libraries(RP2040_GB
        FatFs_SPI
        pico_stdlib pico_stdio pico_bootrom pico_multicore pico_stdio  pico_multicore
        hardware_clocks hardware_pio hardware_vreg hardware_pio
        hardware_sync hardware_pll hardware_spi hardware_irq hardware_dma
        pico_binary_info)

if(PICO_GB_ENABLE_USB_DISK_MODE_STACK)
    target_link_libraries(RP2040_GB tinyusb_device tinyusb_board)
endif()

if(PICO_GB_ENABLE_LOCAL_STORAGE)
        target_link_libraries(RP2040_GB_storage_tool
                FatFs_SPI
                pico_stdlib pico_bootrom
                hardware_clocks hardware_spi hardware_sync
                tinyusb_device tinyusb_board)
endif()

target_compile_definitions(RP2040_GB PRIVATE
        ${RP2040_GB_LCD_DEFINES}
        $<$<BOOL:${PICO_GB_ENABLE_LOCAL_STORAGE}>:PICO_GB_ENABLE_LOCAL_STORAGE=1>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE}>:PICO_GB_ENABLE_USB_DISK_MODE=1>
        $<$<BOOL:${PICO_GB_ENABLE_LOCAL_STORAGE}>:PICO_FLASH_SIZE_BYTES=4194304>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:CFG_TUD_ENABLED=1>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:CFG_TUD_CDC=1>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:CFG_TUD_CDC_RX_BUFSIZE=64>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:CFG_TUD_CDC_TX_BUFSIZE=64>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:CFG_TUD_CDC_EP_BUFSIZE=64>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:CFG_TUD_MSC=1>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:CFG_TUD_MSC_EP_BUFSIZE=512>
        $<$<BOOL:${PICO_GB_DISABLE_OVERCLOCK}>:PICO_GB_DISABLE_OVERCLOCK=1>
        $<$<BOOL:${PICO_GB_DISABLE_AUDIO}>:PICO_GB_DISABLE_AUDIO=1>
        $<$<BOOL:${PICO_GB_STOP_AFTER_SELECTOR}>:PICO_GB_STOP_AFTER_SELECTOR=1>
        PARAM_ASSERTIONS_DISABLE_ALL=1
        PICO_ENTER_USB_BOOT_ON_EXIT=1
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:PICO_STDIO_USB_ENABLE_IRQ_BACKGROUND_TASK=1>
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:PICO_STDIO_USB_ENABLE_TINYUSB_INIT=1>
        PICO_STDIO_USB_ENABLE_RESET_VIA_VENDOR_INTERFACE=0
        PICO_STDIO_USB_RESET_INTERFACE_SUPPORT_MS_OS_20_DESCRIPTOR=0
        $<$<BOOL:${PICO_GB_ENABLE_USB_DISK_MODE_STACK}>:PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0>
        PICO_STDIO_ENABLE_CRLF_SUPPORT=0
        PICO_STDIO_DEFAULT_CRLF=0
        PICO_PRINTF_SUPPORT_FLOAT=0
        PICO_PRINTF_SUPPORT_EXPONENTIAL=0
        PICO_PRINTF_SUPPORT_LONG_LONG=1
        PICO_PRINTF_SUPPORT_PTRDIFF_T=0)

if(PICO_GB_ENABLE_LOCAL_STORAGE)
        target_compile_definitions(RP2040_GB_storage_tool PRIVATE
                ${RP2040_GB_LCD_DEFINES}
                PICO_GB_ENABLE_LOCAL_STORAGE=1
                PICO_GB_STORAGE_UTILITY=1
                PICO_FLASH_SIZE_BYTES=4194304
                CFG_TUD_ENABLED=1
                CFG_TUD_CDC=1
                CFG_TUD_CDC_RX_BUFSIZE=64
                CFG_TUD_CDC_TX_BUFSIZE=64
                CFG_TUD_CDC_EP_BUFSIZE=64
                CFG_TUD_MSC=1
                CFG_TUD_MSC_EP_BUFSIZE=512
                PARAM_ASSERTIONS_DISABLE_ALL=1
                PICO_STDIO_USB_ENABLE_RESET_VIA_VENDOR_INTERFACE=0
                PICO_STDIO_USB_RESET_INTERFACE_SUPPORT_MS_OS_20_DESCRIPTOR=0
                PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0
                PICO_STDIO_ENABLE_CRLF_SUPPORT=0
                PICO_STDIO_DEFAULT_CRLF=0
                PICO_PRINTF_SUPPORT_FLOAT=0
                PICO_PRINTF_SUPPORT_EXPONENTIAL=0
                PICO_PRINTF_SUPPORT_LONG_LONG=1
                PICO_PRINTF_SUPPORT_PTRDIFF_T=0)
endif()

function(pico_add_verbose_dis_output TARGET)
	add_custom_command(TARGET ${TARGET} POST_BUILD
		COMMAND ${CMAKE_OBJDUMP} -h $<TARGET_FILE:${TARGET}> >$<IF:$<BOOL:$<TARGET_PROPERTY:${TARGET},OUTPUT_NAME>>,$<TARGET_PROPERTY:${TARGET},OUTPUT_NAME>,$<TARGET_PROPERTY:${TARGET},NAME>>.dis
		COMMAND ${CMAKE_OBJDUMP} -drwCSl $<TARGET_FILE:${TARGET}> >>$<IF:$<BOOL:$<TARGET_PROPERTY:${TARGET},OUTPUT_NAME>>,$<TARGET_PROPERTY:${TARGET},OUTPUT_NAME>,$<TARGET_PROPERTY:${TARGET},NAME>>.dis
		)
endfunction()

pico_set_binary_type(RP2040_GB default)
#pico_set_binary_type(RP2040_GB copy_to_ram)
pico_enable_stdio_usb(RP2040_GB 1)
pico_enable_stdio_uart(RP2040_GB 0)
pico_add_verbose_dis_output(RP2040_GB)
pico_add_bin_output(RP2040_GB)
pico_add_uf2_output(RP2040_GB)

if(PICO_GB_ENABLE_LOCAL_STORAGE)
        pico_set_binary_type(RP2040_GB_storage_tool copy_to_ram)
        pico_enable_stdio_usb(RP2040_GB_storage_tool 0)
        pico_enable_stdio_uart(RP2040_GB_storage_tool 0)
        pico_add_verbose_dis_output(RP2040_GB_storage_tool)
        pico_add_bin_output(RP2040_GB_storage_tool)
        pico_add_uf2_output(RP2040_GB_storage_tool)
endif()
add_compile_options(-specs=nano.specs)
add_link_options(-specs=nano.specs)
