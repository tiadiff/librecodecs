# The branch for 9.1 on 25 December 2026, with 60 corrections since the release.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO FFmpeg/FFmpeg
    REF 6e8d12083321657c87c12cb0312bc865005d3683
    SHA512 a922595f2eca101a41956e477a657f3a2d13e5512fc1ff231f4da86718d5c9b4ce7e3b4a8a9201b7c579b4595948c686d2397185e5afc82aa69dbdf2e6757e03
    HEAD_REF release/9.1
    PATCHES
        # From the ffmpeg port of vcpkg (MIT): recognise cl.exe when it does not speak English.
        localized-msvc.patch
        # From FFmpeg itself: later corrections that are not in the branch yet. To be removed with the next version.
        later-corrections.patch
        # Our own: all parts of OpenEXR files, and all that can be stored with PIZ.
        exr.patch
        # Our own: no reading behind the end of Dolby Vision metadata.
        av1-metadata.patch
        # Our own: 4:2:2, 4:4:4 and 12 bits in HEVC on the graphics card.
        hevc-range-extensions.patch
        # Our own: no wrong pictures of HEVC when one refers to more others than the graphics card can know.
        hevc-references.patch
        # Our own: as much memory of the graphics card for HEVC as the film needs.
        hevc-surfaces.patch
        # Our own: the last columns of P010 pictures.
        swscale-last-columns.patch
        # Our own: films in JPEG 2000 several times as fast.
        jpeg2000-films.patch
        # From FFmpeg itself: formats that have come after 9.1. To be removed with the next version.
        later-formats.patch
        # The decoder for AC-4 that is being reviewed for FFmpeg: https://code.ffmpeg.org/FFmpeg/FFmpeg/pulls/26821
        ac4.patch
        # Our own: a decoder for DNxUncompressed, names in CAF files, all tracks of music from games, RealMedia files with
        # a chunk for every stream, which films in MP4 files have a lock, the length of EA CDATA and Shorten files, films of
        # the PlayStation at their own speed, and no end of the program because of damaged ADX files and recordings of FTR.
        own-formats.patch
        # Our own, until FFmpeg has something like it: AV2 with dav2d.
        av2.patch
)

if(SOURCE_PATH MATCHES " ")
    message(FATAL_ERROR "FFmpeg cannot be built in a path that contains spaces: ${SOURCE_PATH}")
endif()

include("${CMAKE_CURRENT_LIST_DIR}/components.cmake")

# --- Tools -------------------------------------------------------------------------------------------

vcpkg_find_acquire_program(NASM)
get_filename_component(NASM_DIR "${NASM}" DIRECTORY)
vcpkg_find_acquire_program(PKGCONFIG)
vcpkg_cmake_get_vars(cmake_vars_file)
include("${cmake_vars_file}")
get_filename_component(COMPILER_DIR "${VCPKG_DETECTED_CMAKE_C_COMPILER}" DIRECTORY)
vcpkg_acquire_msys(MSYS_ROOT)

# The compiler directory goes first: MSYS has a link.exe of its own.
vcpkg_add_to_path(PREPEND "${COMPILER_DIR}" "${NASM_DIR}" "${MSYS_ROOT}/usr/bin")

set(ENV{PKG_CONFIG_PATH} "${CURRENT_INSTALLED_DIR}/lib/pkgconfig")

# --- Options -----------------------------------------------------------------------------------------

set(ARCH_x64 x86_64)
set(ARCH_x86 x86_32)

set(OPTIONS
    --toolchain=msvc
    --target-os=win32
    --arch=${ARCH_${VCPKG_TARGET_ARCHITECTURE}}
    "--pkg-config='${PKGCONFIG}'"
    --pkg-config-flags=--static
    # Nothing is enabled unless it is listed below.
    --disable-everything
    --disable-autodetect
    --disable-programs
    --disable-doc
    --disable-debug
    --disable-network
    --disable-avdevice
    --disable-avfilter
    --enable-static
    --disable-shared
    --enable-runtime-cpudetect
    --enable-w32threads
    --enable-d3d11va
    --enable-zlib
    --enable-libdav1d
    --enable-libdav2d
    --enable-libopenmpt
    --enable-libgme
    # zconf.h would include unistd.h otherwise.
    --extra-cflags=-DHAVE_UNISTD_H=0
)

function(lc_enable kind)
    list(JOIN ARGN "," names)
    list(APPEND OPTIONS "--enable-${kind}=${names}")
    set(OPTIONS "${OPTIONS}" PARENT_SCOPE)
endfunction()

lc_enable(decoder ${LC_VIDEO_DECODERS} ${LC_AUDIO_DECODERS} ${LC_SUBTITLE_DECODERS} ${LC_PICTURE_DECODERS})
lc_enable(hwaccel ${LC_HWACCELS})
lc_enable(demuxer ${LC_DEMUXERS})
lc_enable(parser ${LC_PARSERS})
lc_enable(bsf ${LC_BITSTREAM_FILTERS})

# --- Build -------------------------------------------------------------------------------------------

function(lc_build config suffix install_prefix)
    set(BUILD_DIR "${CURRENT_BUILDTREES_DIR}/${TARGET_TRIPLET}-${suffix}")
    set(INSTALL_PREFIX "${install_prefix}")
    file(REMOVE_RECURSE "${BUILD_DIR}")
    file(MAKE_DIRECTORY "${BUILD_DIR}")

    # Compiler and linker flags come from the triplet, through response files because of quoting.
    set(c_flags "${VCPKG_COMBINED_C_FLAGS_${config}}")
    if(config STREQUAL "DEBUG")
        # FFmpeg relies on dead code elimination to link.
        string(REGEX REPLACE "(^| )[-/](RTC1|Od|Ob0)( |$)" " " c_flags "${c_flags}")
        string(APPEND c_flags " -O2")
    endif()
    file(WRITE "${BUILD_DIR}/cflags.rsp" "${c_flags}")
    file(WRITE "${BUILD_DIR}/ldflags.rsp" "${VCPKG_COMBINED_SHARED_LINKER_FLAGS_${config}}")
    set(ENV{CFLAGS} "@${BUILD_DIR}/cflags.rsp")
    set(ENV{LDFLAGS} "@${BUILD_DIR}/ldflags.rsp")

    list(JOIN OPTIONS " " CONFIGURE_OPTIONS)
    configure_file("${CMAKE_CURRENT_LIST_DIR}/build.sh.in" "${BUILD_DIR}/build.sh" @ONLY NEWLINE_STYLE UNIX)

    message(STATUS "Building ${TARGET_TRIPLET}-${suffix}")
    vcpkg_execute_required_process(
        COMMAND "${MSYS_ROOT}/usr/bin/bash.exe" --noprofile --norc ./build.sh
        WORKING_DIRECTORY "${BUILD_DIR}"
        LOGNAME "build-${TARGET_TRIPLET}-${suffix}"
        SAVE_LOG_FILES ffbuild/config.log
    )
endfunction()

lc_build(RELEASE rel "${CURRENT_PACKAGES_DIR}")
if(NOT VCPKG_BUILD_TYPE)
    lc_build(DEBUG dbg "${CURRENT_PACKAGES_DIR}/debug")
endif()

# --- Package -----------------------------------------------------------------------------------------

file(GLOB static_libraries "${CURRENT_PACKAGES_DIR}/lib/lib*.a" "${CURRENT_PACKAGES_DIR}/debug/lib/lib*.a")
foreach(library IN LISTS static_libraries)
    get_filename_component(directory "${library}" DIRECTORY)
    get_filename_component(name "${library}" NAME_WE)
    string(REGEX REPLACE "^lib" "" name "${name}")
    file(RENAME "${library}" "${directory}/${name}.lib")
endforeach()

file(REMOVE_RECURSE
    "${CURRENT_PACKAGES_DIR}/bin"
    "${CURRENT_PACKAGES_DIR}/debug/bin"
    "${CURRENT_PACKAGES_DIR}/debug/include"
    "${CURRENT_PACKAGES_DIR}/debug/share"
    "${CURRENT_PACKAGES_DIR}/share/ffmpeg"
    "${CURRENT_PACKAGES_DIR}/lib/pkgconfig"
    "${CURRENT_PACKAGES_DIR}/debug/lib/pkgconfig"
)

file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/ffmpeg-decoders-config.cmake"
     DESTINATION "${CURRENT_PACKAGES_DIR}/share/${PORT}")
vcpkg_install_copyright(FILE_LIST
    "${SOURCE_PATH}/LICENSE.md"
    "${SOURCE_PATH}/COPYING.LGPLv2.1"
)
