# x64, static CRT, static libraries: the codec DLL must not depend on anything the host process may
# also have loaded in a different version. Only the release flavour is built, also for debug builds.
set(VCPKG_TARGET_ARCHITECTURE x64)
set(VCPKG_CRT_LINKAGE static)
set(VCPKG_LIBRARY_LINKAGE static)
set(VCPKG_BUILD_TYPE release)

# Control Flow Guard: this code parses untrusted files inside other processes.
set(VCPKG_C_FLAGS "/guard:cf")
set(VCPKG_CXX_FLAGS "/guard:cf")
