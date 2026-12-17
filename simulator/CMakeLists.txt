# DeckPult simulator: the firmware UI (firmware/src/ui) on the desktop, plus the C++ tests (CTest).
cmake_minimum_required(VERSION 3.20)
project(deckpult_simulator C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

# Same LVGL version as firmware/platformio.ini (lib_deps lvgl/lvgl@...). Change both together.
set(DECKPULT_LVGL_VERSION 9.6.1)
set(DECKPULT_LVGL_SHA256 5ceff62b9d773b9c7b6e4f5ff062433c38283a5cc902ebff31dcc8ff19d9d7b8)
set(DECKPULT_JSON_VERSION 3.12.0)
set(DECKPULT_JSON_SHA256 42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa)

option(DECKPULT_SIM_SDL "Build the SDL window mode (needs SDL2 or sdl2-compat). Headless --screenshot works without it." ON)
option(DECKPULT_SANITIZE "Build the protocol fixture test with AddressSanitizer + UBSan" ON)

get_filename_component(REPO_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# Fail early if the firmware pins a different LVGL.
file(STRINGS "${REPO_DIR}/firmware/platformio.ini" PIO_LVGL REGEX "lvgl/lvgl@")
if(NOT PIO_LVGL MATCHES "lvgl/lvgl@${DECKPULT_LVGL_VERSION}$")
    message(FATAL_ERROR "LVGL ${DECKPULT_LVGL_VERSION} here, but firmware/platformio.ini has: ${PIO_LVGL}")
endif()
set(FIRMWARE_SRC "${REPO_DIR}/firmware/src")

include(FetchContent)
# SOURCE_SUBDIR points nowhere so FetchContent only downloads; the targets below are defined here.
FetchContent_Declare(lvgl
    URL https://github.com/lvgl/lvgl/archive/refs/tags/v${DECKPULT_LVGL_VERSION}.tar.gz
    URL_HASH SHA256=${DECKPULT_LVGL_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _not_a_cmake_project)
FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v${DECKPULT_JSON_VERSION}/json.tar.xz
    URL_HASH SHA256=${DECKPULT_JSON_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _not_a_cmake_project)
FetchContent_MakeAvailable(lvgl nlohmann_json)

# --- LVGL, built with the firmware's lv_conf.h --------------------------------------------------------------------
file(GLOB_RECURSE LVGL_SOURCES CONFIGURE_DEPENDS "${lvgl_SOURCE_DIR}/src/*.c")
add_library(lvgl STATIC ${LVGL_SOURCES})
target_include_directories(lvgl SYSTEM PUBLIC
    "${lvgl_SOURCE_DIR}" "${lvgl_SOURCE_DIR}/include" "${lvgl_SOURCE_DIR}/include/lvgl" "${REPO_DIR}/firmware/include")
target_compile_definitions(lvgl PUBLIC LV_CONF_INCLUDE_SIMPLE)
if(UNIX)
    target_link_libraries(lvgl PUBLIC m)
endif()
if(DECKPULT_SIM_SDL)
    find_package(SDL2 REQUIRED CONFIG)
    target_compile_definitions(lvgl PUBLIC DECKPULT_SIM_SDL)
    target_link_libraries(lvgl PUBLIC SDL2::SDL2)
endif()

# --- Simulator ----------------------------------------------------------------------------------------------------
# Product name from i18n/en.json (golden rule 7: no hard-coded UI strings).
file(READ "${REPO_DIR}/i18n/en.json" EN_JSON)
string(JSON DECKPULT_APP_NAME GET "${EN_JSON}" "app.name")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${REPO_DIR}/i18n/en.json")

add_executable(deckpult-sim src/main.cpp src/png_write.c "${FIRMWARE_SRC}/ui/deck_ui.c" "${FIRMWARE_SRC}/ui/test_screen.c")
target_include_directories(deckpult-sim PRIVATE "${FIRMWARE_SRC}" "${nlohmann_json_SOURCE_DIR}/single_include")
target_link_libraries(deckpult-sim PRIVATE lvgl)
target_compile_definitions(deckpult-sim PRIVATE
    DECKPULT_REPO_DIR="${REPO_DIR}" DECKPULT_APP_NAME="${DECKPULT_APP_NAME}")
if(NOT MSVC)
    target_compile_options(deckpult-sim PRIVATE -Wall -Wextra)
endif()

# --- Tests ----------------------------------------------------------------------------------------------------------
enable_testing()

# Protocol fixtures: nanopb decode -> encode must give identical bytes.
add_executable(protocol_fixtures_test tests/protocol_fixtures_test.c
    "${FIRMWARE_SRC}/proto/deckpult.pb.c"
    "${FIRMWARE_SRC}/proto/nanopb/pb_common.c"
    "${FIRMWARE_SRC}/proto/nanopb/pb_decode.c"
    "${FIRMWARE_SRC}/proto/nanopb/pb_encode.c")
target_include_directories(protocol_fixtures_test PRIVATE "${FIRMWARE_SRC}/proto" "${FIRMWARE_SRC}/proto/nanopb")
target_compile_definitions(protocol_fixtures_test PRIVATE PB_ENABLE_MALLOC)
if(DECKPULT_SANITIZE AND NOT MSVC)
    target_compile_options(protocol_fixtures_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(protocol_fixtures_test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME protocol_fixtures
    COMMAND protocol_fixtures_test "${REPO_DIR}/tests/protocol-fixtures/pb")

# Pure logic of the firmware's hardware layer (touch records, coordinate mapping, backlight, expander guard).
add_executable(hw_logic_test tests/hw_logic_test.c "${FIRMWARE_SRC}/hw/hw_logic.c")
target_include_directories(hw_logic_test PRIVATE "${FIRMWARE_SRC}/hw")
if(DECKPULT_SANITIZE AND NOT MSVC)
    target_compile_options(hw_logic_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(hw_logic_test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME hw_logic COMMAND hw_logic_test)

# Screenshot smoke test per board: render headless, then check size and that the image is not blank.
add_executable(png_check tests/png_check.c)
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/screenshots")
file(GLOB BOARD_PROFILES CONFIGURE_DEPENDS "${REPO_DIR}/boards/*.json")
foreach(profile ${BOARD_PROFILES})
    get_filename_component(board "${profile}" NAME_WE)
    file(READ "${profile}" profile_json)
    string(JSON width GET "${profile_json}" display width)
    string(JSON height GET "${profile_json}" display height)
    string(JSON shape GET "${profile_json}" display shape)
    set(png "${CMAKE_CURRENT_BINARY_DIR}/screenshots/${board}.png")
    add_test(NAME screenshot_${board}
        COMMAND deckpult-sim --board ${board} --screenshot "${png}")
    add_test(NAME screenshot_check_${board}
        COMMAND png_check "${png}" ${width} ${height} ${shape})
    set_tests_properties(screenshot_check_${board} PROPERTIES DEPENDS screenshot_${board})
    # Hardware test screen: also checks the R/G/B areas and the outline on the outermost pixels.
    set(test_png "${CMAKE_CURRENT_BINARY_DIR}/screenshots/${board}-test-screen.png")
    add_test(NAME test_screen_${board}
        COMMAND deckpult-sim --board ${board} --test-screen --screenshot "${test_png}")
    add_test(NAME test_screen_check_${board}
        COMMAND png_check "${test_png}" ${width} ${height} ${shape} test-screen)
    set_tests_properties(test_screen_check_${board} PROPERTIES DEPENDS test_screen_${board})
endforeach()
