# Shows the window with invented data. Never installed.
add_executable(clip-sample main.cpp sample_data.cpp sample_pictures.cpp)
target_include_directories(clip-sample PRIVATE ../../core/tests)
target_link_libraries(clip-sample PRIVATE clip_app clip_warnings)

# Presses keys, through KWin or X11, for the tests. Never installed.
find_package(PlasmaWaylandProtocols 1.17 REQUIRED)
pkg_check_modules(XTEST REQUIRED IMPORTED_TARGET xcb xcb-xtest)
add_executable(clip-keys clip_keys.cpp)
clip_wayland_protocol(clip-keys ${PLASMA_WAYLAND_PROTOCOLS_DIR}/fake-input.xml)
target_link_libraries(clip-keys PRIVATE PkgConfig::WAYLAND PkgConfig::XTEST clip_warnings)
