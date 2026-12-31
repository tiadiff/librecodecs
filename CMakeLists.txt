cmake_minimum_required(VERSION 3.25)

option(LIBRECODECS_BUILD_TESTS "Build the test suite" ON)
option(LIBRECODECS_WARNINGS_AS_ERRORS "Treat compiler warnings as errors" OFF)

if(LIBRECODECS_BUILD_TESTS)
    list(APPEND VCPKG_MANIFEST_FEATURES "tests")
endif()

# Static libraries can only be linked by the toolset that built them, or a newer one. When several
# versions of Visual Studio are installed, vcpkg would pick the latest one; make it use ours instead.
if(DEFINED ENV{VSINSTALLDIR} AND NOT DEFINED ENV{VCPKG_VISUAL_STUDIO_PATH})
    string(REGEX REPLACE "[/\\]+$" "" _vs_path "$ENV{VSINSTALLDIR}")
    set(ENV{VCPKG_VISUAL_STUDIO_PATH} "${_vs_path}")
endif()

# The version is in one place only.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS vcpkg.json)
file(READ vcpkg.json manifest)
string(JSON LC_VERSION GET "${manifest}" version)
# The text shown to users includes the pre-release label; CMake and WIC need numeric components only.
string(REGEX REPLACE "-.*$" "" numeric_version "${LC_VERSION}")
set(LC_FILE_FLAGS 0)
if(NOT LC_VERSION STREQUAL numeric_version)
    set(LC_FILE_FLAGS VS_FF_PRERELEASE)
endif()

project(LibreCodecs
    VERSION ${numeric_version}
    DESCRIPTION "Open source codec pack for Windows"
    HOMEPAGE_URL "https://github.com/tiadiff/librecodecs-HEVC_HEIC_AV1_MPEG2_DTS"
    LANGUAGES CXX RC
)

# Only the public name changes. Keep file names, installation paths and registry keys stable across upgrades.
set(LC_PRODUCT_NAME "HEVC, HEIC, & More LibreCodec")

if(NOT MSVC)
    message(FATAL_ERROR "LibreCodecs needs the Microsoft C++ compiler.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded") # like the dependencies, in every configuration
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")

find_package(ffmpeg-decoders CONFIG REQUIRED)
find_package(lcms2 CONFIG REQUIRED)
find_package(LibArchive REQUIRED)
find_package(lunasvg CONFIG REQUIRED)
find_package(meshoptimizer CONFIG REQUIRED)
find_package(wil CONFIG REQUIRED)
find_package(zstd CONFIG REQUIRED)

find_path(LIBRECODECS_BCDEC bcdec.h REQUIRED)
find_path(LIBRECODECS_DRACO draco/compression/decode.h REQUIRED)
find_library(LIBRECODECS_DRACO_LIBRARY draco REQUIRED)
find_path(LIBRECODECS_LIBRAW libraw/libraw.h REQUIRED)
find_library(LIBRECODECS_LIBRAW_LIBRARY raw REQUIRED)
find_path(LIBRECODECS_UFBX ufbx.h REQUIRED)
find_library(LIBRECODECS_UFBX_LIBRARY ufbx REQUIRED)

# libjxl does not come with a description for CMake. The libraries it needs follow those that need them.
add_library(lc_jxl INTERFACE)
foreach(name IN ITEMS jxl jxl_threads jxl_cms hwy brotlidec brotlicommon)
    find_library(LIBRECODECS_${name}_LIBRARY ${name} REQUIRED)
    target_link_libraries(lc_jxl INTERFACE "${LIBRECODECS_${name}_LIBRARY}")
endforeach()
target_link_libraries(lc_jxl INTERFACE lcms2::lcms2)

# --- Options shared by all targets --------------------------------------------------------------------

add_library(lc_options INTERFACE)
target_compile_definitions(lc_options INTERFACE
    UNICODE _UNICODE
    WINVER=0x0A00 _WIN32_WINNT=0x0A00 NTDDI_VERSION=NTDDI_WIN10_RS5
    LIBRECODECS_VERSION="${LC_VERSION}"
    LIBRECODECS_NUMERIC_VERSION="${PROJECT_VERSION}"
    # The debug runtime is not used, see CMAKE_MSVC_RUNTIME_LIBRARY.
    $<$<CONFIG:Debug>:_ITERATOR_DEBUG_LEVEL=0>
)
target_compile_options(lc_options INTERFACE
    /W4 /permissive- /utf-8 /Zc:__cplusplus /Zc:preprocessor /Zc:inline /EHsc /MP
    /guard:cf /sdl
    $<$<BOOL:${LIBRECODECS_WARNINGS_AS_ERRORS}>:/WX>
    # In 32-bit code, the optimizer of the first compilers of Visual Studio 2026 loses a part of some loops. This turns
    # off the step in which that happens.
    $<$<AND:$<EQUAL:${CMAKE_SIZEOF_VOID_P},4>,$<VERSION_GREATER_EQUAL:$<CXX_COMPILER_VERSION>,19.52>>:/d2ssa-cfg-jt->
)
target_link_options(lc_options INTERFACE
    /guard:cf /DYNAMICBASE /NXCOMPAT
    $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},8>:/HIGHENTROPYVA>
    $<$<EQUAL:${CMAKE_SIZEOF_VOID_P},4>:/SAFESEH:NO>
    # Look for imported libraries in System32 only, not next to the program that loads the codecs.
    /DEPENDENTLOADFLAG:0x800
    /DEBUG:FULL $<$<CONFIG:Release>:/OPT:REF /OPT:ICF>
)

# Describes a file in the properties dialog of Explorer.
function(lc_add_version_info target LC_FILE_NAME LC_FILE_TYPE LC_FILE_DESCRIPTION)
    set(version_file "${CMAKE_CURRENT_BINARY_DIR}/${target}-version.rc")
    configure_file(src/version.rc.in "${version_file}" @ONLY)
    target_sources(${target} PRIVATE "${version_file}")
endfunction()

# Compiles a function of an .hlsl file to a header with an array of the same name, which begins with a k.
find_program(LIBRECODECS_FXC fxc REQUIRED
    HINTS "$ENV{WindowsSdkVerBinPath}/x64" "$ENV{WindowsSdkVerBinPath}/x86"
    DOC "The shader compiler of the Windows SDK"
)
function(lc_add_shader target source profile entry)
    set(header "${CMAKE_CURRENT_BINARY_DIR}/shaders/${entry}.h")
    cmake_path(ABSOLUTE_PATH source)
    add_custom_command(
        OUTPUT "${header}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/shaders"
        COMMAND "${LIBRECODECS_FXC}" /nologo /WX /O3 /T ${profile} /E ${entry} /Vn k${entry} /Fh "${header}" "${source}"
        DEPENDS "${source}"
        COMMENT "Compiling shader ${entry}"
        VERBATIM
    )
    target_sources(${target} PRIVATE "${source}" "${header}")
endfunction()

# --- The codecs -----------------------------------------------------------------------------------------

add_library(lc_core STATIC
    src/codecs/audio_decoder.cpp
    src/codecs/audio_decoder.h
    src/codecs/codec_table.cpp
    src/codecs/codec_table.h
    src/codecs/color.cpp
    src/codecs/color.h
    src/codecs/decoded_texture.cpp
    src/codecs/decoded_texture.h
    src/codecs/dolby_vision.cpp
    src/codecs/dolby_vision.h
    src/codecs/packet_history.cpp
    src/codecs/packet_history.h
    src/codecs/packet_reader.cpp
    src/codecs/packet_reader.h
    src/codecs/palette.cpp
    src/codecs/palette.h
    src/codecs/picture_times.cpp
    src/codecs/picture_times.h
    src/codecs/stream_format.cpp
    src/codecs/stream_format.h
    src/codecs/temporal_layer.cpp
    src/codecs/temporal_layer.h
    src/codecs/video_decoder.cpp
    src/codecs/video_decoder.h
    src/common/brackets.cpp
    src/common/brackets.h
    src/common/encoded_text.cpp
    src/common/encoded_text.h
    src/common/ffmpeg.cpp
    src/common/ffmpeg.h
    src/common/guids.h
    src/common/input_stream.cpp
    src/common/input_stream.h
    src/common/json.cpp
    src/common/json.h
    src/common/log.cpp
    src/common/log.h
    src/common/signed_file.cpp
    src/common/signed_file.h
    src/common/tags.cpp
    src/common/tags.h
    src/common/text.cpp
    src/common/text.h
    src/common/unpack.cpp
    src/common/unpack.h
    src/common/xml.cpp
    src/common/xml.h
    src/chemistry/formula.cpp
    src/chemistry/formula.h
    src/chemistry/molecule.cpp
    src/chemistry/molecule.h
    src/chemistry/molecule_file.cpp
    src/chemistry/molecule_file.h
    src/diagrams/canvas.cpp
    src/diagrams/canvas.h
    src/diagrams/graph_model.cpp
    src/diagrams/graph_model.h
    src/diagrams/graphml_file.cpp
    src/diagrams/graphml_file.h
    src/diagrams/process_map.cpp
    src/diagrams/process_map.h
    src/diagrams/whiteboard.cpp
    src/diagrams/whiteboard.h
    src/electronics/board.cpp
    src/electronics/board.h
    src/electronics/circuit.cpp
    src/electronics/circuit.h
    src/electronics/eagle_circuit.cpp
    src/electronics/eagle_file.cpp
    src/electronics/eagle_file.h
    src/electronics/eagle_place.cpp
    src/electronics/eagle_place.h
    src/electronics/gerber_file.cpp
    src/electronics/gerber_file.h
    src/electronics/kicad_circuit.cpp
    src/electronics/kicad_file.cpp
    src/electronics/kicad_file.h
    src/electronics/plan.cpp
    src/electronics/plan.h
    src/image/app_file.cpp
    src/image/app_file.h
    src/image/blend.cpp
    src/image/blend.h
    src/image/camera_look.cpp
    src/image/camera_look.h
    src/image/atlas_file.cpp
    src/image/atlas_file.h
    src/image/block_build.cpp
    src/image/block_build.h
    src/image/block_looks.cpp
    src/image/block_looks.h
    src/image/blockbench_file.cpp
    src/image/blockbench_file.h
    src/image/brush_file.cpp
    src/image/brush_file.h
    src/image/cloud_file.cpp
    src/image/cloud_file.h
    src/image/codec_picture_reader.cpp
    src/image/codec_picture_reader.h
    src/image/collada_file.cpp
    src/image/collada_file.h
    src/image/collage.cpp
    src/image/collage.h
    src/image/color_matrix.cpp
    src/image/color_matrix.h
    src/image/color_profile.cpp
    src/image/color_profile.h
    src/image/comic_file.cpp
    src/image/comic_file.h
    src/image/dds_reader.cpp
    src/image/dds_reader.h
    src/image/dicom_file.cpp
    src/image/dicom_file.h
    src/image/dicom_reader.cpp
    src/image/dicom_reader.h
    src/image/djvu_bits.cpp
    src/image/djvu_bits.h
    src/image/djvu_layers.cpp
    src/image/djvu_layers.h
    src/image/djvu_reader.cpp
    src/image/djvu_reader.h
    src/image/drawing.cpp
    src/image/drawing.h
    src/image/dxf_reader.cpp
    src/image/dxf_reader.h
    src/image/embedded_picture_reader.cpp
    src/image/embedded_picture_reader.h
    src/image/embroidery_reader.cpp
    src/image/embroidery_reader.h
    src/image/exif.cpp
    src/image/exif.h
    src/image/exr_header.cpp
    src/image/exr_header.h
    src/image/fbx_file.cpp
    src/image/fbx_file.h
    src/image/font_reader.cpp
    src/image/font_reader.h
    src/image/game_file.cpp
    src/image/game_file.h
    src/image/gltf_file.cpp
    src/image/gltf_file.h
    src/image/half.h
    src/image/heif_file.cpp
    src/image/heif_file.h
    src/image/heif_reader.cpp
    src/image/heif_reader.h
    src/image/icon_file.cpp
    src/image/icon_file.h
    src/image/ifc_curves.cpp
    src/image/ifc_curves.h
    src/image/ifc_file.cpp
    src/image/ifc_file.h
    src/image/ifc_shapes.cpp
    src/image/ifc_shapes.h
    src/image/ifc_things.cpp
    src/image/ifc_things.h
    src/image/iges_file.cpp
    src/image/iges_file.h
    src/image/image_decoder.cpp
    src/image/image_decoder.h
    src/image/illustrator_reader.cpp
    src/image/illustrator_reader.h
    src/image/jxl_reader.cpp
    src/image/jxl_reader.h
    src/image/light.cpp
    src/image/light.h
    src/image/model_builder.cpp
    src/image/model_builder.h
    src/image/model_file.cpp
    src/image/model_file.h
    src/image/model_reader.cpp
    src/image/model_reader.h
    src/image/nbt_file.cpp
    src/image/nbt_file.h
    src/image/negative.cpp
    src/image/negative.h
    src/image/noise.cpp
    src/image/noise.h
    src/image/open_picture.cpp
    src/image/open_picture.h
    src/image/package_icon.cpp
    src/image/package_icon.h
    src/image/picture.cpp
    src/image/picture.h
    src/image/picture_formats.cpp
    src/image/picture_formats.h
    src/image/picture_reader.h
    src/image/plotter_reader.cpp
    src/image/plotter_reader.h
    src/image/portable_map.cpp
    src/image/portable_map.h
    src/image/previews.cpp
    src/image/previews.h
    src/image/psd_reader.cpp
    src/image/psd_reader.h
    src/image/raw_photo_file.cpp
    src/image/raw_photo_file.h
    src/image/raw_photo_reader.cpp
    src/image/raw_photo_reader.h
    src/image/raw_tile.cpp
    src/image/raw_tile.h
    src/image/scratch_file.cpp
    src/image/scratch_file.h
    src/image/sensor_photo.cpp
    src/image/sensor_photo.h
    src/image/simple_models.cpp
    src/image/simple_models.h
    src/image/solid.cpp
    src/image/solid.h
    src/image/splat_file.cpp
    src/image/splat_file.h
    src/image/splat_reader.cpp
    src/image/splat_reader.h
    src/image/sprite_reader.cpp
    src/image/sprite_reader.h
    src/image/step_file.cpp
    src/image/step_file.h
    src/image/step_geometry.h
    src/image/step_text.cpp
    src/image/step_text.h
    src/image/storage_file.cpp
    src/image/storage_file.h
    src/image/svg_reader.cpp
    src/image/svg_reader.h
    src/image/texture_file.cpp
    src/image/texture_file.h
    src/image/thumbnail_provider.cpp
    src/image/thumbnail_provider.h
    src/image/toolpath_reader.cpp
    src/image/toolpath_reader.h
    src/image/track_reader.cpp
    src/image/track_reader.h
    src/image/usd_file.cpp
    src/image/usd_file.h
    src/image/usd_layer.cpp
    src/image/usd_layer.h
    src/image/vc5.cpp
    src/image/vc5.h
    src/image/tiff_file.cpp
    src/image/tiff_file.h
    src/image/vrml_file.cpp
    src/image/vrml_file.h
    src/image/xcf_file.cpp
    src/image/xcf_file.h
    src/image/xcf_reader.cpp
    src/image/xcf_reader.h
    src/image/zip_file.cpp
    src/image/zip_file.h
    src/office/biff.cpp
    src/office/biff.h
    src/office/binary_workbook.cpp
    src/office/binary_workbook.h
    src/office/bytes.h
    src/office/cards.cpp
    src/office/cards.h
    src/office/chart.cpp
    src/office/chart.h
    src/office/diagram.cpp
    src/office/diagram.h
    src/office/flow.cpp
    src/office/flow.h
    src/office/format.cpp
    src/office/format.h
    src/office/invoice.cpp
    src/office/invoice.h
    src/office/letters.cpp
    src/office/letters.h
    src/office/mail.cpp
    src/office/mail.h
    src/office/markdown.cpp
    src/office/markdown.h
    src/office/metafile.cpp
    src/office/metafile.h
    src/office/mind_map.cpp
    src/office/mind_map.h
    src/office/number_format.cpp
    src/office/number_format.h
    src/office/odf_chart.cpp
    src/office/odf_chart.h
    src/office/odf_file.cpp
    src/office/odf_file.h
    src/office/odf_painter.h
    src/office/odf_shapes.cpp
    src/office/odf_styles.cpp
    src/office/odf_styles.h
    src/office/odf_text.cpp
    src/office/old_chart.cpp
    src/office/old_chart.h
    src/office/old_drawing.cpp
    src/office/old_drawing.h
    src/office/old_slides.cpp
    src/office/old_slides.h
    src/office/old_word_file.cpp
    src/office/old_word_file.h
    src/office/old_workbook.cpp
    src/office/old_workbook.h
    src/office/outlines.cpp
    src/office/outlines.h
    src/office/package.cpp
    src/office/package.h
    src/office/page.cpp
    src/office/page.h
    src/office/plain_text.cpp
    src/office/plain_text.h
    src/office/printed_file.cpp
    src/office/printed_file.h
    src/office/rich_text.cpp
    src/office/rich_text.h
    src/office/rows.cpp
    src/office/rows.h
    src/office/shapes.cpp
    src/office/shapes.h
    src/office/sheet.cpp
    src/office/sheet.h
    src/office/sheet_parts.cpp
    src/office/sheet_parts.h
    src/office/simple_page.cpp
    src/office/simple_page.h
    src/office/slides.cpp
    src/office/slides.h
    src/office/web_page.cpp
    src/office/web_page.h
    src/office/word_file.cpp
    src/office/word_file.h
    src/office/workbook.cpp
    src/office/workbook.h
    src/midi/midi_file.cpp
    src/midi/midi_file.h
    src/midi/performance.cpp
    src/midi/performance.h
    src/midi/performer.cpp
    src/midi/performer.h
    src/midi/song_screen.cpp
    src/midi/song_screen.h
    src/midi/sound_bank.cpp
    src/midi/sound_bank.h
    src/midi/synthesizer.cpp
    src/midi/synthesizer.h
    src/midi/text_painter.cpp
    src/midi/text_painter.h
    src/midi/words.cpp
    src/midi/words.h
    src/properties/file_properties.cpp
    src/properties/file_properties.h
    src/properties/property_handler.cpp
    src/properties/property_handler.h
    src/setup/archive.cpp
    src/setup/archive.h
    src/setup/containers.cpp
    src/setup/containers.h
    src/setup/permissions.cpp
    src/setup/permissions.h
    src/setup/registration.cpp
    src/setup/registration.h
    src/setup/release.cpp
    src/setup/release.h
    src/setup/support.cpp
    src/setup/support.h
    src/setup/user_setup.cpp
    src/setup/user_setup.h
    src/source/byte_stream_handler.cpp
    src/source/byte_stream_handler.h
    src/source/demuxer.cpp
    src/source/demuxer.h
    src/source/language.cpp
    src/source/language.h
    src/source/media_source.cpp
    src/source/media_source.h
    src/source/program_map.cpp
    src/source/program_map.h
    src/source/recording.cpp
    src/source/recording.h
    src/source/rescue.cpp
    src/source/rescue.h
    src/source/stream_type.cpp
    src/source/stream_type.h
    src/source/structure.cpp
    src/source/structure.h
    src/source/timeline.cpp
    src/source/timeline.h
    src/source/work_queue.cpp
    src/source/work_queue.h
    src/subtitles/disc_pictures.cpp
    src/subtitles/disc_pictures.h
    src/subtitles/picture_converter.cpp
    src/subtitles/picture_converter.h
    src/subtitles/subtitle_converter.cpp
    src/subtitles/subtitle_converter.h
    src/subtitles/subtitle_feed.cpp
    src/subtitles/subtitle_feed.h
    src/subtitles/subtitle_search.cpp
    src/subtitles/subtitle_search.h
    src/subtitles/teletext.cpp
    src/subtitles/teletext.h
    src/subtitles/teletext_characters.cpp
    src/subtitles/teletext_characters.h
    src/subtitles/teletext_converter.cpp
    src/subtitles/teletext_converter.h
    src/transforms/audio_transform.cpp
    src/transforms/audio_transform.h
    src/transforms/chroma.cpp
    src/transforms/chroma.h
    src/transforms/decoder_transform.cpp
    src/transforms/decoder_transform.h
    src/transforms/dolby_vision_converter.cpp
    src/transforms/dolby_vision_converter.h
    src/transforms/dolby_vision_cpu.cpp
    src/transforms/dolby_vision_cpu.h
    src/transforms/dolby_vision_shader.cpp
    src/transforms/dolby_vision_shader.h
    src/transforms/frame_writer.cpp
    src/transforms/frame_writer.h
    src/transforms/lateness.cpp
    src/transforms/lateness.h
    src/transforms/texture_converter.cpp
    src/transforms/texture_converter.h
    src/transforms/video_transform.cpp
    src/transforms/video_transform.h
)
lc_add_shader(lc_core src/transforms/dolby_vision.hlsl vs_4_0 Corner)
lc_add_shader(lc_core src/transforms/dolby_vision.hlsl ps_4_0 ReshapeChroma)
lc_add_shader(lc_core src/transforms/dolby_vision.hlsl ps_4_0 ConvertLuma)
lc_add_shader(lc_core src/transforms/dolby_vision.hlsl ps_4_0 ConvertChroma)
target_include_directories(lc_core PUBLIC src PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(lc_core SYSTEM PRIVATE
    "${LIBRECODECS_BCDEC}" "${LIBRECODECS_DRACO}" "${LIBRECODECS_LIBRAW}"
)
target_precompile_headers(lc_core PRIVATE src/pch.h)
target_link_libraries(lc_core
    PUBLIC lc_options WIL::WIL
    # Before FFmpeg: that has these identifiers too, in an object file that drags in all of its decoders.
    PRIVATE dxguid
    PUBLIC FFmpeg::decoders
    PRIVATE lc_jxl lcms2::lcms2 LibArchive::LibArchive lunasvg::lunasvg zstd::libzstd_static
    PRIVATE "${LIBRECODECS_DRACO_LIBRARY}" meshoptimizer::meshoptimizer
    PRIVATE "${LIBRECODECS_LIBRAW_LIBRARY}" "${LIBRECODECS_UFBX_LIBRARY}"
    PRIVATE d2d1 d3d11 dwrite dxgi mf mfplat mfuuid strmiids propsys shcore shell32 shlwapi windowscodecs gdi32
    PRIVATE gdiplus
    PRIVATE advapi32 ole32 oleaut32
    PRIVATE runtimeobject # the class factories of WRL, and the runtime classes of Windows
)

add_library(librecodecs SHARED
    src/dll/exports.cpp
    src/dll/librecodecs.def
)
target_link_libraries(librecodecs PRIVATE lc_core delayimp)
target_link_options(librecodecs PRIVATE /CETCOMPAT)
# Only some drawings by Windows need this, and most programs that load us never see one.
target_link_options(librecodecs PRIVATE /DELAYLOAD:gdiplus.dll)
lc_add_version_info(librecodecs librecodecs.dll VFT_DLL "${LC_PRODUCT_NAME} media decoders")

# --- The control tool -----------------------------------------------------------------------------------

add_executable(lcctl
    tools/lcctl/activity.cpp
    tools/lcctl/activity.h
    tools/lcctl/commands.h
    tools/lcctl/download.cpp
    tools/lcctl/download.h
    tools/lcctl/install.cpp
    tools/lcctl/installation.h
    tools/lcctl/lcctl.rc
    tools/lcctl/main.cpp
    tools/lcctl/probe.cpp
    tools/lcctl/schedule.cpp
    tools/lcctl/schedule.h
    tools/lcctl/status.cpp
    tools/lcctl/store_apps.cpp
    tools/lcctl/store_apps.h
    tools/lcctl/update.cpp
)
configure_file(tools/lcctl/product.h.in "${CMAKE_CURRENT_BINARY_DIR}/product.h" @ONLY)
target_include_directories(lcctl PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_precompile_headers(lcctl PRIVATE src/pch.h)
target_link_libraries(lcctl PRIVATE lc_core bcrypt mfreadwrite pdh winhttp wtsapi32)
target_link_options(lcctl PRIVATE /CETCOMPAT)
lc_add_version_info(lcctl lcctl.exe VFT_APP "${LC_PRODUCT_NAME} control tool")

# --- Tests ------------------------------------------------------------------------------------------------

if(LIBRECODECS_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()
