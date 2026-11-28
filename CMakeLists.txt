cmake_minimum_required(VERSION 3.21)

# --- Toolchain -------------------------------------------------------------
# The Kuribo clang fork must be selected before project() so CMake uses it as
# the compiler. Its default target isn't hosted, so the usual compiler check
# (which links a test executable) can't succeed; we assert it works instead.
# CMAKE_SYSTEM_NAME=Generic marks this as a bare-metal cross build, which keeps
# CMake off the host-Windows toolchain path (no RC compiler, no MSVC probing).

set(CMAKE_SYSTEM_NAME Generic)
set(CMAKE_SYSTEM_PROCESSOR powerpc)

if(NOT DEFINED KURIBO_COMPILER_HOME)
    if(DEFINED ENV{KURIBO_COMPILER_HOME})
        set(KURIBO_COMPILER_HOME "$ENV{KURIBO_COMPILER_HOME}")
    else()
        set(KURIBO_COMPILER_HOME "${CMAKE_CURRENT_SOURCE_DIR}/toolchain")
    endif()
endif()
set(KURIBO_COMPILER_HOME "${KURIBO_COMPILER_HOME}" CACHE PATH "Kuribo clang toolchain directory")

if(CMAKE_HOST_WIN32)
    set(_kuribo_exe ".exe")
endif()
set(CMAKE_CXX_COMPILER "${KURIBO_COMPILER_HOME}/clang++${_kuribo_exe}")
set(CMAKE_CXX_COMPILER_WORKS TRUE)

project(susamune CXX)

# Header dependency tracking. The compiler is forced above and its check is
# skipped, so CMake never identifies it and leaves CMAKE_DEPFILE_FLAGS_CXX
# empty -- the Ninja rule asks for a depfile that the compile command is then
# never told to write, and *editing a header rebuilds nothing*. Spell the flags
# out (the fork is clang, so GCC-style).
set(CMAKE_DEPFILE_FLAGS_CXX "-MD -MT <DEP_TARGET> -MF <DEP_FILE>")

set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(CMAKE_GENERATOR MATCHES "Visual Studio")
    message(FATAL_ERROR "The Visual Studio generator is not supported. Configure with Ninja, e.g. `cmake -B build -G Ninja` or `cmake --preset default`.")
endif()

set(VENV_DIR "${CMAKE_SOURCE_DIR}/venv")
set(SUSAMUNE_PYTHON "" CACHE FILEPATH
    "Explicit Python runtime for Susamune build scripts")
if(SUSAMUNE_PYTHON)
    set(VENV_PYTHON "${SUSAMUNE_PYTHON}")
elseif(CMAKE_HOST_WIN32)
    set(VENV_PYTHON "${VENV_DIR}/Scripts/python.exe")
else()
    set(VENV_PYTHON "${VENV_DIR}/bin/python")
endif()
if(NOT EXISTS "${VENV_PYTHON}")
    message(FATAL_ERROR "Virtualenv not found at ${VENV_PYTHON}. Run `python setup_venv.py` first.")
endif()

# --- Options ---------------------------------------------------------------

# VERS is a list: one mod_<vers>.bin is built per entry and all of them are
# packaged into the single, version-agnostic launcher. The ISO/DOL pipeline
# (Dolphin development) can only target one disc at a time, so it follows the
# first entry -- VERS_PRIMARY below.
set(VERS "jp" CACHE STRING "Game versions to build mod binaries for (list: jp;us;pal)")
set(SUPPORTED_VERS jp us pal)
if(NOT VERS)
    message(FATAL_ERROR "VERS must name at least one of: ${SUPPORTED_VERS}")
endif()
foreach(_v IN LISTS VERS)
    if(NOT _v IN_LIST SUPPORTED_VERS)
        message(FATAL_ERROR "VERS entry '${_v}' is not one of: ${SUPPORTED_VERS}")
    endif()
endforeach()
list(GET VERS 0 VERS_PRIMARY)
string(TOUPPER "${VERS_PRIMARY}" VERS_PRIMARY_UPPER)

set(LAUNCHER_DEFAULT_SOURCE "di" CACHE STRING "Where to load the iso from by default in meta.xml")
set_property(CACHE LAUNCHER_DEFAULT_SOURCE PROPERTY STRINGS di sd usb)
if(LAUNCHER_VERSION STREQUAL "V1.2.0" OR
   LAUNCHER_VERSION STREQUAL "V2.3.0 Frame By Frame" OR
   LAUNCHER_VERSION STREQUAL "V2.3.1 Frame By Frame" OR
   LAUNCHER_VERSION STREQUAL "V2.3.2 Frame By Frame" OR
   LAUNCHER_VERSION STREQUAL "V2.3.3 Frame By Frame" OR
   LAUNCHER_VERSION STREQUAL "V2.1.1" OR
   LAUNCHER_VERSION STREQUAL "V2.2.0 \"The House Always Wins\"" OR
   LAUNCHER_VERSION STREQUAL "V2.0.0 \"Ghosts of Delfino\"" OR
   LAUNCHER_VERSION STREQUAL "V2.0.1 \"Ghosts of Delfino\"" OR
   LAUNCHER_VERSION STREQUAL "V2.0.2 \"Ghosts of Delfino\"" OR
   LAUNCHER_VERSION STREQUAL "V2.0.3 \"Ghosts of Delfino\"" OR
   LAUNCHER_VERSION MATCHES "^V2\\.0\\.0 Gate [0-9]+" OR
   LAUNCHER_VERSION MATCHES "^V2\\.0\\.0 .*Pre-release [0-9]+$" OR
   LAUNCHER_VERSION MATCHES "^V2\\.0\\.0 .*Release Candidate [0-9]+$" OR
   LAUNCHER_VERSION MATCHES "^V2\\.1\\.0 Pre-Release [0-9]+" OR
   LAUNCHER_VERSION MATCHES "^V2\\.1\\.0 Release Candidate [0-9]+" OR
   LAUNCHER_VERSION MATCHES "^V2\\.2\\.0 Pre-Release [0-9]+" OR
   LAUNCHER_VERSION MATCHES "^V2\\.2\\.0 Release Candidate [0-9]+" OR
   LAUNCHER_VERSION MATCHES "^V2\\.3\\.0 .*FOXTROT" OR
   LAUNCHER_VERSION MATCHES "^V2\\.3\\.0 .*Pre-release")
    unset(LAUNCHER_VERSION CACHE)
endif()
set(LAUNCHER_VERSION "3.0.0 Timewarp" CACHE STRING
    "Version shown in the packaged launcher meta.xml")

option(IS_EMULATOR "Target Dolphin (ON) instead of Wii/Nintendont (OFF)" OFF)
option(ENABLE_COMPRESSED_MOD "Pack the launcher image with V4 boot compression" OFF)
option(TIMEWARP_PINNED_LINK "Link audited cold code while preserving timer addresses" OFF)
option(TIMEWARP_SHARED_STORE "Enable the shared state store integration" OFF)
option(TIMEWARP_HEAP_GAP "Prototype canonical unused stage-heap bytes in snapshots" OFF)
option(TIMEWARP_QUICK_REPLAY "Prototype bounded Quick replacement replay" OFF)
option(SUSAMUNE_SAVE_PROBE "Private same-Wii 500 KiB save A/B probe" OFF)
option(MOONSHINE_MEMORY_TELEMETRY "Private read-only online memory monitor" OFF)
option(MOONSHINE_MEMORY_CAPTURE "Enable private allocation-map capture controls" OFF)
option(TIMEWARP_QF_MEMORY "Enable guarded extra ghost memory ownership" OFF)
option(TIMEWARP_QF_MEMORY_PILOT "Exercise claimed ghost memory with a known pattern" OFF)
option(MOONSHINE_GHOST_TRACE "Enable MSGT recording and replay" OFF)
option(MOONSHINE_GHOST_TRACE_CONTROL "Enable private remote trace controls" OFF)
option(TIMEWARP_UPPER_MENU_CODE "Use the admitted 32 KiB CPU-code prefix" OFF)
if(TIMEWARP_UPPER_MENU_CODE AND (NOT TIMEWARP_QF_MEMORY OR TIMEWARP_QF_MEMORY_PILOT))
    message(FATAL_ERROR "Upper code requires the guarded memory grant and forbids pattern writes")
endif()
option(MOONSHINE_MEMORY_MONITOR_ONLY "Limit private diagnostic launchers to PAL/US" OFF)
if(MOONSHINE_GHOST_TRACE AND (NOT TIMEWARP_QF_MEMORY OR TIMEWARP_QF_MEMORY_PILOT))
    message(FATAL_ERROR "MSGT needs admitted memory without the destructive pattern pilot")
endif()
if(TIMEWARP_QF_MEMORY_PILOT AND NOT TIMEWARP_QF_MEMORY)
    message(FATAL_ERROR "The QF memory pilot requires TIMEWARP_QF_MEMORY")
endif()
option(TIMEWARP_LIVE_RACING "Prototype nonblocking live racing transport" OFF)
if(SUSAMUNE_SAVE_PROBE AND (IS_EMULATOR OR NOT MOONSHINE_GHOST_TRACE OR NOT TIMEWARP_SHARED_STORE OR NOT TIMEWARP_QUICK_REPLAY OR TIMEWARP_QF_MEMORY_PILOT))
    message(FATAL_ERROR "Save probe requires native shared Quick states and admitted trace memory")
endif()
if(TIMEWARP_QUICK_REPLAY AND NOT TIMEWARP_SHARED_STORE)
    message(FATAL_ERROR "TIMEWARP_QUICK_REPLAY requires TIMEWARP_SHARED_STORE")
endif()
if(TIMEWARP_SHARED_STORE AND NOT TIMEWARP_PINNED_LINK)
    message(FATAL_ERROR "TIMEWARP_SHARED_STORE requires TIMEWARP_PINNED_LINK")
endif()
if(TIMEWARP_PINNED_LINK AND NOT ENABLE_COMPRESSED_MOD)
    message(FATAL_ERROR "TIMEWARP_PINNED_LINK requires ENABLE_COMPRESSED_MOD for cold-image transport")
endif()
option(VERIFY_TIMEWARP_TIMER "Check linked timer bytes against the protected release" OFF)
option(ENABLE_SAVESTATE_DBG "Enable savestate debug output" OFF)
option(ENABLE_MEM_DIAGNOSTICS "Enable the MEM1 safety overlay and canaries" OFF)
option(ENABLE_DEBUG_WARPS "Enable debug warp menu tabs and stage warping" OFF)
option(UPDATE_ISO_METADATA "Update ISO metadata (game code 01 -> 02, change picture, name, etc.)" OFF)
option(LAUNCHER_DISABLE_SUSAMUNE_PATCH "Disable the Susamune patch in the launcher kernel" OFF)
set(SUSAMUNE_LOADER_OPTIMIZATION "-Os" CACHE STRING
    "PPC loader optimization (default -Os; -O3 is the speed override)")
set_property(CACHE SUSAMUNE_LOADER_OPTIMIZATION PROPERTY STRINGS "-O3" "-Os")

set(ISO_CODE_jp GMSJ01)
set(ISO_CODE_us GMSE01)
set(ISO_CODE_pal GMSP01)
set(ISO_CODE "${ISO_CODE_${VERS_PRIMARY}}")

if(DEFINED ENV{SMS_ISO})
    set(_sms_iso_default "$ENV{SMS_ISO}")
else()
    set(_sms_iso_default "${CMAKE_SOURCE_DIR}/${ISO_CODE}.iso")
endif()
set(SMS_ISO "${_sms_iso_default}" CACHE FILEPATH "Source game ISO to patch")

set(LD_SCRIPT "${CMAKE_SOURCE_DIR}/maps/${VERS_PRIMARY}.ld")
set(MAP_FILE "${CMAKE_SOURCE_DIR}/maps/${VERS_PRIMARY}.map")

# --- Mod object ------------------------------------------------------------
# Compile the sources and partial-link (-r) them into a single relocatable
# object that the DOL patcher / bin packer later injects. One object per game
# version: the sources differ only by the SUSAMUNE_VERSION_* define, but that
# selects a whole MEM1 layout (addresses.hxx), so the versions cannot share a
# build directory.

file(GLOB MOD_SOURCES CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/src/*.cpp")
# Compression holds gameplay; keep its hot loops fast in the upper code span.
set_source_files_properties(src/state_codec.cpp src/state_crc.cpp PROPERTIES COMPILE_OPTIONS "-O2")
# C wrappers retain the normal source-ownership pipeline; upstream stays unmodified.
file(GLOB DOLPHIN_LWIP_SOURCES "${CMAKE_SOURCE_DIR}/src/dolphin_lwip_*.cpp")
set_source_files_properties(${DOLPHIN_LWIP_SOURCES} PROPERTIES COMPILE_OPTIONS
    "-x;c;-std=c99;-Wno-unused-command-line-argument")

if(NOT ENABLE_MEM_DIAGNOSTICS)
    list(REMOVE_ITEM MOD_SOURCES "${CMAKE_SOURCE_DIR}/src/mem_diagnostics.cpp")
endif()
if(NOT ENABLE_DEBUG_WARPS)
    list(REMOVE_ITEM MOD_SOURCES "${CMAKE_SOURCE_DIR}/src/debug_warp.cpp")
endif()

set(SHARED_FLAGS
    --target=powerpc-gecko-ibm-kuribo-eabi
    -Oz
    -Xclang
    -fmerge-functions
    -fno-exceptions
    -fno-rtti
    # `s8` in include/ is a typedef for plain `char`, which is unsigned on this
    # target; the game was built by CodeWarrior with `-char signed` (see the
    # decomp's configure.py), so its structs mean the signed byte.
    -fsigned-char
    -ffast-math
    -fpermissive
    -fno-unwind-tables
    -nodefaultlibs
    -nostdlib
    -fno-use-cxa-atexit
    -fno-c++-static-destructors
    -ffunction-sections
    -fdata-sections)

# LLVM saves r14-r31 one word at a time; CodeWarrior and the game use
# stmw/lmw for the same frame slots. Compile through assembly and fold those
# saves (scripts/ppc_multiple_words.py). Timer inputs and their anchors keep
# the compiler's own output.
set(CMAKE_CXX_COMPILE_OBJECT
    "\"${VENV_PYTHON}\" \"${CMAKE_SOURCE_DIR}/scripts/ppc_multiple_words.py\" <CMAKE_CXX_COMPILER> <DEFINES> <INCLUDES> <FLAGS> -o <OBJECT> -c <SOURCE>")
set_property(SOURCE ${MOD_SOURCES} APPEND PROPERTY OBJECT_DEPENDS
    "${CMAKE_SOURCE_DIR}/scripts/ppc_multiple_words.py")

function(susamune_add_mod_object vers)
    string(TOUPPER "${vers}" _upper)
    add_executable(susamune_obj_${vers} ${MOD_SOURCES})
    set_target_properties(susamune_obj_${vers} PROPERTIES
        OUTPUT_NAME susamune_pre_${vers}
        SUFFIX .o
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

    target_include_directories(susamune_obj_${vers} PRIVATE
        "${CMAKE_SOURCE_DIR}/include"
        "${CMAKE_SOURCE_DIR}/include/JSystem"
        "${CMAKE_SOURCE_DIR}/include/susamune/lwip_port"
        "${CMAKE_SOURCE_DIR}/vendor/lwip/src/include")

    target_compile_options(susamune_obj_${vers} PRIVATE
        ${SHARED_FLAGS}
        -nobuiltininc
        -nostdinc++
        -std=c++17
        -Werror
        -Wno-main
        -Wno-incompatible-library-redeclaration)

    target_compile_definitions(susamune_obj_${vers} PRIVATE
        IS_EMULATOR=$<BOOL:${IS_EMULATOR}>
        TIMEWARP_SHARED_STORE=$<BOOL:${TIMEWARP_SHARED_STORE}>
        TIMEWARP_HEAP_GAP=$<BOOL:${TIMEWARP_HEAP_GAP}>
        TIMEWARP_QUICK_REPLAY=$<BOOL:${TIMEWARP_QUICK_REPLAY}>
        SUSAMUNE_SAVE_PROBE=$<BOOL:${SUSAMUNE_SAVE_PROBE}>
        SUSAMUNE_SAVE_SPILL_EXPERIMENT=$<BOOL:${SUSAMUNE_SAVE_PROBE}>
        TIMEWARP_LIVE_RACING=$<BOOL:${TIMEWARP_LIVE_RACING}>
        MOONSHINE_MEMORY_TELEMETRY=$<BOOL:${MOONSHINE_MEMORY_TELEMETRY}>
        MOONSHINE_MEMORY_CAPTURE=$<BOOL:${MOONSHINE_MEMORY_CAPTURE}>
        MOONSHINE_GHOST_TRACE=$<BOOL:${MOONSHINE_GHOST_TRACE}>
        MOONSHINE_GHOST_TRACE_CONTROL=$<BOOL:${MOONSHINE_GHOST_TRACE_CONTROL}>
        TIMEWARP_QF_MEMORY=$<BOOL:${TIMEWARP_QF_MEMORY}>
        TIMEWARP_QF_MEMORY_PILOT=$<BOOL:${TIMEWARP_QF_MEMORY_PILOT}>
        ENABLE_SAVESTATE_DBG=$<BOOL:${ENABLE_SAVESTATE_DBG}>
        ENABLE_MEM_DIAGNOSTICS=$<BOOL:${ENABLE_MEM_DIAGNOSTICS}>
        ENABLE_DEBUG_WARPS=$<BOOL:${ENABLE_DEBUG_WARPS}>
        SUSAMUNE_VERSION_${_upper}=1)

    target_link_options(susamune_obj_${vers} PRIVATE ${SHARED_FLAGS} -fuse-ld=lld -Werror -r)
endfunction()

foreach(_v IN LISTS VERS)
    susamune_add_mod_object(${_v})
endforeach()

set(MOD_OBJ "$<TARGET_FILE:susamune_obj_${VERS_PRIMARY}>")

# --- Pipeline scripts (run from the venv) ----------------------------------

set(IN_ISO_DIR "${CMAKE_BINARY_DIR}/in_iso")
set(OUT_ISO_DIR "${CMAKE_BINARY_DIR}/out_iso")
set(IN_ISO_STAMP "${CMAKE_BINARY_DIR}/in_iso.stamp")
set(OUT_ISO_STAMP "${CMAKE_BINARY_DIR}/out_iso.stamp")
set(PATCHED_DOL "${CMAKE_BINARY_DIR}/main.dol")
set(GECKO_TXT "${CMAKE_BINARY_DIR}/moonshine.txt")
set(FINAL_ISO "${CMAKE_BINARY_DIR}/moonshine_${VERS_PRIMARY}.iso")
# One launcher for every disc revision -- the mod is no longer compiled into it.
set(LAUNCHER_ZIP "${CMAKE_BINARY_DIR}/moonshine_launcher.zip")

add_custom_command(
    OUTPUT "${IN_ISO_STAMP}"
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/extract_iso.py" "${SMS_ISO}" "${IN_ISO_DIR}"
    COMMAND "${CMAKE_COMMAND}" -E touch "${IN_ISO_STAMP}"
    DEPENDS "${SMS_ISO}" "${CMAKE_SOURCE_DIR}/scripts/extract_iso.py"
    COMMENT "Extracting ${SMS_ISO}"
    VERBATIM)

# The pristine extracted disc copied into a working directory that Dolphin can
# folder-boot (out_iso/root/sys/main.dol + out_iso/root/files/...). The heavy
# copy only reruns when the extraction changes; the `dol` target then drops the
# freshly patched main.dol on top each build (see below). This is what the
# former SCons `pre_iso` target did, and what the .vscode launch tasks expect.
add_custom_command(
    OUTPUT "${OUT_ISO_STAMP}"
    COMMAND "${CMAKE_COMMAND}" -E rm -rf "${OUT_ISO_DIR}/root"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory "${IN_ISO_DIR}/root" "${OUT_ISO_DIR}/root"
    COMMAND "${CMAKE_COMMAND}" -E touch "${OUT_ISO_STAMP}"
    DEPENDS "${IN_ISO_STAMP}"
    COMMENT "Populating out_iso for Dolphin folder-boot"
    VERBATIM)

# One mod_<vers>.bin per requested version: the linked blob plus the hook writes
# that realise it, in the format include/susamune/mod_bin.h describes. These are
# what the launcher ships and loads at runtime -- nothing about the mod is
# compiled into the launcher any more.
set(MOD_BINS "")
set(_mod_format v3)
if(ENABLE_COMPRESSED_MOD)
    set(_mod_format v4)
endif()
if(IS_EMULATOR)
    set(_timer_target emu)
else()
    set(_timer_target console)
endif()
foreach(_v IN LISTS VERS)
    set(_manifest "${CMAKE_BINARY_DIR}/susamune_manifest_${_v}.json")
    set(_bin "${CMAKE_BINARY_DIR}/mod_${_v}.bin")
    set(_manifest_script "${CMAKE_SOURCE_DIR}/scripts/link_mod.py")
    set(_manifest_args
        --obj "$<TARGET_FILE:susamune_obj_${_v}>"
        --linker-script "${CMAKE_SOURCE_DIR}/maps/${_v}.ld"
        --kuribo-home "${KURIBO_COMPILER_HOME}"
        --vers "${_v}" --out "${_manifest}" launcher)
    set(_pinned_dependencies "")
    set(_pinned_byproducts "")
    if(TIMEWARP_PINNED_LINK)
        set(_pinned_work "${CMAKE_BINARY_DIR}/pinned-link/${_v}")
        set(_manifest_script "${CMAKE_SOURCE_DIR}/scripts/link_pinned_mod.py")
        set(_manifest_args link
            --obj "$<TARGET_FILE:susamune_obj_${_v}>"
            --objects "${CMAKE_BINARY_DIR}"
            --kuribo-home "${KURIBO_COMPILER_HOME}"
            --vers "${_v}" --target "${_timer_target}"
            --work "${_pinned_work}"
            --elf "${CMAKE_BINARY_DIR}/susamune_${_v}.o"
            --out "${_manifest}")
        if(TIMEWARP_UPPER_MENU_CODE)
            list(APPEND _manifest_args --upper-menu-code)
            if(MOONSHINE_GHOST_TRACE)
                list(APPEND _manifest_args --trace-menu-code)
            endif()
        endif()
        set(_pinned_dependencies
            "${CMAKE_SOURCE_DIR}/scripts/link_pinned_mod.py"
            "${CMAKE_SOURCE_DIR}/scripts/pinned_source_sections.py"
            "${CMAKE_SOURCE_DIR}/scripts/pinned_header_constants.py"
            "${CMAKE_SOURCE_DIR}/scripts/pinned_menu_constants.py"
            "${CMAKE_SOURCE_DIR}/scripts/pinned_string_atoms.py"
            "${CMAKE_SOURCE_DIR}/scripts/pinned_numeric_protection.py"
            "${CMAKE_SOURCE_DIR}/scripts/pinned_menu_tables.py"
            "${CMAKE_SOURCE_DIR}/scripts/pinned_cold_extensions.py"
            "${CMAKE_SOURCE_DIR}/scripts/timewarp_cold_cluster.py"
            "${CMAKE_SOURCE_DIR}/scripts/timewarp_linked_budget.py"
            "${CMAKE_SOURCE_DIR}/scripts/timewarp_timer_guard.py"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-pinned-layout.json"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-pinned-source-owners.json"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-pinned-merge-sources.json"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-pinned-numeric-pools.json"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-pinned-menu-constants.json"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-pinned-string-atoms.json"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-timer-baseline.json")
        set(_pinned_byproducts "${CMAKE_BINARY_DIR}/susamune_${_v}.o"
            "${_pinned_work}/cold-${_v}.bin" "${_pinned_work}/menu-code-${_v}.bin" "${_pinned_work}/menu-code-low-${_v}.bin" "${_pinned_work}/receipt.json")
    endif()
    add_custom_command(
        OUTPUT "${_manifest}"
        BYPRODUCTS ${_pinned_byproducts}
        COMMAND "${VENV_PYTHON}" "${_manifest_script}" ${_manifest_args}
        DEPENDS susamune_obj_${_v} "${CMAKE_SOURCE_DIR}/maps/${_v}.ld"
                "${CMAKE_SOURCE_DIR}/scripts/patches.py"
                "${CMAKE_SOURCE_DIR}/scripts/link_mod.py"
                "${CMAKE_SOURCE_DIR}/scripts/dol_c_kit/devkit_tools.py"
                "${CMAKE_SOURCE_DIR}/include/susamune/mod_bin.h"
                "${CMAKE_SOURCE_DIR}/include/susamune/mem2_map.h" ${_pinned_dependencies}
        COMMENT "Generating ${_v} mod manifest"
        VERBATIM)
    set(_timer_check "")
    set(_timer_dependencies "")
    if(VERIFY_TIMEWARP_TIMER OR ENABLE_COMPRESSED_MOD OR TIMEWARP_PINNED_LINK)
        set(_timer_check COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/timewarp_timer_guard.py"
            verify --build "${CMAKE_BINARY_DIR}" --target "${_timer_target}" --regions "${_v}")
        set(_timer_dependencies "${CMAKE_SOURCE_DIR}/scripts/timewarp_timer_guard.py"
            "${CMAKE_SOURCE_DIR}/doc/timewarp-timer-baseline.json")
    endif()
    add_custom_command(
        OUTPUT "${_bin}"
        ${_timer_check}
        COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/gen_mod_bin.py"
            "${_manifest}" -o "${_bin}" --format "${_mod_format}"
        DEPENDS "${_manifest}" "${CMAKE_SOURCE_DIR}/scripts/gen_mod_bin.py"
                "${CMAKE_SOURCE_DIR}/scripts/mod_transport.py" ${_timer_dependencies} ${_pinned_byproducts}
                "${CMAKE_SOURCE_DIR}/include/susamune/mod_bin.h"
                "${CMAKE_SOURCE_DIR}/include/susamune/mem2_map.h"
        COMMENT "Packing mod_${_v}.bin"
        VERBATIM)
    list(APPEND MOD_BINS "${_bin}")
endforeach()
add_custom_target(mod_bins ALL DEPENDS ${MOD_BINS})

if(IS_EMULATOR AND TIMEWARP_LIVE_RACING)
    file(GLOB_RECURSE _native_inputs CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/native/dolphin_https/*"
        "${CMAKE_SOURCE_DIR}/vendor/lwip/src/*"
        "${CMAKE_SOURCE_DIR}/launcher/third_party/bearssl/*"
        "${CMAKE_SOURCE_DIR}/include/susamune/lwip_port/*")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_SOURCE_DIR}/scripts/build_dolphin_https.py")
    execute_process(COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/build_dolphin_https.py" --list-inputs
        OUTPUT_VARIABLE _native_shared_inputs OUTPUT_STRIP_TRAILING_WHITESPACE
        COMMAND_ERROR_IS_FATAL ANY)
    set(_native_image "${CMAKE_BINARY_DIR}/dolphin-native/image.bin")
    add_custom_command(OUTPUT "${_native_image}"
        COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/build_dolphin_https.py"
            --output "${CMAKE_BINARY_DIR}/dolphin-native"
        DEPENDS ${_native_inputs} ${_native_shared_inputs} ${DOLPHIN_LWIP_SOURCES}
            "${CMAKE_SOURCE_DIR}/scripts/build_dolphin_https.py"
        COMMENT "Building native Dolphin TCP and HTTPS services" VERBATIM)
    add_custom_target(dolphin_native DEPENDS "${_native_image}")
    add_dependencies(mod_bins dolphin_native)
endif()


set(JAPANESE_UI_ASSET "${CMAKE_BINARY_DIR}/ja_ui.bin")
set(JAPANESE_UI_INPUTS
    "${CMAKE_SOURCE_DIR}/scripts/gen_japanese_ui.py"
    "${CMAKE_SOURCE_DIR}/data/japanese_ui.tsv"
    "${CMAKE_SOURCE_DIR}/data/fonts/droid-japanese.yay"
    "${CMAKE_SOURCE_DIR}/data/fonts/droid-japanese-codepoints.json"
    "${CMAKE_SOURCE_DIR}/data/fonts/noto-japanese-supplement.json")
add_custom_command(OUTPUT "${JAPANESE_UI_ASSET}"
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/gen_japanese_ui.py" "${JAPANESE_UI_ASSET}"
    DEPENDS ${JAPANESE_UI_INPUTS}
    COMMENT "Building Japanese UI catalogue and font subset" VERBATIM)
add_custom_target(japanese_ui ALL DEPENDS "${JAPANESE_UI_ASSET}")

# Release builds can emit standard BPS patches without possessing retail ISOs.
# The checked-in layouts contain only offsets and CRCs; each mod manifest
# supplies the newly linked code and concrete hook words.
if(IS_EMULATOR AND UPDATE_ISO_METADATA)
    message(STATUS "The source-free BPS keeps retail ISO metadata; use the ISO target for UPDATE_ISO_METADATA")
elseif(IS_EMULATOR)
    set(EMULATOR_BPS_FILES "")
    foreach(_v IN LISTS VERS)
        set(_layout "${CMAKE_SOURCE_DIR}/data/iso_layout_${_v}.json")
        set(_bps "${CMAKE_BINARY_DIR}/moonshine_${_v}.bps")
        if(EXISTS "${_layout}")
            add_custom_command(
                OUTPUT "${_bps}"
                COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/gen_iso_bps.py" build
                    --layout "${_layout}"
                    --mod-manifest "${CMAKE_BINARY_DIR}/susamune_manifest_${_v}.json"
                    --output "${_bps}"
                    --ui-language en
                DEPENDS "${CMAKE_BINARY_DIR}/susamune_manifest_${_v}.json"
                        "${_layout}"
                        "${CMAKE_SOURCE_DIR}/scripts/gen_iso_bps.py"
                        "${CMAKE_SOURCE_DIR}/scripts/patches.py"
                        "${CMAKE_SOURCE_DIR}/scripts/gen_japanese_ui.py"
                COMMENT "Building source-free ${_v} emulator BPS"
                VERBATIM)
            list(APPEND EMULATOR_BPS_FILES "${_bps}")
            if(_v STREQUAL "jp")
                set(_ja_bps "${CMAKE_BINARY_DIR}/moonshine_jp_ja.bps")
                add_custom_command(
                    OUTPUT "${_ja_bps}"
                    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/gen_iso_bps.py" build
                        --layout "${_layout}"
                        --mod-manifest "${CMAKE_BINARY_DIR}/susamune_manifest_jp.json"
                        --output "${_ja_bps}"
                        --ui-language ja
                    DEPENDS "${CMAKE_BINARY_DIR}/susamune_manifest_jp.json"
                            "${_layout}"
                            "${CMAKE_SOURCE_DIR}/scripts/gen_iso_bps.py"
                            "${CMAKE_SOURCE_DIR}/scripts/patches.py"
                            ${JAPANESE_UI_INPUTS}
                    COMMENT "Building separate Japanese-menu JP emulator BPS"
                    VERBATIM)
                add_custom_target(emulator_patches_japanese DEPENDS "${_ja_bps}")
            endif()
        else()
            message(STATUS "No source-free BPS layout for ${_v}; skipping its emulator patch")
        endif()
    endforeach()
    if(EMULATOR_BPS_FILES)
        add_custom_target(emulator_patches DEPENDS ${EMULATOR_BPS_FILES})
    endif()
endif()

# Patches main.dol and installs it into out_iso so Dolphin folder-boot (and the
# .vscode tasks) always run the current build without needing the `iso` target.
set(_pinned_export_guard "")
if(TIMEWARP_PINNED_LINK)
    set(_pinned_export_guard
        COMMAND "${CMAKE_COMMAND}" -E echo "Pinned DOL/Gecko export requires the cold-image early-copy path; use mod_bins for transport validation."
        COMMAND "${CMAKE_COMMAND}" -E false)
endif()
add_custom_command(
    OUTPUT "${PATCHED_DOL}"
    ${_pinned_export_guard}
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/link_mod.py"
        --obj "${MOD_OBJ}"
        --linker-script "${LD_SCRIPT}"
        --kuribo-home "${KURIBO_COMPILER_HOME}"
        --vers "${VERS_PRIMARY}"
        --in-dol "${IN_ISO_DIR}/root/sys/main.dol"
        --out "${PATCHED_DOL}"
        patch_dol
    COMMAND "${CMAKE_COMMAND}" -E copy "${PATCHED_DOL}" "${OUT_ISO_DIR}/root/sys/main.dol"
    DEPENDS susamune_obj_${VERS_PRIMARY} "${IN_ISO_STAMP}" "${OUT_ISO_STAMP}" "${LD_SCRIPT}"
            "${CMAKE_SOURCE_DIR}/scripts/patches.py"
            "${CMAKE_SOURCE_DIR}/scripts/link_mod.py"
            "${CMAKE_SOURCE_DIR}/scripts/dol_c_kit/devkit_tools.py"
            "${CMAKE_SOURCE_DIR}/include/susamune/mod_bin.h"
            "${CMAKE_SOURCE_DIR}/include/susamune/mem2_map.h"
    COMMENT "Patching main.dol"
    VERBATIM)
add_custom_target(dol DEPENDS "${PATCHED_DOL}")

# NOTE: gecko code target is currently broken, it doesn't seem to work in-game. But it is left here anyway.
add_custom_command(
    OUTPUT "${GECKO_TXT}"
    ${_pinned_export_guard}
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/link_mod.py"
        --obj "${MOD_OBJ}"
        --linker-script "${LD_SCRIPT}"
        --kuribo-home "${KURIBO_COMPILER_HOME}"
        --vers "${VERS_PRIMARY}"
        --out "${GECKO_TXT}"
        gecko
    DEPENDS susamune_obj_${VERS_PRIMARY} "${LD_SCRIPT}"
            "${CMAKE_SOURCE_DIR}/scripts/patches.py"
            "${CMAKE_SOURCE_DIR}/scripts/link_mod.py"
            "${CMAKE_SOURCE_DIR}/scripts/dol_c_kit/devkit_tools.py"
            "${CMAKE_SOURCE_DIR}/include/susamune/mod_bin.h"
            "${CMAKE_SOURCE_DIR}/include/susamune/mem2_map.h"
    COMMENT "Generating Gecko code list"
    VERBATIM)
add_custom_target(gecko DEPENDS "${GECKO_TXT}")

add_custom_command(
    OUTPUT "${FINAL_ISO}"
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/build_iso.py"
        --update-metadata "${UPDATE_ISO_METADATA}"
        --in-iso "${IN_ISO_DIR}"
        --out-iso "${OUT_ISO_DIR}"
        --vers "${VERS_PRIMARY}"
        --dol "${PATCHED_DOL}"
        --output "${FINAL_ISO}"
    DEPENDS "${PATCHED_DOL}" "${IN_ISO_STAMP}"
            "${CMAKE_SOURCE_DIR}/scripts/build_iso.py"
    COMMENT "Building ${FINAL_ISO}"
    VERBATIM)
add_custom_target(iso DEPENDS "${FINAL_ISO}")

# The launcher (custom Nintendont) is a CMake super-build under launcher/. It's a
# separate build tree because it spans three cross toolchains (devkitARM,
# devkitPPC, devkitPPC+libogc) that CMake can't mix with the Kuribo clang used
# here. We drive it as an ExternalProject.
#
# The launcher does not embed the blobs or hook writes; they remain runtime
# mod_<vers>.bin files. Its displayed build checksum does fingerprint those
# files, so their final bytes must exist before the otherwise-generic launcher.
include(ExternalProject)

string(REPLACE ";" "|" _mod_bins_arg "${MOD_BINS}")

set(BUILD_ID_HEADER
    "${CMAKE_BINARY_DIR}/launcher/shared/gen/susamune_build_id.h")
add_custom_command(
    OUTPUT "${BUILD_ID_HEADER}"
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/gen_build_id.py"
        --output "${BUILD_ID_HEADER}" ${MOD_BINS}
    DEPENDS ${MOD_BINS} "${CMAKE_SOURCE_DIR}/scripts/gen_build_id.py"
    COMMENT "Generating launcher mod checksum"
    VERBATIM)
add_custom_target(launcher_build_id DEPENDS "${BUILD_ID_HEADER}")

ExternalProject_Add(nintendont_launcher
    SOURCE_DIR "${CMAKE_SOURCE_DIR}/launcher"
    BINARY_DIR "${CMAKE_BINARY_DIR}/launcher"
    CMAKE_GENERATOR "${CMAKE_GENERATOR}"
    LIST_SEPARATOR |
    CMAKE_ARGS
        "-DCMAKE_MAKE_PROGRAM=${CMAKE_MAKE_PROGRAM}"
        "-DLAUNCHER_PYTHON=${VENV_PYTHON}"
        "-DLAUNCHER_SCRIPTS_DIR=${CMAKE_SOURCE_DIR}/scripts"
        "-DSUSAMUNE_MOD_BINS=${_mod_bins_arg}"
        "-DSUSAMUNE_JAPANESE_UI=${JAPANESE_UI_ASSET}"
        "-DLAUNCHER_OUTPUT_ZIP=${LAUNCHER_ZIP}"
        "-DLAUNCHER_DEFAULT_SOURCE=${LAUNCHER_DEFAULT_SOURCE}"
        "-DLAUNCHER_VERSION=${LAUNCHER_VERSION}"
        "-DLAUNCHER_TEST_LOG="
        "-DLAUNCHER_PATTERN_TEST_LOG="
        "-DLAUNCHER_CHANGELOG=${CMAKE_SOURCE_DIR}/doc/timewarp-test-build.md"
        "-DLAUNCHER_DISABLE_SUSAMUNE_PATCH=${LAUNCHER_DISABLE_SUSAMUNE_PATCH}"
        "-DTIMEWARP_LIVE_RACING=${TIMEWARP_LIVE_RACING}"
        "-DMOONSHINE_GHOST_TRACE=${MOONSHINE_GHOST_TRACE}"
        "-DMOONSHINE_LOADING_DIAGNOSTICS=${MOONSHINE_MEMORY_TELEMETRY}"
        "-DMOONSHINE_MEMORY_MONITOR_ONLY=${MOONSHINE_MEMORY_MONITOR_ONLY}"
        "-DSUSAMUNE_LOADER_OPTIMIZATION:STRING=${SUSAMUNE_LOADER_OPTIMIZATION}"
    DEPENDS mod_bins launcher_build_id japanese_ui
    BUILD_ALWAYS ON
    INSTALL_COMMAND ""
    USES_TERMINAL_CONFIGURE ON
    USES_TERMINAL_BUILD ON
    EXCLUDE_FROM_ALL TRUE)

add_custom_target(launcher DEPENDS nintendont_launcher)

# Regenerate the checked-in linker script from the CodeWarrior map. Run on
# demand (`cmake --build build --target regen_ld`) after the map changes.
add_custom_target(regen_ld
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/map_to_ld.py" "${MAP_FILE}" "${LD_SCRIPT}"
    COMMENT "Regenerating ${LD_SCRIPT} from ${MAP_FILE}"
    VERBATIM)

add_custom_target(regen_all_ld
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/map_to_ld.py"
        "${CMAKE_SOURCE_DIR}/maps/jp.map" "${CMAKE_SOURCE_DIR}/maps/jp.ld"
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/map_to_ld.py"
        "${CMAKE_SOURCE_DIR}/maps/us.map" "${CMAKE_SOURCE_DIR}/maps/us.ld"
    COMMAND "${VENV_PYTHON}" "${CMAKE_SOURCE_DIR}/scripts/map_to_ld.py"
        "${CMAKE_SOURCE_DIR}/maps/pal.map" "${CMAKE_SOURCE_DIR}/maps/pal.ld"
    COMMENT "Regenerating linker scripts for all supported versions"
    VERBATIM)
