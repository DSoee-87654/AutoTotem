cmake_minimum_required(VERSION 3.22)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/manifest.json" MANIFEST)
string(JSON MOD_VERSION GET "${MANIFEST}" version)
project(LiveReroll VERSION ${MOD_VERSION} LANGUAGES CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CORE src/core/Config.cpp src/core/Texts.cpp src/core/Treasure.cpp src/core/UiComposer.cpp)

if(ANDROID)
    if(NOT ANDROID_ABI STREQUAL "arm64-v8a")
        message(FATAL_ERROR "LiveReroll is for arm64-v8a only.")
    endif()
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/third_party/preloader/include/pl/Mod.hpp")
        message(FATAL_ERROR "Run tools/fetch_sdk.sh first.")
    endif()
    add_library(preloader SHARED third_party/preloader_stub.S)
    set_target_properties(preloader PROPERTIES LINKER_LANGUAGE CXX)

    add_library(LiveReroll SHARED ${CORE}
        src/engine/Engine.cpp
        src/game/EnchantService.cpp
        src/game/LuckyTrades.cpp
        src/game/TradeService.cpp
        src/game/Status.cpp
        src/game/Hooks.cpp
        src/mod/Menu.cpp
        src/mod/ModMain.cpp)
    target_include_directories(LiveReroll PRIVATE src)
    target_include_directories(LiveReroll SYSTEM PRIVATE
        third_party/preloader/include third_party/fmt/include)
    target_compile_definitions(LiveReroll PRIVATE FMT_HEADER_ONLY)
    target_compile_options(LiveReroll PRIVATE -Wall -Wextra -Wshadow -Werror -O2 -g0
        -ffile-prefix-map=${CMAKE_CURRENT_SOURCE_DIR}=. -ffile-prefix-map=${CMAKE_CURRENT_BINARY_DIR}=.
        -fvisibility=hidden -fvisibility-inlines-hidden -ffunction-sections -fdata-sections)
    target_link_libraries(LiveReroll PRIVATE preloader log dl)
    target_link_options(LiveReroll PRIVATE -Wl,--gc-sections -Wl,--no-undefined
        -Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/tools/exports.map -Wl,--exclude-libs,ALL -Wl,-z,max-page-size=16384 -Wl,--build-id=sha1)
else()
    enable_testing()
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    add_executable(unit_tests tests/unit_tests.cpp src/engine/Engine.cpp ${CORE})
    target_include_directories(unit_tests PRIVATE src)
    target_compile_options(unit_tests PRIVATE -Wall -Wextra -g -fsanitize=address,undefined)
    target_link_options(unit_tests PRIVATE -fsanitize=address,undefined)
    find_package(Threads REQUIRED)
    target_link_libraries(unit_tests PRIVATE Threads::Threads)
    add_executable(compose tests/compose_cli.cpp src/core/UiComposer.cpp)
    target_include_directories(compose PRIVATE src)
    add_test(NAME unit COMMAND unit_tests ${CMAKE_CURRENT_SOURCE_DIR}/config/config.json)
    if(LIVEREROLL_UI_DIR) # resource_pack/ui of github.com/Mojang/bedrock-samples
        add_test(NAME layouts COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_layouts.py
            $<TARGET_FILE:compose> ${LIVEREROLL_UI_DIR})
        add_test(NAME geometry COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/layout_check.py
            $<TARGET_FILE:compose> ${LIVEREROLL_UI_DIR})
    endif()
endif()
