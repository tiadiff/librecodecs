# ufbx is made to be put between the files of a program. This builds a library of the parts that we need: it plays no
# animations, opens no other files, and leaves the format OBJ to us.
cmake_minimum_required(VERSION 3.25)
project(ufbx LANGUAGES C)

add_library(ufbx STATIC ufbx.c)
target_compile_definitions(ufbx PRIVATE
    UFBX_MINIMAL
    UFBX_ENABLE_TESSELLATION
    UFBX_ENABLE_TRIANGULATION
    UFBX_NO_STDIO
)
target_compile_options(ufbx PRIVATE /W0)

install(TARGETS ufbx ARCHIVE DESTINATION lib)
install(FILES ufbx.h DESTINATION include)
