# LibRaw comes with makefiles for its own releases. This builds the library as we need it: without the network functions
# of Windows, which it only uses to turn numbers around, and without libraries for formats that others here know better.
cmake_minimum_required(VERSION 3.25)
project(libraw LANGUAGES CXX)

file(GLOB_RECURSE sources src/*.cpp)
# These stand in for parts that somebody leaves out. We have the parts.
list(FILTER sources EXCLUDE REGEX "_ph\\.cpp$")

add_library(raw STATIC ${sources})
target_include_directories(raw PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
target_compile_definitions(raw PRIVATE
    LIBRAW_NODLL
    LIBRAW_BUILDLIB
    LIBRAW_NO_WINSOCK2
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    NO_JPEG
    NO_LCMS
    ntohs=_byteswap_ushort
    htons=_byteswap_ushort
    htonl=_byteswap_ulong
    ntohl=_byteswap_ulong
    _CRT_SECURE_NO_WARNINGS
)
# Usually Windows comes with the network functions.
target_compile_options(raw PRIVATE /W0 /FIwindows.h)

install(TARGETS raw ARCHIVE DESTINATION lib)
install(DIRECTORY libraw DESTINATION include)
