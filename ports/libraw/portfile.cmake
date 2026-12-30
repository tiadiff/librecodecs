# Newer than the port of vcpkg. Since the last release, more than fifty mistakes with damaged files have been corrected,
# and the ways in which the latest cameras of Nikon and Sony compress their photos were added. To be replaced by the port
# of vcpkg when that has version 0.23.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO LibRaw/LibRaw
    REF b2065d21f2fa40c732d7b2eccb04ddf097366659
    SHA512 9533388578cc90d5483066fe6dcdf0ae5a1876974d60c5a1caa403d074c08ffc593a7f77e7000f28462f7efacaaa87480233159ec109d860d2b72725350e7657
    HEAD_REF master
)
file(COPY "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" DESTINATION "${SOURCE_PATH}")

vcpkg_cmake_configure(SOURCE_PATH "${SOURCE_PATH}")
vcpkg_cmake_install()
vcpkg_copy_pdbs()

# What has been left out does not have to be told to those who use the library.
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/libraw/libraw_types.h" "#ifdef LIBRAW_NODLL" "#if 1")
vcpkg_replace_string("${CURRENT_PACKAGES_DIR}/include/libraw/libraw_datastream.h" "#ifndef LIBRAW_NO_WINSOCK2" "#if 0")

vcpkg_install_copyright(
    COMMENT "LibRaw is used under the terms of the COMMON DEVELOPMENT AND DISTRIBUTION LICENSE (CDDL) Version 1.0."
    FILE_LIST "${SOURCE_PATH}/COPYRIGHT" "${SOURCE_PATH}/LICENSE.CDDL" "${SOURCE_PATH}/LICENSE.LGPL"
)
