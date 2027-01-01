# Builds a library that reads and writes models in the format Draco. Everything that has to do with files, materials,
# scenes and other languages is left out.
cmake_minimum_required(VERSION 3.25)
project(draco LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(parts attributes compression core mesh metadata point_cloud)
foreach(part IN LISTS parts)
    file(GLOB_RECURSE found CONFIGURE_DEPENDS "draco/${part}/*.cc")
    list(APPEND sources ${found})
endforeach()
list(FILTER sources EXCLUDE REGEX "_tests?\\.cc$|draco_test")

# What the build of Draco writes when nothing else is asked for
set(features "${CMAKE_CURRENT_BINARY_DIR}/include/draco/draco_features.h")
file(WRITE "${features}" "#pragma once
#define DRACO_POINT_CLOUD_COMPRESSION_SUPPORTED
#define DRACO_MESH_COMPRESSION_SUPPORTED
#define DRACO_NORMAL_ENCODING_SUPPORTED
#define DRACO_STANDARD_EDGEBREAKER_SUPPORTED
#define DRACO_PREDICTIVE_EDGEBREAKER_SUPPORTED
#define DRACO_BACKWARDS_COMPATIBILITY_SUPPORTED
#define DRACO_ATTRIBUTE_INDICES_DEDUPLICATION_SUPPORTED
#define DRACO_ATTRIBUTE_VALUES_DEDUPLICATION_SUPPORTED
")

add_library(draco STATIC ${sources})
target_include_directories(draco PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/include")
target_compile_options(draco PRIVATE /W0 /EHsc /utf-8)
target_compile_definitions(draco PRIVATE NOMINMAX _CRT_SECURE_NO_WARNINGS)

install(TARGETS draco ARCHIVE DESTINATION lib)
install(FILES "${features}" DESTINATION include/draco)
# How the numbers are compressed is nobody else's business.
foreach(part IN LISTS parts)
    install(DIRECTORY "draco/${part}" DESTINATION include/draco
        FILES_MATCHING PATTERN "*.h"
        PATTERN "compression/attributes" EXCLUDE
    )
endforeach()
