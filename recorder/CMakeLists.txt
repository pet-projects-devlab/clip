find_package(Qt6 6.8 REQUIRED COMPONENTS Core DBus Gui Network)
find_package(KF6GuiAddons 6.13 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb xcb-xfixes xcb-res)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
include(GNUInstallDirs)
set(CMAKE_AUTOMOC ON)

# The messages between clip and clip-recorder, used by both.
configure_file(src/version.cpp.in version.cpp @ONLY)
add_library(clip_handover STATIC src/handover.cpp src/process.cpp src/process.hpp ${CMAKE_CURRENT_BINARY_DIR}/version.cpp)
target_include_directories(clip_handover PUBLIC src)
target_link_libraries(clip_handover PUBLIC clip::core Qt6::Core Qt6::Network PRIVATE clip_warnings)

# The installed programs, used by both.
add_library(clip_desktop_entries STATIC src/desktop_entries.cpp)
target_include_directories(clip_desktop_entries PUBLIC src)
target_link_libraries(clip_desktop_entries PUBLIC clip::core Qt6::Core PRIVATE clip_warnings)

# Reads the clipboard and hands every copy to clip.
add_library(clip_recorder_lib STATIC
    src/active_programs.cpp
    src/extension_source.cpp
    src/kgui_source.cpp
    src/kwin_programs.cpp
    src/link.cpp
    src/reader.cpp
    src/running_program.cpp
    src/waiting_copies.cpp
    src/x11_mark.cpp
    src/x11_program.cpp
)
target_include_directories(clip_recorder_lib PUBLIC src)
target_link_libraries(clip_recorder_lib PUBLIC clip_handover clip_desktop_entries Qt6::Gui Qt6::DBus PRIVATE KF6::GuiAddons PkgConfig::WAYLAND PkgConfig::XCB clip_warnings)

add_executable(clip-recorder src/main.cpp)
target_link_libraries(clip-recorder PRIVATE clip_recorder_lib clip_warnings)
# Beside clip, because each of the two finds the other in its own folder.
set_target_properties(clip-recorder PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/app)
install(TARGETS clip-recorder DESTINATION ${CMAKE_INSTALL_BINDIR})

if(CLIP_DEVELOPER_PROGRAMS)
    target_compile_definitions(clip_handover PRIVATE CLIP_TEST_TIMES)
    # Offers clipboard contents of every kind, also bad ones, for the tests. Never installed.
    add_executable(clip-offer dev/clip_offer.cpp)
    target_link_libraries(clip-offer PRIVATE Qt6::Gui KF6::GuiAddons PkgConfig::WAYLAND PkgConfig::XCB clip_warnings)
    # A KWin that the tests can stop. Never installed.
    add_executable(played-kwin dev/played_kwin.cpp)
    target_link_libraries(played-kwin PRIVATE Qt6::Core Qt6::DBus clip_warnings)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
