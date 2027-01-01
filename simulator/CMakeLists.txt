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
# Same mbedTLS version as ESP-IDF 5.5 in the pinned Arduino core (the Wi-Fi link's AES-GCM and HKDF, link_crypto.h).
# Apache-2.0 OR GPL-2.0-or-later. Built here only for the simulator and the tests.
set(DECKPULT_MBEDTLS_VERSION 3.6.7)
set(DECKPULT_MBEDTLS_SHA256 a7e8bcbec0e6f761b4af24f25677626b35f762f68eef79c08677a363212d11f6)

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
FetchContent_Declare(mbedtls
    URL https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-${DECKPULT_MBEDTLS_VERSION}/mbedtls-${DECKPULT_MBEDTLS_VERSION}.tar.bz2
    URL_HASH SHA256=${DECKPULT_MBEDTLS_SHA256}
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR _not_a_cmake_project)
FetchContent_MakeAvailable(lvgl nlohmann_json mbedtls)

# --- mbedTLS: only the crypto library, no programs or tests -------------------------------------------------------
set(ENABLE_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(MBEDTLS_FATAL_WARNINGS OFF CACHE BOOL "" FORCE)
set(GEN_FILES OFF CACHE BOOL "" FORCE)
set(CMAKE_POLICY_VERSION_MINIMUM 3.10)  # mbedTLS 3.6 still asks for CMake 3.5, which newer CMake warns about
add_subdirectory("${mbedtls_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/mbedtls" EXCLUDE_FROM_ALL SYSTEM)
unset(CMAKE_POLICY_VERSION_MINIMUM)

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

# --- UI strings (golden rule 7: no hard-coded UI text) ---------------------------------------------------------------
# DECKPULT_I18N_DIR (CMake option or environment variable) points at another catalog, e.g. one still under review.
if(DEFINED ENV{DECKPULT_I18N_DIR})
    set(DECKPULT_I18N_DEFAULT "$ENV{DECKPULT_I18N_DIR}")
else()
    set(DECKPULT_I18N_DEFAULT "${REPO_DIR}/i18n")
endif()
set(DECKPULT_I18N_DIR "${DECKPULT_I18N_DEFAULT}" CACHE PATH "Directory with en.json, de.json, uk.json")
# Product name from en.json "app.name".
file(READ "${DECKPULT_I18N_DIR}/en.json" EN_JSON)
string(JSON DECKPULT_APP_NAME GET "${EN_JSON}" "app.name")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${DECKPULT_I18N_DIR}/en.json")
# deck_strings.h: the default layout's labels, same generator as the firmware build. Fails if a key is missing.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_command(OUTPUT "${GEN_DIR}/deck_strings.h"
    COMMAND Python3::Interpreter "${REPO_DIR}/firmware/scripts/gen_strings.py" "${DECKPULT_I18N_DIR}"
            "${GEN_DIR}/deck_strings.h"
    DEPENDS "${DECKPULT_I18N_DIR}/en.json" "${DECKPULT_I18N_DIR}/de.json" "${DECKPULT_I18N_DIR}/uk.json"
            "${REPO_DIR}/firmware/scripts/gen_strings.py"
    COMMENT "Generating deck_strings.h from ${DECKPULT_I18N_DIR}")

# --- Deck core (firmware/src/deck) + nanopb: plain C, shared by the simulator and the unit tests --------------------
set(NANOPB_SOURCES
    "${FIRMWARE_SRC}/proto/deckpult.pb.c"
    "${FIRMWARE_SRC}/proto/nanopb/pb_common.c"
    "${FIRMWARE_SRC}/proto/nanopb/pb_decode.c"
    "${FIRMWARE_SRC}/proto/nanopb/pb_encode.c")
set(DECK_SOURCES ${NANOPB_SOURCES}
    "${FIRMWARE_SRC}/deck/deck_core.c"
    "${FIRMWARE_SRC}/deck/deck_text.c"
    "${FIRMWARE_SRC}/deck/deck_calendar.c"
    "${FIRMWARE_SRC}/deck/deck_store.c"
    "${FIRMWARE_SRC}/deck/deck_fs_posix.c"
    "${FIRMWARE_SRC}/deck/deck_default.c"
    "${FIRMWARE_SRC}/deck/deck_sha256_mbedtls.c"
    "${GEN_DIR}/deck_strings.h")
set(DECK_INCLUDES "${FIRMWARE_SRC}" "${FIRMWARE_SRC}/proto" "${FIRMWARE_SRC}/proto/nanopb" "${GEN_DIR}")

# --- Link layer (firmware/src/link): frames, Bluetooth pieces, Wi-Fi channel, sessions, link manager, Wi-Fi logic ----
set(LINK_SOURCES
    "${FIRMWARE_SRC}/link/link_frame.c"
    "${FIRMWARE_SRC}/link/link_ble.c"
    "${FIRMWARE_SRC}/link/link_crypto_mbedtls.c"
    "${FIRMWARE_SRC}/link/link_channel.c"
    "${FIRMWARE_SRC}/link/link_session.c"
    "${FIRMWARE_SRC}/link/link_manager.c"
    "${FIRMWARE_SRC}/link/wifi_logic.c")

# --- Firmware update (firmware/src/update): the signed header, the order of the messages, the check of the image ------
set(UPDATE_SOURCES
    "${FIRMWARE_SRC}/update/fw_signature_mbedtls.c"
    "${FIRMWARE_SRC}/update/fw_trial.c"
    "${FIRMWARE_SRC}/update/fw_update.c")

# --- Simulator ----------------------------------------------------------------------------------------------------

file(GLOB DECK_FONTS CONFIGURE_DEPENDS "${FIRMWARE_SRC}/ui/fonts/*.c")
# HID engine (firmware/src/hid): plain C, no LVGL; hid_link.c is the glue to the screen (ui/link_ui.c).
set(HID_SOURCES "${FIRMWARE_SRC}/hid/hid_engine.c")
add_executable(deckpult-sim src/main.cpp src/json_proto.cpp src/png_write.c src/sim_link.cpp ${DECK_SOURCES}
    ${DECK_FONTS} ${HID_SOURCES} ${LINK_SOURCES}
    "${FIRMWARE_SRC}/hid/hid_link.c" "${FIRMWARE_SRC}/ui/deck_ui.c" "${FIRMWARE_SRC}/ui/deck_theme.c" "${FIRMWARE_SRC}/ui/deck_wallpaper.c" "${FIRMWARE_SRC}/ui/link_ui.c" "${FIRMWARE_SRC}/ui/computers.c"
    "${FIRMWARE_SRC}/ui/test_screen.c" "${FIRMWARE_SRC}/hw/hw_logic.c"
    "${FIRMWARE_SRC}/ui/deck_curve.c" "${FIRMWARE_SRC}/ui/deck_pagecache.c" "${FIRMWARE_SRC}/ui/deck_present.c")
target_include_directories(deckpult-sim PRIVATE ${DECK_INCLUDES} "${nlohmann_json_SOURCE_DIR}/single_include")
target_link_libraries(deckpult-sim PRIVATE lvgl mbedcrypto)
target_compile_definitions(deckpult-sim PRIVATE PB_ENABLE_MALLOC LV_LVGL_H_INCLUDE_SIMPLE
    DECKPULT_REPO_DIR="${REPO_DIR}" DECKPULT_APP_NAME="${DECKPULT_APP_NAME}")
if(NOT MSVC)
    target_compile_options(deckpult-sim PRIVATE -Wall -Wextra)
endif()
if(DECKPULT_SANITIZE AND NOT MSVC)  # the screenshot and script tests run the simulator
    target_compile_options(deckpult-sim PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(deckpult-sim PRIVATE -fsanitize=address,undefined)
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

# Page presenter, pure parts (firmware/src/ui): settle curve, page-picture cache, geometry and row composition.
add_executable(presenter_logic_test tests/presenter_logic_test.c "${FIRMWARE_SRC}/hw/hw_logic.c"
    "${FIRMWARE_SRC}/ui/deck_curve.c" "${FIRMWARE_SRC}/ui/deck_pagecache.c" "${FIRMWARE_SRC}/ui/deck_present.c"
    "${FIRMWARE_SRC}/ui/deck_theme.c")
target_include_directories(presenter_logic_test PRIVATE "${FIRMWARE_SRC}/hw" "${FIRMWARE_SRC}/ui")
if(NOT MSVC)
    target_link_libraries(presenter_logic_test PRIVATE m)
endif()
if(DECKPULT_SANITIZE AND NOT MSVC)
    target_compile_options(presenter_logic_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(presenter_logic_test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME presenter_logic COMMAND presenter_logic_test)

# Deck core and layout store (firmware/src/deck): the virtual deck's session cases, power loss at every flash step,
# corrupt files, settings merge. ASan + UBSan.
foreach(test deck_core_test deck_store_test deck_icons_test fw_update_test)
    add_executable(${test} tests/${test}.c ${DECK_SOURCES} ${UPDATE_SOURCES})
    target_include_directories(${test} PRIVATE ${DECK_INCLUDES})
    target_compile_definitions(${test} PRIVATE PB_ENABLE_MALLOC)
    target_link_libraries(${test} PRIVATE mbedcrypto)
    if(NOT MSVC)
        target_compile_options(${test} PRIVATE -Wall -Wextra)
    endif()
    if(DECKPULT_SANITIZE AND NOT MSVC)
        target_compile_options(${test} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer
                                                -fno-sanitize-recover=undefined)
        target_link_options(${test} PRIVATE -fsanitize=address,undefined)
    endif()
endforeach()
# Every way an update can fail; the slot is started only after its content was checked.
add_test(NAME fw_update COMMAND fw_update_test)
add_test(NAME sign_firmware COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/tests/sign_firmware_test.sh ${CMAKE_CURRENT_SOURCE_DIR}/.. $<TARGET_FILE:fw_update_test>)
add_test(NAME deck_core COMMAND deck_core_test "${REPO_DIR}/tests/protocol-fixtures/pb")

# HID engine: report sequences and timing, stuck-key safety, invalid layout data, US text mapping, link choice.
add_executable(hid_engine_test tests/hid_engine_test.c ${HID_SOURCES} ${NANOPB_SOURCES})
target_include_directories(hid_engine_test PRIVATE ${DECK_INCLUDES})
target_compile_definitions(hid_engine_test PRIVATE PB_ENABLE_MALLOC)
if(NOT MSVC)
    target_compile_options(hid_engine_test PRIVATE -Wall -Wextra)
endif()
if(DECKPULT_SANITIZE AND NOT MSVC)
    target_compile_options(hid_engine_test PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer
                                                   -fno-sanitize-recover=undefined)
    target_link_options(hid_engine_test PRIVATE -fsanitize=address,undefined)
endif()
add_test(NAME hid_engine COMMAND hid_engine_test)
add_test(NAME deck_store COMMAND deck_store_test "${REPO_DIR}/tests/protocol-fixtures/pb")
# Uploaded icons and read-back: every file in tests/icons, chunk rules, LayoutState, clean-up, power loss, full flash.
add_test(NAME deck_icons COMMAND deck_icons_test "${REPO_DIR}/tests/icons")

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
    # A layout with Ukrainian and German labels, spans, toggles on, progress and light colours, plus its carousel,
    # single-widget and ring pages (showcase-<board>-*.png).
    set(show_png "${CMAKE_CURRENT_BINARY_DIR}/screenshots/showcase-${board}.png")
    add_test(NAME showcase_${board}
        COMMAND deckpult-sim --board ${board} --layout "${CMAKE_CURRENT_SOURCE_DIR}/tests/layouts/showcase.json"
                --script "${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts/showcase.json" --screenshot "${show_png}")
    add_test(NAME showcase_check_${board} COMMAND png_check "${show_png}" ${width} ${height} ${shape})
    set_tests_properties(showcase_check_${board} PROPERTIES DEPENDS showcase_${board})
endforeach()

# Scripted taps on the simulator (each script checks its own results; see README "Scripts").
set(SCRIPTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/scripts")
set(SHOWCASE "${CMAKE_CURRENT_SOURCE_DIR}/tests/layouts/showcase.json")
set(SHOTS "${CMAKE_CURRENT_BINARY_DIR}/screenshots")
foreach(board lcdwiki-es3c35p esp32-2424s012)
    add_test(NAME script_default_presses_${board}
        COMMAND deckpult-sim --board ${board} --script "${SCRIPTS}/default_presses.json"
                --screenshot "${SHOTS}/default-presses-${board}.png")
    add_test(NAME script_turned_${board}
        COMMAND deckpult-sim --board ${board} --layout "${CMAKE_CURRENT_SOURCE_DIR}/tests/geometry/turned.json"
                --script "${SCRIPTS}/turned.json" --screenshot "${SHOTS}/turned-${board}.png")
    set_tests_properties(script_turned_${board} PROPERTIES FAIL_REGULAR_EXPRESSION "\\[Warn\\]")
    add_test(NAME script_carousel_drag_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SHOWCASE}" --script "${SCRIPTS}/carousel_drag.json"
                --screenshot "${SHOTS}/carousel-drag-${board}.png")
    # The host changes the page while a finger is on the screen: the tile that appears under it must not fire.
    add_test(NAME script_page_change_held_${board}
        COMMAND deckpult-sim --board ${board} --script "${SCRIPTS}/page_change_held.json"
                --screenshot "${SHOTS}/page-change-held-${board}.png")
    add_test(NAME script_sleep_${board}
        COMMAND deckpult-sim --board ${board} --script "${SCRIPTS}/sleep.json" --screenshot "${SHOTS}/sleep-${board}.png")
    add_test(NAME script_clock_${board}
        COMMAND deckpult-sim --board ${board} --script "${SCRIPTS}/clock.json" --screenshot "${SHOTS}/clock-${board}.png")
    add_test(NAME script_swipes_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SCRIPTS}/../layouts/swipes.json"
                --script "${SCRIPTS}/swipes.json" --screenshot "${SHOTS}/swipes-${board}.png")
endforeach()
# Bluetooth pairing code over the current page, on every board (round included); it wakes a sleeping screen.
foreach(profile ${BOARD_PROFILES})
    get_filename_component(board "${profile}" NAME_WE)
    # A firmware update over the current page: wakes the screen, keeps it awake, takes the touches.
    add_test(NAME script_update_${board}
        COMMAND deckpult-sim --board ${board} --script "${SCRIPTS}/update.json"
                --screenshot "${SHOTS}/update-${board}.png")
    add_test(NAME script_pairing_${board}
        COMMAND deckpult-sim --board ${board} --script "${SCRIPTS}/pairing.json"
                --screenshot "${SHOTS}/pairing-${board}.png")
    # The firmware's own screens in the other languages the computer can name.
    foreach(lang de uk)
        add_test(NAME script_language_${lang}_${board}
            COMMAND deckpult-sim --board ${board} --script "${SCRIPTS}/language_${lang}.json"
                    --screenshot "${SHOTS}/language-${lang}-${board}.png")
        set_tests_properties(script_language_${lang}_${board} PROPERTIES FAIL_REGULAR_EXPRESSION "glyph")  # a letter the font lacks
    endforeach()
    # Test screen: the Cmd+Space button goes through the chosen link; no link shows the hint.
    add_test(NAME script_test_screen_hotkey_${board}
        COMMAND deckpult-sim --board ${board} --test-screen --script "${SCRIPTS}/test_screen_hotkey.json"
                --screenshot "${SHOTS}/test-screen-hotkey-${board}.png")
endforeach()
# Side strips: volume, mute, home / lock or play / next, screen off; swipes still work from them. None on a round screen.
add_test(NAME script_side_strips
    COMMAND deckpult-sim --board lcdwiki-es3c35p --layout "${SCRIPTS}/../layouts/side_strips.json"
            --script "${SCRIPTS}/side_strips.json" --screenshot "${SHOTS}/side-strips.png")
# Dials: a drag turns them and never moves the page; with a level they follow the finger, 5 percent a step, up to the ends.
add_test(NAME script_dial
    COMMAND deckpult-sim --board lcdwiki-es3c35p --layout "${SCRIPTS}/../layouts/dial.json"
            --script "${SCRIPTS}/dial.json" --screenshot "${SHOTS}/dial.png")
# Panels: weather on a swipe down, all pages on a swipe up; closing, a page switch by the host, and a board without PSRAM.
add_test(NAME script_panels
    COMMAND deckpult-sim --board lcdwiki-es3c35p --layout "${SCRIPTS}/../layouts/showcase.json"
            --script "${SCRIPTS}/panels.json" --screenshot "${SHOTS}/panels.png")
add_test(NAME script_panels_small
    COMMAND deckpult-sim --board esp32-2424s012 --layout "${SCRIPTS}/../layouts/showcase.json"
            --script "${SCRIPTS}/panels_small.json" --screenshot "${SHOTS}/panels-small.png")
# One drag never goes from one panel through the page into the other; with both swipe paths of the firmware.
foreach(path overlay presenter)
    if(path STREQUAL presenter)
        set(PATH_ARG --presenter)
    else()
        set(PATH_ARG)
    endif()
    add_test(NAME script_panels_pull_back_${path}
        COMMAND deckpult-sim --board lcdwiki-es3c35p ${PATH_ARG} --layout "${SCRIPTS}/../layouts/showcase.json"
                --script "${SCRIPTS}/panels_pull_back.json" --screenshot "${SHOTS}/panels-pull-back-${path}.png")
endforeach()
add_test(NAME script_panels_presenter
    COMMAND deckpult-sim --board lcdwiki-es3c35p --presenter --layout "${SCRIPTS}/../layouts/showcase.json"
            --script "${SCRIPTS}/panels.json" --screenshot "${SHOTS}/panels-presenter.png")
# A folder grows out of its tile and shrinks back; also interrupted by the host and by the next tap.
foreach(board lcdwiki-es3c35p waveshare-esp32-s3-touch-lcd-7b esp32-2424s012)
    add_test(NAME script_folder_grows_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SCRIPTS}/../layouts/folder.json"
                --script "${SCRIPTS}/folder_grows.json" --screenshot "${SHOTS}/folder-grows-${board}.png")
endforeach()
add_test(NAME script_folder_grows_presenter
    COMMAND deckpult-sim --board lcdwiki-es3c35p --presenter --layout "${SCRIPTS}/../layouts/folder.json"
            --script "${SCRIPTS}/folder_grows.json" --screenshot "${SHOTS}/folder-grows-presenter.png")
# Folder tiles that show live values: a calendar, small and on its own page, and a level (D-057).
foreach(board lcdwiki-es3c35p waveshare-esp32-s3-touch-lcd-7b esp32-2424s012)
    add_test(NAME script_calendar_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SCRIPTS}/../layouts/calendar.json"
                --script "${SCRIPTS}/calendar.json" --screenshot "${SHOTS}/calendar-${board}.png")
endforeach()
add_test(NAME script_calendar_presenter
    COMMAND deckpult-sim --board lcdwiki-es3c35p --presenter --layout "${SCRIPTS}/../layouts/calendar.json"
            --script "${SCRIPTS}/calendar.json" --screenshot "${SHOTS}/calendar-presenter.png")
# The host's question (D-071): opens by itself only on its pages, answers once, closes with "back", its end and the link.
foreach(board lcdwiki-es3c35p waveshare-esp32-s3-touch-lcd-7b esp32-2424s012)
    add_test(NAME script_question_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SCRIPTS}/../layouts/showcase.json"
                --script "${SCRIPTS}/question.json" --screenshot "${SHOTS}/question-${board}.png")
endforeach()
# Light and dark colours, changed while the question is open (D-058).
foreach(board lcdwiki-es3c35p waveshare-esp32-s3-touch-lcd-7b esp32-2424s012)
    add_test(NAME script_light_mode_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SCRIPTS}/../layouts/showcase.json"
                --script "${SCRIPTS}/light_mode.json" --screenshot "${SHOTS}/light-mode-${board}.png")
endforeach()
# Link choice and stuck-key safety with the deck: USB before BLE, hint without a computer, link lost mid-text.
add_test(NAME script_hid_links_usb
    COMMAND deckpult-sim --board lcdwiki-es3c35p --layout "${SCRIPTS}/../layouts/hid.json"
            --script "${SCRIPTS}/hid_links_usb.json" --screenshot "${SHOTS}/hid-links-usb.png")
add_test(NAME script_hid_links_ble
    COMMAND deckpult-sim --board esp32-2424s012 --layout "${SCRIPTS}/../layouts/hid.json"
            --script "${SCRIPTS}/hid_links_ble.json" --screenshot "${SHOTS}/hid-links-ble.png")
# A board without USB HID must refuse a USB link (capability degradation, golden rule 5).
add_test(NAME script_no_usb_on_c3
    COMMAND deckpult-sim --board esp32-2424s012 --connect usb --screenshot "${SHOTS}/no-usb-on-c3.png")
set_tests_properties(script_no_usb_on_c3 PROPERTIES WILL_FAIL TRUE)
add_test(NAME script_ring_pages
    COMMAND deckpult-sim --board esp32-2424s012 --layout "${SHOWCASE}" --script "${SCRIPTS}/ring_pages.json"
            --screenshot "${SHOTS}/ring-pages.png")
# The golden protocol fixtures as the host would send them (one Envelope per --host).
set(FIXTURES_PB "${REPO_DIR}/tests/protocol-fixtures/pb")
add_test(NAME script_fixture_layout
    COMMAND deckpult-sim --board waveshare-esp32-s3-touch-lcd-7b --host "${FIXTURES_PB}/layout_begin.pb"
            --host "${FIXTURES_PB}/layout_page_first.pb" --host "${FIXTURES_PB}/layout_page_toggles.pb"
            --host "${FIXTURES_PB}/layout_commit.pb" --script "${SCRIPTS}/fixtures.json"
            --screenshot "${SHOTS}/fixture-layout.png")
# A layout written to the flash directory is there after a restart.
set(FLASH_DIR "${CMAKE_CURRENT_BINARY_DIR}/flash-persist")
add_test(NAME flash_persist_clean COMMAND ${CMAKE_COMMAND} -E rm -rf "${FLASH_DIR}")
add_test(NAME flash_persist_write
    COMMAND deckpult-sim --board lcdwiki-es3c35p --flash "${FLASH_DIR}" --layout "${SHOWCASE}"
            --screenshot "${SHOTS}/flash-write.png")
add_test(NAME flash_persist_read
    COMMAND deckpult-sim --board lcdwiki-es3c35p --flash "${FLASH_DIR}" --script "${SCRIPTS}/persisted.json"
            --screenshot "${SHOTS}/flash-read.png")
set_tests_properties(flash_persist_clean PROPERTIES FIXTURES_SETUP flash_clean)
set_tests_properties(flash_persist_write PROPERTIES FIXTURES_REQUIRED flash_clean FIXTURES_SETUP flash_written)
set_tests_properties(flash_persist_read PROPERTIES FIXTURES_REQUIRED flash_written)

# Link layer (firmware/src/link): golden vectors (tests/link-vectors.json), garbage and truncated USB streams, Bluetooth
# pieces and generations, the Wi-Fi channel, sessions and failover with the real deck core, Wi-Fi back-off and state. C++ tests (JSON), ASan + UBSan.
foreach(test link_frame_test link_ble_test link_channel_test link_manager_test wifi_logic_test)
    add_executable(${test} tests/${test}.cpp ${DECK_SOURCES} ${LINK_SOURCES})
    target_include_directories(${test} PRIVATE ${DECK_INCLUDES} "${nlohmann_json_SOURCE_DIR}/single_include")
    target_compile_definitions(${test} PRIVATE PB_ENABLE_MALLOC)
    target_link_libraries(${test} PRIVATE mbedcrypto)
    if(NOT MSVC)
        target_compile_options(${test} PRIVATE -Wall -Wextra)
    endif()
    if(DECKPULT_SANITIZE AND NOT MSVC)
        target_compile_options(${test} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer
                                               -fno-sanitize-recover=undefined)
        target_link_options(${test} PRIVATE -fsanitize=address,undefined)
    endif()
endforeach()
add_test(NAME link_frame COMMAND link_frame_test "${REPO_DIR}/tests/link-vectors.json")
add_test(NAME link_ble COMMAND link_ble_test)
add_test(NAME link_channel COMMAND link_channel_test "${REPO_DIR}/tests/link-vectors.json")
add_test(NAME link_manager COMMAND link_manager_test "${REPO_DIR}/tests/icons")
add_test(NAME wifi_logic COMMAND wifi_logic_test)
# The link layer in the simulator: a USB session through the frame codec (garbage, a half frame, rule 2), key events on
# the best link, failover to Wi-Fi, WifiConfig over Wi-Fi refused, the 15 s timeout, the hint without any link.
add_test(NAME script_link_sessions
    COMMAND deckpult-sim --board lcdwiki-es3c35p --layout "${SHOWCASE}" --script "${SCRIPTS}/link_sessions.json"
            --screenshot "${SHOTS}/link-sessions.png")
# Two computers at once: the choice on the pages panel moves key events and keyboard reports, and falls back by itself.
foreach(board lcdwiki-es3c35p waveshare-esp32-s3-touch-lcd-7b)
    add_test(NAME script_computers_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SHOWCASE}" --script "${SCRIPTS}/computers.json"
                --screenshot "${SHOTS}/computers-${board}.png")
    # The same with three computers on Bluetooth alone.
    add_test(NAME script_computers_ble_${board}
        COMMAND deckpult-sim --board ${board} --layout "${SHOWCASE}" --script "${SCRIPTS}/computers-ble.json"
                --screenshot "${SHOTS}/computers-ble-${board}.png")
endforeach()
# Bluetooth data in the simulator: opening with seq 1 at MTU 23, a broken piece, a busy stack, WifiConfig over
# Bluetooth, failover USB -> Bluetooth -> Wi-Fi, a fast reconnect, the 15 s timeout.
add_test(NAME script_link_ble
    COMMAND deckpult-sim --board lcdwiki-es3c35p --layout "${SHOWCASE}" --script "${SCRIPTS}/link_ble.json"
            --screenshot "${SHOTS}/link-ble.png")
# Uploaded icons (docs/EDITOR.md) on the three Tier 1 boards: three icons given with --icon before the screen is built,
# a missing one shown as its label, two uploaded over USB in chunks with a Ping after each (LayoutState before the Pong
# of the last chunk's Ping), drawn at their own size or scaled down on grid, ring, carousel and single-widget pages.
set(ICONS "${REPO_DIR}/tests/icons/good")
foreach(board waveshare-esp32-s3-touch-lcd-7b lcdwiki-es3c35p esp32-2424s012)
    add_test(NAME script_icons_${board}
        COMMAND deckpult-sim --board ${board} --layout "${CMAKE_CURRENT_SOURCE_DIR}/tests/layouts/icons.json"
                --icon "${ICONS}/i-21bd9cfb530eb09733ae.dpi" --icon "${ICONS}/i-0422626c057816522ff5.dpi"
                --icon "${ICONS}/i-18f8976c2f111a1de5d5.dpi" --script "${SCRIPTS}/icons.json"
                --screenshot "${SHOTS}/icons-${board}.png")
endforeach()
# --pty: a real pseudo terminal; a script plays the host app (Ping seq 1 -> Hello, HelloAck -> WifiStatus, log lines).
add_test(NAME pty_session
    COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/pty_check.py" $<TARGET_FILE:deckpult-sim>)

# Geometry golden files for the editor's preview (tests/ui-geometry/README.md): every case layout on every board, written
# by --geometry and compared with the checked-in file. `cmake --build build --target ui-geometry` rewrites them.
file(GLOB GEOMETRY_CASES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/geometry/*.json")
file(GLOB GEOMETRY_ICONS CONFIGURE_DEPENDS "${REPO_DIR}/tests/icons/good/*.dpi")  # shown by the case "pictures"
set(GEOMETRY_ICON_ARGS "")
foreach(icon ${GEOMETRY_ICONS})
    list(APPEND GEOMETRY_ICON_ARGS --icon "${icon}")
endforeach()
set(GEOMETRY_GOLDEN "${REPO_DIR}/tests/ui-geometry")
set(GEOMETRY_OUT "${CMAKE_CURRENT_BINARY_DIR}/ui-geometry")
file(MAKE_DIRECTORY "${GEOMETRY_OUT}")
set(GEOMETRY_UPDATE_COMMANDS)
foreach(case_file ${GEOMETRY_CASES})
    get_filename_component(case "${case_file}" NAME_WE)
    set(icons "")
    if(case STREQUAL "pictures")
        set(icons ${GEOMETRY_ICON_ARGS})
    endif()
    foreach(profile ${BOARD_PROFILES})
        get_filename_component(board "${profile}" NAME_WE)
        set(name "${case}--${board}.json")
        add_test(NAME geometry_${case}_${board}
            COMMAND deckpult-sim --board ${board} --layout "${case_file}" ${icons} --geometry "${GEOMETRY_OUT}/${name}")
        add_test(NAME geometry_current_${case}_${board}
            COMMAND ${CMAKE_COMMAND} -E compare_files "${GEOMETRY_OUT}/${name}" "${GEOMETRY_GOLDEN}/${name}")
        set_tests_properties(geometry_current_${case}_${board} PROPERTIES DEPENDS geometry_${case}_${board})
        list(APPEND GEOMETRY_UPDATE_COMMANDS
            COMMAND deckpult-sim --board ${board} --layout "${case_file}" ${icons} --geometry "${GEOMETRY_GOLDEN}/${name}")
    endforeach()
endforeach()
add_custom_target(ui-geometry ${GEOMETRY_UPDATE_COMMANDS} DEPENDS deckpult-sim
    COMMENT "Rewriting tests/ui-geometry/*.json")
