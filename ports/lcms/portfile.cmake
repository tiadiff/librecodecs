# Like the port of vcpkg (MIT), which still has version 2.19.1. That has mistakes with damaged colour profiles, and they
# can be in any picture. To be removed when vcpkg has this version.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO mm2/Little-CMS
    REF "lcms${VERSION}"
    SHA512 3e63d632d3a49ee155fc7520b8e6355c35befefba6e0091df193074401ad3dbd73461fe3265ed0955c25f8818ae496ea2895e4df2c29a724bb0f0ee810a5680c
    HEAD_REF master
)

vcpkg_configure_meson(
    SOURCE_PATH "${SOURCE_PATH}"
    OPTIONS
        # These are not under the MIT License, or programs.
        -Dfastfloat=false
        -Dthreaded=false
        -Dutils=false
)
vcpkg_install_meson()
vcpkg_fixup_pkgconfig()

file(REMOVE_RECURSE "${CURRENT_PACKAGES_DIR}/share/man" "${CURRENT_PACKAGES_DIR}/debug/share")
file(INSTALL "${CMAKE_CURRENT_LIST_DIR}/lcms2-config.cmake" DESTINATION "${CURRENT_PACKAGES_DIR}/share/lcms2")
vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
