find_package(Catch2 3 REQUIRED)
find_package(Qt6 6.8 REQUIRED COMPONENTS Test Widgets)
find_package(SQLite3 3.46 REQUIRED)
include(Catch)

if(CLIP_DEVELOPER_PROGRAMS)
    add_executable(clip_recorder_tests
        active_programs_test.cpp
        desktop_entries_test.cpp
        exclusion_test.cpp
        extension_source_test.cpp
        gnome_quick_test.cpp
        gnome_test.cpp
        handover_test.cpp
        kwin_programs_test.cpp
        life_test.cpp
        limits_test.cpp
        link_test.cpp
        main.cpp
        offer_test.cpp
        own_copy_test.cpp
        pause_test.cpp
        played_extension.hpp
        program_fixture.hpp
        reader_test.cpp
        running_clip.cpp
        running_program_test.cpp
        saving_test.cpp
        self_check_test.cpp
        source_program_test.cpp
        wayland_test.cpp
        x11_reader_test.cpp
    )
    target_include_directories(clip_recorder_tests PRIVATE ../../core/src ../../core/tests ../dev)
    target_link_libraries(clip_recorder_tests PRIVATE clip_recorder_lib clip_app clip_warnings Qt6::Widgets Qt6::DBus Qt6::Test Catch2::Catch2
        SQLite::SQLite3 PkgConfig::XCB)
    target_compile_definitions(clip_recorder_tests PRIVATE CLIP_OFFER="$<TARGET_FILE:clip-offer>" CLIP_RECORDER="$<TARGET_FILE:clip-recorder>"
        CLIP_GNOME_TESTS="${PROJECT_SOURCE_DIR}/gnome/tests"
        PLAYED_KWIN="$<TARGET_FILE:played-kwin>"
        CLIP_PROGRAM="$<TARGET_FILE:clip>" CLIP_TARGET="$<TARGET_FILE:clip-target>" CLIP_VERSION="${PROJECT_VERSION}"
        CLIP_NEXT="$<TARGET_FILE:clip-next>" CLIP_NEXT_RECORDER="$<TARGET_FILE:clip-recorder-next>"
        CLIP_CMAKE="${CMAKE_COMMAND}" CLIP_BUILD="${CMAKE_BINARY_DIR}")
    add_dependencies(clip_recorder_tests clip clip-next clip-recorder-next clip-target clip-offer clip-recorder played-kwin)
    catch_discover_tests(clip_recorder_tests DISCOVERY_TIMEOUT 60 PROPERTIES LABELS recorder)
endif()
