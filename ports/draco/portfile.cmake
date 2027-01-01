# The port of vcpkg also builds the programs of Draco, and the names of its object files are so long that Windows refuses
# them in most folders. This one only builds what reads and writes the format.
vcpkg_from_github(
    OUT_SOURCE_PATH SOURCE_PATH
    REPO google/draco
    REF "${VERSION}"
    SHA512 32209bdfa9ad350a8a037b23fba3da7957f72e2f3ece9b948eaa4e4da3489e308b7432c7509f89d1d2e5778a30cce3aba9cdbfa81059063c2a24d246f03a08c9
    HEAD_REF main
)
# The names of some of its files are nearly too long as well, so they need a folder with a short one.
set(SHORT_PATH "${CURRENT_BUILDTREES_DIR}/s")
file(REMOVE_RECURSE "${SHORT_PATH}")
file(COPY "${SOURCE_PATH}/src/draco" "${CMAKE_CURRENT_LIST_DIR}/CMakeLists.txt" DESTINATION "${SHORT_PATH}")

vcpkg_cmake_configure(SOURCE_PATH "${SHORT_PATH}")
vcpkg_cmake_install()
vcpkg_copy_pdbs()

vcpkg_install_copyright(FILE_LIST "${SOURCE_PATH}/LICENSE")
