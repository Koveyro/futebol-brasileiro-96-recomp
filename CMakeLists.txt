cmake_minimum_required(VERSION 3.24)
project(FutebolBrasileiro96Port VERSION 1.1.2 LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)

find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(FB96_ROM_PATH "${CMAKE_SOURCE_DIR}/Futebol Brasileiro 96.smc" CACHE FILEPATH "Path to user-supplied Futebol Brasileiro 96.smc")
set(FB96_GEN_DIR  "${CMAKE_BINARY_DIR}/generated")
set(FB96_DIST_DIR "${CMAKE_SOURCE_DIR}/dist")
set(FB96_TARGETS  "${CMAKE_SOURCE_DIR}/tools/recompiler/trace_targets.txt")

# Generated sources: 16 translation-unit parts + manifest (BYOR: generated C stays in build/)
set(FB96_GEN_SOURCES "${FB96_GEN_DIR}/fb96_gen_manifest.c")
foreach(i RANGE 0 15)
    string(LENGTH "${i}" _len)
    if(_len EQUAL 1)
        set(_n "0${i}")
    else()
        set(_n "${i}")
    endif()
    list(APPEND FB96_GEN_SOURCES "${FB96_GEN_DIR}/fb96_gen_part_${_n}.c")
endforeach()

add_custom_command(
    OUTPUT  ${FB96_GEN_SOURCES} "${FB96_GEN_DIR}/fb96_recomp_generated.h"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/recompiler/fb96_recomp.py"
            --rom "${FB96_ROM_PATH}" --out-dir "${FB96_GEN_DIR}" --targets "${FB96_TARGETS}"
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/recompiler/fb96_recomp.py" "${FB96_TARGETS}" "${FB96_ROM_PATH}"
    COMMENT "Recompiling 65816 machine code from Futebol Brasileiro 96.smc into native C17..."
)

set(LAKESNES_DIR "${CMAKE_SOURCE_DIR}/third_party/LakeSnes/snes")
add_library(snes_hw STATIC
    "${LAKESNES_DIR}/apu.c" "${LAKESNES_DIR}/cart.c" "${LAKESNES_DIR}/cpu.c" "${LAKESNES_DIR}/dma.c"
    "${LAKESNES_DIR}/dsp.c" "${LAKESNES_DIR}/dsp1.c" "${LAKESNES_DIR}/gsu.c" "${LAKESNES_DIR}/input.c"
    "${LAKESNES_DIR}/ppu.c" "${LAKESNES_DIR}/snes.c" "${LAKESNES_DIR}/snes_other.c" "${LAKESNES_DIR}/spc.c"
    "${LAKESNES_DIR}/statehandler.c"
)
target_include_directories(snes_hw PUBLIC "${LAKESNES_DIR}")
target_link_libraries(snes_hw PUBLIC m)

add_library(fb96_recomp_core STATIC "${CMAKE_SOURCE_DIR}/src/recomp_runtime.c" ${FB96_GEN_SOURCES})
set_source_files_properties(${FB96_GEN_SOURCES} PROPERTIES COMPILE_OPTIONS "-O1;-w")
target_include_directories(fb96_recomp_core PUBLIC "${CMAKE_SOURCE_DIR}/include" "${FB96_GEN_DIR}")
target_link_libraries(fb96_recomp_core PUBLIC snes_hw)

set(SDL3_ROOT "${CMAKE_SOURCE_DIR}/third_party/SDL3/x86_64-w64-mingw32")

# Desktop Application Support Library (Logs, JSON Preferences, WinHTTP Updater, Serverless P2P Netcode, SDL3+TrueType UI)
add_library(fb96_app_lib STATIC
    "${CMAKE_SOURCE_DIR}/src/app/app_log.c"
    "${CMAKE_SOURCE_DIR}/src/app/app_settings.c"
    "${CMAKE_SOURCE_DIR}/src/app/app_updater.c"
    "${CMAKE_SOURCE_DIR}/src/net/p2p_signaling.c"
    "${CMAKE_SOURCE_DIR}/src/net/netplay_p2p.c"
    "${CMAKE_SOURCE_DIR}/src/app/app_ui.c"
)
target_include_directories(fb96_app_lib PUBLIC "${CMAKE_SOURCE_DIR}/include" "${LAKESNES_DIR}" "${SDL3_ROOT}/include")
target_link_libraries(fb96_app_lib PUBLIC snes_hw "${SDL3_ROOT}/lib/libSDL3.dll.a" ws2_32 winhttp comdlg32 shell32 gdi32)

# Compile Windows .rc (Icon + PerMonitorV2 Manifest + VersionInfo) using windres with space-safe flags
find_program(FB96_WINDRES NAMES windres x86_64-w64-mingw32-windres REQUIRED)
set(FB96_RES_OBJ "${CMAKE_BINARY_DIR}/fb96_res.obj")
add_custom_command(
    OUTPUT "${FB96_RES_OBJ}"
    COMMAND "${FB96_WINDRES}" --use-temp-file --preprocessor=cpp -O coff -i fb96.rc -o "${FB96_RES_OBJ}"
    WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/resources"
    DEPENDS "${CMAKE_SOURCE_DIR}/resources/fb96.rc"
            "${CMAKE_SOURCE_DIR}/resources/fb96.ico"
            "${CMAKE_SOURCE_DIR}/resources/fb96.manifest"
    COMMENT "Compiling Windows Icon, DPI Manifest & VersionInfo resources..."
)

# Primary Native Windows x64 Desktop Application (WIN32 GUI subsystem - zero terminal window!)
add_executable(fb96_port WIN32
    "${CMAKE_SOURCE_DIR}/src/main_sdl3.c"
    "${FB96_RES_OBJ}"
)
target_include_directories(fb96_port PRIVATE "${SDL3_ROOT}/include")
target_link_libraries(fb96_port PRIVATE fb96_recomp_core fb96_app_lib "${SDL3_ROOT}/lib/libSDL3.dll.a")
add_custom_command(TARGET fb96_port POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SDL3_ROOT}/bin/SDL3.dll" "$<TARGET_FILE_DIR:fb96_port>/SDL3.dll"
    COMMENT "Copying SDL3.dll next to fb96_port.exe"
)

# Native Windows x64 Installer Stub & Standalone Setup Package (BYOR compliant - zero ROM bytes)
add_executable(fb96_installer_stub WIN32
    "${CMAKE_SOURCE_DIR}/tools/installer/installer_win32.c"
    "${FB96_RES_OBJ}"
)
target_link_libraries(fb96_installer_stub PRIVATE comctl32 shell32 ole32 uuid gdi32 advapi32)

set(FB96_SETUP_EXE "${FB96_DIST_DIR}/FutebolBrasileiro96_Setup_x64.exe")
set(FB96_PORTABLE_DIR "${FB96_DIST_DIR}/FutebolBrasileiro96_Portable_x64")
add_custom_command(
    OUTPUT "${FB96_SETUP_EXE}"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${FB96_PORTABLE_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "$<TARGET_FILE:fb96_port>" "${FB96_PORTABLE_DIR}/fb96_port.exe"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SDL3_ROOT}/bin/SDL3.dll" "${FB96_PORTABLE_DIR}/SDL3.dll"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/README.md" "${FB96_PORTABLE_DIR}/README.md"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${CMAKE_SOURCE_DIR}/LICENCAS.md" "${FB96_PORTABLE_DIR}/LICENCAS.md"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_SOURCE_DIR}/tools/installer/pack_payload.py"
            --stub "$<TARGET_FILE:fb96_installer_stub>"
            --out  "${FB96_SETUP_EXE}"
            --file "fb96_port.exe=$<TARGET_FILE:fb96_port>"
            --file "SDL3.dll=${SDL3_ROOT}/bin/SDL3.dll"
            --file "README.md=${CMAKE_SOURCE_DIR}/README.md"
            --file "LICENCAS.md=${CMAKE_SOURCE_DIR}/LICENCAS.md"
    DEPENDS fb96_installer_stub fb96_port "${CMAKE_SOURCE_DIR}/tools/installer/pack_payload.py"
            "${CMAKE_SOURCE_DIR}/README.md" "${CMAKE_SOURCE_DIR}/LICENCAS.md"
    COMMENT "Building standalone Windows x64 Installer & Portable Folder in dist/ (BYOR)..."
)
add_custom_target(fb96_installer ALL DEPENDS "${FB96_SETUP_EXE}")

# Automated Test Suites
add_executable(fb96_tests "${CMAKE_SOURCE_DIR}/tests/test_pure_recomp.c")
target_link_libraries(fb96_tests PRIVATE fb96_recomp_core)

add_executable(fb96_app_tests "${CMAKE_SOURCE_DIR}/tests/test_desktop_app.c")
target_link_libraries(fb96_app_tests PRIVATE fb96_app_lib)
add_custom_command(TARGET fb96_app_tests POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SDL3_ROOT}/bin/SDL3.dll" "$<TARGET_FILE_DIR:fb96_app_tests>/SDL3.dll"
)

add_executable(fb96_regression "${CMAKE_SOURCE_DIR}/tests/test_match_regression.c")
target_link_libraries(fb96_regression PRIVATE fb96_recomp_core)

add_executable(fb96_local2p_tests "${CMAKE_SOURCE_DIR}/tests/test_local_2p.c")
target_link_libraries(fb96_local2p_tests PRIVATE fb96_recomp_core)

add_executable(fb96_p2p_tests "${CMAKE_SOURCE_DIR}/tests/test_p2p_netplay.c")
target_link_libraries(fb96_p2p_tests PRIVATE fb96_recomp_core fb96_app_lib)

enable_testing()
add_test(NAME pure_recomp_unit_tests COMMAND fb96_tests)
add_test(NAME desktop_app_module_tests COMMAND fb96_app_tests)
add_test(NAME full_match_regression COMMAND fb96_regression --rom "${FB96_ROM_PATH}")
add_test(NAME local_2p_multiplayer_tests COMMAND fb96_local2p_tests --rom "${FB96_ROM_PATH}")
add_test(NAME serverless_p2p_netplay_tests COMMAND fb96_p2p_tests --rom "${FB96_ROM_PATH}")
