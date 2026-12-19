cmake_minimum_required(VERSION 3.16)
project(apple_emulator LANGUAGES C)

if(NOT CMAKE_SYSTEM_NAME STREQUAL "Linux")
    message(FATAL_ERROR "The SDL emulator build currently supports Linux only.")
endif()

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
add_compile_definitions(UNIX USE_LOCAL_TYPES)

find_package(SDL2 CONFIG QUIET)
if(TARGET SDL2::SDL2)
    set(sdl_target SDL2::SDL2)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SDL2 REQUIRED IMPORTED_TARGET sdl2)
    set(sdl_target PkgConfig::SDL2)
endif()

include(sdl_library/sdl_library.cmake)
add_library(sdl_wrapper STATIC ${SOURCE_FILES_SDL_LIBRARY})
target_include_directories(sdl_wrapper
    PUBLIC ${SDL_LIBRARY_INCLUDE_PATH} platform/sdl
    PRIVATE system
)
target_compile_definitions(sdl_wrapper PUBLIC WMB_SDL_PIXEL_BITS=32)
target_link_libraries(sdl_wrapper PUBLIC ${sdl_target})

add_library(apple_sdl_platform STATIC platform/sdl/emulator_platform.c)
target_include_directories(apple_sdl_platform PUBLIC core/source system)
target_link_libraries(apple_sdl_platform PRIVATE sdl_wrapper)

set(images_dir "${CMAKE_CURRENT_BINARY_DIR}/images")
set(image_assets
    rom/APPLE2E.ROM
    fw/clock_driver/clock_src.asm
    fw/hdd_driver/hdd_src_dma.asm
    fw/mouse_driver/mouse_src.asm
    fw/mouse_driver/mouse_src_spi.asm
    fw/printer_driver/printer_src.asm
    fw/serial_driver/serial_src.asm
)

function(stage_images directory)
    foreach(asset IN LISTS image_assets)
        configure_file("core/images/${asset}" "${directory}/${asset}" COPYONLY)
    endforeach()
    file(MAKE_DIRECTORY "${directory}/disks" "${directory}/inbox" "${directory}/hdd" "${directory}/printer")
endfunction()

stage_images("${images_dir}")

add_library(apple_core STATIC
    core/source/apl_emulator.c
    core/source/extension.c
    core/source/socket_dma.c
    core/emulator_core/board.c
    core/emulator_core/clock_card.c
    core/emulator_core/cpu.c
    core/emulator_core/debug.c
    core/emulator_core/disc_drive.c
    core/emulator_core/hard_drive.c
    core/emulator_core/io_addr.c
    core/emulator_core/keyboard.c
    core/emulator_core/led_frame.c
    core/emulator_core/mouse.c
    core/emulator_core/mouse_spi.c
    core/emulator_core/paddles.c
    core/emulator_core/printer.c
    core/emulator_core/ram_ctrl.c
    core/emulator_core/serial.c
    core/emulator_core/sw_switch.c
    core/emulator_core/video.c
    core/debugger/cmd_brkpoint.c
    core/debugger/cmd_default.c
    core/debugger/commands.c
    core/xa_embedded/asm_embedded.c
    core/xa_embedded/xa.c
    core/xa_embedded/xaa.c
    core/xa_embedded/xacharset.c
    core/xa_embedded/xal.c
    core/xa_embedded/xao.c
    core/xa_embedded/xap.c
    core/xa_embedded/xar.c
    core/xa_embedded/xar2.c
    core/xa_embedded/xat.c
    core/xa_embedded/xau.c
    system/socket_library_linux.c
    system/system_timer.c
)
target_include_directories(apple_core
    PUBLIC core/source core/emulator_core core/debugger system
    PRIVATE core/xa_embedded
)
target_compile_definitions(apple_core
    PUBLIC _USE_SCREEN_WIDTH=1280 _USE_SCREEN_HEIGHT=800
    PRIVATE TIMA_LINUX _FILE_OFFSET_BITS=64 APPLE_IMAGE_DIR="${images_dir}"
)
target_link_libraries(apple_core PRIVATE apple_sdl_platform)

add_executable(apple_emulator core/source/main.c)
target_link_libraries(apple_emulator PRIVATE apple_core)

include(CTest)
if(BUILD_TESTING)
    set(test_images_dir "${CMAKE_CURRENT_BINARY_DIR}/test-images")
    stage_images("${test_images_dir}")
    add_executable(linux_sdl_smoke tests/linux_sdl_smoke.c)
    target_link_libraries(linux_sdl_smoke PRIVATE apple_core sdl_wrapper)
    add_test(NAME linux_sdl_smoke COMMAND linux_sdl_smoke "${test_images_dir}")
    set_tests_properties(linux_sdl_smoke PROPERTIES
        ENVIRONMENT "SDL_VIDEODRIVER=dummy"
        FAIL_REGULAR_EXPRESSION "Syntax error;Label already defined error"
        TIMEOUT 10
    )

    add_executable(floppy_write_test tests/floppy_write_test.c)
    target_link_libraries(floppy_write_test PRIVATE apple_core)
    add_test(NAME floppy_write_test COMMAND floppy_write_test "${test_images_dir}/fw")
    set_tests_properties(floppy_write_test PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 10)

    add_executable(debugger_test tests/debugger_test.c)
    target_link_libraries(debugger_test PRIVATE apple_core)
    add_test(NAME debugger_test COMMAND debugger_test)
    set_tests_properties(debugger_test PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 10)

    find_package(Threads REQUIRED)
    add_executable(socket_tx_test
        tests/socket_tx_test.c
        system/buffer.c
        system/comm_host_interface.c
        system/console_local_linux.c
        system/t_threads_linux.c
    )
    target_link_libraries(socket_tx_test PRIVATE apple_core Threads::Threads)
    target_link_options(socket_tx_test PRIVATE -Wl,--wrap=socket_listen_port -Wl,--wrap=socket_try_write)
    add_test(NAME socket_tx_test COMMAND socket_tx_test)
    set_tests_properties(socket_tx_test PROPERTIES TIMEOUT 10)
endif()
