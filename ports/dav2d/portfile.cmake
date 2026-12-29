# Made like the port of vcpkg (MIT) for dav1d, which is from the same people. Version 0.0.1 is older than the final
# specification of AV2, and there is no newer one yet. So this is the state of 22 December 2026.
vcpkg_from_gitlab(
    GITLAB_URL https://code.videolan.org
    OUT_SOURCE_PATH SOURCE_PATH
    REPO videolan/dav2d
    REF 293407c3042636831bc246392bde470ed79307ce
    SHA512 4a950a813cdd839fec991ae61970af2ca5c8349d1cd850a652c407fdb9b65d410a6adaca588b2af06b8086738442d5cfce84a7f31b3e6c8f6660638a74e1b883
    HEAD_REF main
)

# There is no assembly for 32 bits.
if(VCPKG_TARGET_ARCHITECTURE STREQUAL "x64")
    vcpkg_find_acquire_program(NASM)
    get_filename_component(NASM_DIR "${NASM}" DIRECTORY)
    vcpkg_add_to_path("${NASM_DIR}")
endif()

vcpkg_configure_meson(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        --default-library=static
        -Denable_tests=false
        -Denable_tools=false
)
vcpkg_install_meson()
vcpkg_fixup_pkgconfig()

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/COPYING" "${SOURCE_PATH}/src/ext/x86/x86inc.asm")
