find_package(GTest CONFIG REQUIRED)
include(GoogleTest)

add_executable(lc_tests
    app_test.cpp
    atlas_test.cpp
    audio_test.cpp
    binary_workbook_test.cpp
    card_test.cpp
    dds_test.cpp
    decode_test.cpp
    diagram_test.cpp
    block_test.cpp
    djvu_test.cpp
    electronics_test.cpp
    dolby_vision_test.cpp
    format_test.cpp
    frame_writer_test.cpp
    game_test.cpp
    graphics_card_test.cpp
    flow_chart_test.cpp
    heif_test.cpp
    ifc_test.cpp
    illustrator_test.cpp
    image_test.cpp
    invoice_test.cpp
    lateness_test.cpp
    machine_test.cpp
    mail_test.cpp
    markdown_test.cpp
    mind_map_test.cpp
    paint_test.cpp
    metafile_test.cpp
    midi_test.cpp
    model_test.cpp
    molecule_test.cpp
    odf_test.cpp
    office_test.cpp
    old_office_test.cpp
    packet_history_test.cpp
    picture_times_test.cpp
    player_test.cpp
    preview_test.cpp
    printed_file_test.cpp
    property_test.cpp
    raw_photo_test.cpp
    recording_test.cpp
    rich_text_test.cpp
    scan_test.cpp
    setup_test.cpp
    signed_test.cpp
    source_test.cpp
    store_app_test.cpp
    structure_test.cpp
    subtitle_test.cpp
    svg_test.cpp
    teletext_test.cpp
    temporal_layer_test.cpp
    timeline_test.cpp
    transform_test.cpp
    update_test.cpp
    support/app_player.cpp
    support/app_player.h
    support/djvu_writer.cpp
    support/djvu_writer.h
    support/made_files.cpp
    support/made_files.h
    support/media.cpp
    support/media.h
    support/player.cpp
    support/player.h
    support/printed_page.cpp
    support/printed_page.h
    support/teletext_writer.cpp
    support/teletext_writer.h
    support/usd_writer.cpp
    support/usd_writer.h
)
target_include_directories(lc_tests PRIVATE . "${PROJECT_SOURCE_DIR}/src")
target_include_directories(lc_tests SYSTEM PRIVATE "${LIBRECODECS_DRACO}")
target_precompile_headers(lc_tests PRIVATE "${PROJECT_SOURCE_DIR}/src/pch.h")
target_compile_definitions(lc_tests PRIVATE
    LC_TEST_MEDIA="${CMAKE_CURRENT_SOURCE_DIR}/media"
    LC_TEST_LIBRARY=L"$<TARGET_FILE:librecodecs>"
    LC_TEST_TOOL=L"$<TARGET_FILE:lcctl>"
)
target_link_libraries(lc_tests PRIVATE
    lc_core GTest::gtest GTest::gtest_main
    "${LIBRECODECS_DRACO_LIBRARY}" meshoptimizer::meshoptimizer
    bcrypt d3d11 dxgi gdi32 gdiplus mf mfplat mfreadwrite mfuuid propsys runtimeobject shlwapi windowscodecs ole32
)
add_dependencies(lc_tests librecodecs lcctl)

# The files are decoded in one process: starting Media Foundation for every test would take longer than
# the tests themselves.
add_test(NAME lc_tests COMMAND lc_tests --gtest_brief=1)

# A second, clean process is needed to exercise the registered provider after an update.
# The unit tests keep the installation hidden and would load the build tree instead.
add_executable(lc_preview_check preview_matrix.cpp)
target_include_directories(lc_preview_check PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_link_libraries(lc_preview_check PRIVATE lc_options gdi32 mfplat ole32 shlwapi)
add_dependencies(lc_preview_check librecodecs)
add_test(NAME lc_preview_check COMMAND lc_preview_check
    "$<TARGET_FILE:librecodecs>" "${CMAKE_CURRENT_SOURCE_DIR}/media/previews")
set_tests_properties(lc_preview_check PROPERTIES TIMEOUT 120)
