# Provides FFmpeg::decoders: the static FFmpeg libraries together with everything they need to link.
include(CMakeFindDependencyMacro)
find_dependency(ZLIB)

get_filename_component(_ffd_root "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)

if(NOT TARGET FFmpeg::decoders)
    add_library(FFmpeg::decoders INTERFACE IMPORTED)
    set_target_properties(FFmpeg::decoders PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "${_ffd_root}/include")

    # Order matters for static linking: users before the libraries they use.
    foreach(_ffd_name IN ITEMS avformat avcodec swresample swscale avutil dav1d dav2d gme openmpt vorbisfile vorbis ogg
            mpg123)
        find_library(FFD_${_ffd_name}_LIBRARY NAMES ${_ffd_name} PATHS "${_ffd_root}/lib" NO_DEFAULT_PATH REQUIRED)
        mark_as_advanced(FFD_${_ffd_name}_LIBRARY)
        target_link_libraries(FFmpeg::decoders INTERFACE "${FFD_${_ffd_name}_LIBRARY}")
    endforeach()

    target_link_libraries(FFmpeg::decoders INTERFACE ZLIB::ZLIB bcrypt ole32 shlwapi user32)
endif()

unset(_ffd_root)
