# Newer than the port of vcpkg, because 0.6.6 no longer reads outside of its memory in many damaged files, and with a patch
# for some more of them.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO libgme/game-music-emu
    REF "${VERSION}"
    SHA512 3359fe2524773cbb04986893d06f178f820fcc8ba93cec5cb824aebe9bf260c597e130e2ff9c900cf45cc3dc6ce520c812652e3313a6c86a74c6dc5d2b30b3e2
    HEAD_REF master
    PATCHES
        # Our own: damaged files with music do no harm, and that of the Super Nintendo fades out as slowly as it should.
        untrusted-files.patch
)

vcpkg_cmake_configure(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        -DGME_BUILD_SHARED=OFF
        -DGME_BUILD_STATIC=ON
        -DGME_BUILD_EXAMPLES=OFF
        -DGME_BUILD_TESTING=OFF
        # The sound chip of the Sega Genesis. The default is closer to it, but takes 30 times as long: a jump to the third
        # minute would last for ten seconds. The third choice is under the GPL.
        -DGME_YM2612_EMU=GENS
        # FFmpeg decompresses the files. The library would do it without a limit.
        -DGME_ZLIB=OFF
)

vcpkg_cmake_install()
vcpkg_copy_pdbs()
vcpkg_fixup_pkgconfig()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/debug/include")

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/license.txt" "${SOURCE_PATH}/gme/ext/LICENSE")
