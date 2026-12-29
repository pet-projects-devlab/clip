find_package(Catch2 3 REQUIRED)
find_package(SQLite3 3.46 REQUIRED)
find_package(Qt6 6.8 REQUIRED COMPONENTS Network Test)
include(Catch)

add_executable(clip_app_tests
    appearance_page_test.cpp
    appearance_test.cpp
    autostart_test.cpp
    change_test.cpp
    clipboard_test.cpp
    entry_copy_test.cpp
    entry_list_test.cpp
    entry_menu_test.cpp
    excluded_programs_test.cpp
    file_actions_test.cpp
    file_checker_test.cpp
    file_types_test.cpp
    file_view_test.cpp
    file_watch.cpp
    filter_test.cpp
    general_page_test.cpp
    gnome_extension_test.cpp
    help_text_test.cpp
    help_window_test.cpp
    helpers.cpp
    history_service_test.cpp
    hotkey_rules_test.cpp
    keyboard_test.cpp
    late_readers_test.cpp
    live_list_test.cpp
    main.cpp
    main_window_test.cpp
    paste_gnome_test.cpp
    paste_rules_test.cpp
    paste_test.cpp
    picture_reader_test.cpp
    picture_view_test.cpp
    played_gnome.hpp
    played_opening.hpp
    preview_document_test.cpp
    preview_test.cpp
    privacy_page_test.cpp
    program_files_test.cpp
    program_icons_test.cpp
    program_test.cpp
    quick_window_test.cpp
    reader_lookup_test.cpp
    recording_window_test.cpp
    retention_test.cpp
    row_contents_test.cpp
    settings_test.cpp
    settings_window_test.cpp
    target_pipes_test.cpp
    texts_test.cpp
    theme_test.cpp
    tray_test.cpp
    trouble_test.cpp
)
# The tests also use the internal headers of the store, to prepare and to damage history files.
target_include_directories(clip_app_tests PRIVATE ../../core/src ../../core/tests)
target_link_libraries(clip_app_tests PRIVATE clip_app clip_warnings SQLite::SQLite3 Catch2::Catch2 Qt6::Network Qt6::Test
    PkgConfig::XCB_KEYS KF6::GlobalAccel KF6::GuiAddons ${CMAKE_DL_LIBS})
# So that the libraries use the functions of file_watch.cpp.
set_target_properties(clip_app_tests PROPERTIES ENABLE_EXPORTS ON)
target_compile_definitions(clip_app_tests PRIVATE CLIP_PROGRAM="$<TARGET_FILE:clip>" CLIP_RECORDER="$<TARGET_FILE:clip-recorder>"
    CLIP_TEXTS="${CMAKE_CURRENT_SOURCE_DIR}/../src/texts.hpp" CLIP_METADATA="${CMAKE_SOURCE_DIR}/gnome/extension/metadata.json.in")
add_dependencies(clip_app_tests clip clip-recorder)
if(CLIP_DEVELOPER_PROGRAMS)
    target_sources(clip_app_tests PRIVATE ctrl_keys_test.cpp desktop_fixture.hpp hotkey_field_test.cpp hotkeys_page_test.cpp hotkeys_test.cpp paste_desktop_test.cpp plain_paste_test.cpp quick_desktop_test.cpp sample_test.cpp)
    target_include_directories(clip_app_tests PRIVATE ../../recorder/tests)
    target_compile_definitions(clip_app_tests PRIVATE CLIP_SAMPLE="$<TARGET_FILE:clip-sample>" CLIP_KEYS="$<TARGET_FILE:clip-keys>"
        CLIP_OFFER="$<TARGET_FILE:clip-offer>" CLIP_TARGET="$<TARGET_FILE:clip-target>")
    add_dependencies(clip_app_tests clip-sample clip-keys clip-offer clip-target)
endif()
catch_discover_tests(clip_app_tests DISCOVERY_TIMEOUT 60)

if(CLIP_DEVELOPER_PROGRAMS)
    # Another build of both programs with another number: what a package puts in the place of the running ones.
    set(running_version ${PROJECT_VERSION})
    set(PROJECT_VERSION 99.0.0)
    configure_file(../../recorder/src/version.cpp.in next_version.cpp @ONLY)
    set(PROJECT_VERSION ${running_version})
    add_executable(clip-next ../src/main.cpp ../src/self_check.cpp ${CMAKE_CURRENT_BINARY_DIR}/next_version.cpp)
    target_link_libraries(clip-next PRIVATE clip_app clip_warnings)
    add_executable(clip-recorder-next ../../recorder/src/main.cpp ${CMAKE_CURRENT_BINARY_DIR}/next_version.cpp)
    target_link_libraries(clip-recorder-next PRIVATE clip_recorder_lib clip_warnings)

    # These tests mostly wait, so they run beside those of the recorder.
    add_executable(clip_takeover_tests takeover_main.cpp takeover_test.cpp ../../recorder/tests/running_clip.cpp)
    target_include_directories(clip_takeover_tests PRIVATE ../../core/src ../../core/tests ../../recorder/tests)
    target_link_libraries(clip_takeover_tests PRIVATE clip_app clip_warnings Qt6::Test Catch2::Catch2 SQLite::SQLite3 PkgConfig::XCB_KEYS)
    target_compile_definitions(clip_takeover_tests PRIVATE CLIP_PROGRAM="$<TARGET_FILE:clip>" CLIP_RECORDER="$<TARGET_FILE:clip-recorder>"
        CLIP_OFFER="$<TARGET_FILE:clip-offer>" CLIP_NEXT="$<TARGET_FILE:clip-next>" CLIP_NEXT_RECORDER="$<TARGET_FILE:clip-recorder-next>")
    add_dependencies(clip_takeover_tests clip clip-recorder clip-offer clip-next clip-recorder-next)
    catch_discover_tests(clip_takeover_tests DISCOVERY_TIMEOUT 60 PROPERTIES LABELS recorder)
endif()

if(CLIP_PERFORMANCE_TESTS)
    add_executable(clip_app_performance_tests helpers.cpp main.cpp performance_test.cpp)
    target_link_libraries(clip_app_performance_tests PRIVATE PkgConfig::XCB_KEYS KF6::GlobalAccel KF6::GuiAddons)
    target_include_directories(clip_app_performance_tests PRIVATE ../../core/src ../../core/tests)
    target_link_libraries(clip_app_performance_tests PRIVATE clip_app clip_warnings SQLite::SQLite3 Catch2::Catch2 Qt6::Test)
    catch_discover_tests(clip_app_performance_tests DISCOVERY_TIMEOUT 60)
endif()
