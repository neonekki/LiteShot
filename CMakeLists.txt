cmake_minimum_required(VERSION 3.24)
project(LiteShot VERSION 1.0.0 LANGUAGES CXX RC)

if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "LiteShot builds for x64 only.")
endif()
if(NOT MSVC)
    message(FATAL_ERROR "LiteShot builds with MSVC only.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")   # static CRT

# No exceptions and no RTTI anywhere.
string(REPLACE "/EHsc" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
string(REPLACE "/GR" "" CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS}")
add_compile_options(
    $<$<COMPILE_LANGUAGE:CXX>:/W4>
    $<$<COMPILE_LANGUAGE:CXX>:/permissive->
    $<$<COMPILE_LANGUAGE:CXX>:/utf-8>
    $<$<COMPILE_LANGUAGE:CXX>:/GR->
    $<$<COMPILE_LANGUAGE:CXX>:/EHs-c->
)
add_compile_definitions(UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX _HAS_EXCEPTIONS=0
                        _CRT_SECURE_NO_WARNINGS _WIN32_WINNT=0x0A00 WINVER=0x0A00)

# Size first. /GS stays on: it costs a few bytes and guards every stack buffer.
set(CMAKE_CXX_FLAGS_RELEASE "/O1 /Os /GL /Gy /DNDEBUG")
set(CMAKE_EXE_LINKER_FLAGS_RELEASE "/LTCG /OPT:REF /OPT:ICF /INCREMENTAL:NO")
set(CMAKE_STATIC_LINKER_FLAGS_RELEASE "/LTCG")

set(GEN_DIR ${CMAKE_BINARY_DIR}/generated)
configure_file(src/common/version.h.in ${GEN_DIR}/version.h @ONLY)
configure_file(res/LiteShot.manifest.in ${GEN_DIR}/LiteShot.manifest @ONLY)

# Shared code: INI parser, settings, paths, hotkey strings, logging, notifications.
add_library(liteshot_common STATIC
    src/common/ini.cpp
    src/common/settings.cpp
    src/common/hotkey_spec.cpp
    src/common/paths.cpp
    src/common/log.cpp
)
target_include_directories(liteshot_common PUBLIC src src/common ${GEN_DIR})
target_link_libraries(liteshot_common PUBLIC shell32 ole32 advapi32 shlwapi)

# Capture core: grab, crop, encode, clipboard, file names. No UI.
add_library(liteshot_core STATIC
    src/core/capture.cpp
    src/core/export.cpp
    src/core/filename.cpp
    src/core/finish.cpp
    src/core/hdr.cpp
    src/core/winlist.cpp
)
target_link_libraries(liteshot_core PUBLIC liteshot_common gdi32 user32 ole32 oleaut32 windowscodecs shcore dwmapi d3d11 dxgi)

# Annotation: canvas, shapes, tools, undo history, effects.
add_library(liteshot_tools STATIC
    src/tools/canvas.cpp
    src/tools/shape.cpp
    src/tools/doc.cpp
    src/tools/render.cpp
    src/tools/registry.cpp
    src/tools/pen.cpp
    src/tools/rect.cpp
    src/tools/arrow.cpp
    src/tools/text.cpp
    src/tools/textedit.cpp
    src/tools/blur.cpp
    src/tools/effect.cpp
)
target_link_libraries(liteshot_tools PUBLIC liteshot_core dwrite)

# Speed over size for the per-pixel loops only.
set_source_files_properties(
    src/core/capture.cpp src/core/export.cpp src/core/hdr.cpp
    src/tools/canvas.cpp src/tools/effect.cpp src/tools/render.cpp
    PROPERTIES COMPILE_OPTIONS "$<$<CONFIG:Release>:/O2>")

set(OVERLAY_SOURCES
    src/app/overlay/overlay_paint.cpp
    src/app/overlay/overlay_annotate.cpp
    src/app/overlay/overlay_bars.cpp
    src/app/overlay/overlay_input.cpp
    src/app/overlay/overlay_win.cpp
)

# Single-binary LiteShot.exe:
# Delay-load every heavy DLL so the trayless resident hotkey listener stays tiny (~1 MB working set)
# and never maps WIC, D3D11, DXGI, DirectWrite, DWM, COM, or Shell helpers until a capture runs.
add_executable(LiteShot WIN32
    src/app/main.cpp
    src/app/daemon.cpp
    src/app/hotkey.cpp
    src/app/settings_ui.cpp
    src/app/access.cpp
    ${OVERLAY_SOURCES}
    src/app/panel.cpp
    src/app/toolbar.cpp
    src/app/saveas.cpp
    res/app.rc
    ${GEN_DIR}/LiteShot.manifest
)
target_include_directories(LiteShot PRIVATE res)
set_source_files_properties(res/app.rc PROPERTIES OBJECT_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/res/LiteShell-small.ico;${CMAKE_CURRENT_SOURCE_DIR}/res/settings.default.ini")
target_link_libraries(LiteShot PRIVATE liteshot_tools dwmapi comctl32 uxtheme delayimp)
target_link_options(LiteShot PRIVATE
    /DELAYLOAD:shell32.dll
    /DELAYLOAD:windowscodecs.dll
    /DELAYLOAD:d3d11.dll
    /DELAYLOAD:dxgi.dll
    /DELAYLOAD:dwrite.dll
    /DELAYLOAD:dwmapi.dll
    /DELAYLOAD:comctl32.dll
    /DELAYLOAD:uxtheme.dll
    /DELAYLOAD:shcore.dll
    /DELAYLOAD:ole32.dll
    /DELAYLOAD:oleaut32.dll
    /DELAYLOAD:shlwapi.dll)

# Unit tests (console).
add_executable(liteshot_tests tests/unit_tests.cpp)
target_link_libraries(liteshot_tests PRIVATE liteshot_tools)
target_compile_definitions(liteshot_tests PRIVATE LITESHOT_SOURCE_DIR=L"${CMAKE_SOURCE_DIR}")

# Overlay tests on synthetic screens without a visible window.
add_executable(liteshot_overlay_tests
    tests/overlay_tests.cpp
    src/app/access.cpp
    ${OVERLAY_SOURCES}
    src/app/panel.cpp
    src/app/toolbar.cpp
)
target_link_libraries(liteshot_overlay_tests PRIVATE liteshot_tools dwmapi)
target_compile_definitions(liteshot_overlay_tests PRIVATE LITESNIP_OVERLAY_TEST)

enable_testing()
add_test(NAME unit COMMAND liteshot_tests)
add_test(NAME overlay COMMAND liteshot_overlay_tests)
