cmake_minimum_required(VERSION 3.13)

set(PICO_BOARD pico2 CACHE STRING "Target board")
set(PICO_SDK_PATH "G:/agent_test_project/rpi_pico/pico-sdk" CACHE PATH "Path to the Pico SDK")
set(USB_HID_BOOT_DIR "G:/agent_test_project/rpi_pico/shared/usb_hid_boot" CACHE PATH "Path to shared USB HID boot support")

include(${PICO_SDK_PATH}/external/pico_sdk_import.cmake)

project(rp2350_swd_bench C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
option(SWD_DEBUG_MARKER "Drive IO16 high around request+turnaround+ACK for LA debug" OFF)
option(SWD_READ_TXN_5CYC "Use 5-cycle SWD read transaction PIO program" OFF)

pico_sdk_init()

add_executable(rp2350_swd_bench
    src/main.c
    src/swd_host.c
    src/swd_memap.c
    src/stm32h750_target.c
    src/stm32l452_target.c
    ${USB_HID_BOOT_DIR}/usb_hid_boot.c
    ${USB_HID_BOOT_DIR}/usb_descriptors.c
)

pico_generate_pio_header(rp2350_swd_bench ${CMAKE_CURRENT_LIST_DIR}/pio/swd_pio.pio)

target_include_directories(rp2350_swd_bench PRIVATE
    ${CMAKE_CURRENT_LIST_DIR}/src
    ${USB_HID_BOOT_DIR}
)

target_link_libraries(rp2350_swd_bench
    pico_stdlib
    pico_unique_id
    hardware_clocks
    hardware_dma
    hardware_pio
)

target_compile_definitions(rp2350_swd_bench PRIVATE
    PICO_STDIO_USB_USE_DEFAULT_DESCRIPTORS=0
    CFG_TUD_HID=1
    CFG_TUD_HID_EP_BUFSIZE=64
    USB_HID_BOOT_PID=0x4004
    USB_HID_BOOT_PRODUCT="RP2350 SWD Benchmark"
)

if(SWD_DEBUG_MARKER)
    target_compile_definitions(rp2350_swd_bench PRIVATE SWD_DEBUG_MARKER=1)
else()
    target_compile_definitions(rp2350_swd_bench PRIVATE SWD_DEBUG_MARKER=0)
endif()

if(SWD_READ_TXN_5CYC)
    target_compile_definitions(rp2350_swd_bench PRIVATE SWD_READ_TXN_5CYC=1)
else()
    target_compile_definitions(rp2350_swd_bench PRIVATE SWD_READ_TXN_5CYC=0)
endif()

pico_enable_stdio_usb(rp2350_swd_bench 1)
pico_enable_stdio_uart(rp2350_swd_bench 0)

pico_add_extra_outputs(rp2350_swd_bench)
