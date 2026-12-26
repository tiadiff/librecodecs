if(NOT TARGET lcms2::lcms2)
    get_filename_component(prefix "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    add_library(lcms2::lcms2 STATIC IMPORTED)
    set_target_properties(lcms2::lcms2 PROPERTIES
        IMPORTED_LOCATION "${prefix}/lib/lcms2.lib"
        INTERFACE_INCLUDE_DIRECTORIES "${prefix}/include"
    )
    unset(prefix)
endif()
