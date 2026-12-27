find_package(Qt6 6.8 REQUIRED COMPONENTS Core Gui Network)
find_package(KF6GuiAddons 6.13 REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(XCB REQUIRED IMPORTED_TARGET xcb)
set(CMAKE_AUTOMOC ON)

# The messages between clip and clip-recorder, used by both.
add_library(clip_handover STATIC src/handover.cpp)
target_include_directories(clip_handover PUBLIC src)
target_link_libraries(clip_handover PUBLIC clip::core Qt6::Core Qt6::Network PRIVATE clip_warnings)

# Reads the clipboard.
add_library(clip_recorder_lib STATIC
    src/kgui_source.cpp
    src/reader.cpp
)
target_include_directories(clip_recorder_lib PUBLIC src)
target_link_libraries(clip_recorder_lib PUBLIC clip_handover Qt6::Gui PRIVATE KF6::GuiAddons PkgConfig::XCB clip_warnings)

if(CLIP_DEVELOPER_PROGRAMS)
    # Offers clipboard contents of every kind, also bad ones, for the tests. Never installed.
    add_executable(clip-offer dev/clip_offer.cpp)
    target_link_libraries(clip-offer PRIVATE Qt6::Gui KF6::GuiAddons PkgConfig::XCB clip_warnings)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
