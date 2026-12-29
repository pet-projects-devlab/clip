find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets DBus Svg)
find_package(KF6WindowSystem 6.13 REQUIRED)
find_package(KF6GlobalAccel 6.13 REQUIRED)
find_package(LayerShellQt 6.3 REQUIRED)
find_package(PkgConfig REQUIRED)
find_package(KF6GuiAddons 6.13 REQUIRED)
pkg_check_modules(XCB_KEYS REQUIRED IMPORTED_TARGET xcb xcb-keysyms)
pkg_check_modules(XCB_PASTE REQUIRED IMPORTED_TARGET xcb xcb-xtest xcb-res)
pkg_check_modules(WAYLAND REQUIRED IMPORTED_TARGET wayland-client)
find_program(WAYLAND_SCANNER wayland-scanner REQUIRED)
include(GNUInstallDirs)
set(CMAKE_AUTOMOC ON)

# What a program needs to speak a protocol of Wayland: <name of the file>-client.h and its code.
enable_language(C)
function(clip_wayland_protocol target file)
    get_filename_component(name ${file} NAME_WE)
    set(folder ${CMAKE_CURRENT_BINARY_DIR}/${target}-protocols)
    file(MAKE_DIRECTORY ${folder})
    add_custom_command(OUTPUT ${folder}/${name}-client.h
        COMMAND ${WAYLAND_SCANNER} client-header ${file} ${folder}/${name}-client.h DEPENDS ${file} VERBATIM)
    add_custom_command(OUTPUT ${folder}/${name}.c
        COMMAND ${WAYLAND_SCANNER} private-code ${file} ${folder}/${name}.c DEPENDS ${file} VERBATIM)
    set_source_files_properties(${folder}/${name}-client.h ${folder}/${name}.c PROPERTIES SKIP_AUTOMOC ON)
    target_sources(${target} PRIVATE ${folder}/${name}-client.h ${folder}/${name}.c)
    target_include_directories(${target} SYSTEM PRIVATE ${folder})
endfunction()

add_library(clip_app STATIC
    src/appearance.cpp
    src/appearance_page.cpp
    src/autostart.cpp
    src/choosing.cpp
    src/clipboard.cpp
    src/controls.cpp
    src/entry_copy.cpp
    src/entry_delegate.cpp
    src/entry_list.cpp
    src/entry_menu.cpp
    src/excluded_programs.cpp
    src/help_document.cpp
    src/help_text.cpp
    src/help_window.cpp
    src/history_service.cpp
    src/hotkey_field.cpp
    src/hotkeys_page.cpp
    src/hotkey_rules.cpp
    src/late_readers.cpp
    src/latin_keys.cpp
    src/hotkeys.cpp
    src/hotkeys_gnome.cpp
    src/hotkeys_plasma.cpp
    src/hotkeys_x11.cpp
    src/file_actions.cpp
    src/file_checker.cpp
    src/file_types.cpp
    src/file_view.cpp
    src/filter_bar.cpp
    src/flow_layout.cpp
    src/general_page.cpp
    src/gnome_desktop.cpp
    src/gnome_extension.cpp
    src/history_page.cpp
    src/privacy_page.cpp
    src/program_dialog.cpp
    src/icons.cpp
    src/main_window.cpp
    src/notices.cpp
    src/marked_text.cpp
    src/notification.cpp
    src/offered_entry.cpp
    src/paste.cpp
    src/paste_desktop.cpp
    src/paste_gnome.cpp
    src/paste_kwin.cpp
    src/paste_rules.cpp
    src/paste_x11.cpp
    src/held_keys.cpp
    src/picture_reader.cpp
    src/plain_paste.cpp
    src/plasma_windows.cpp
    src/picture_saver.cpp
    src/picture_view.cpp
    src/preview.cpp
    src/preview_document.cpp
    src/program.cpp
    src/program_files.cpp
    src/program_icons.cpp
    src/quick_place.cpp
    src/quick_window.cpp
    src/reader_lookup.cpp
    src/recording.cpp
    src/recording_text.cpp
    src/retention.cpp
    src/row_contents.cpp
    src/session_notes.cpp
    src/settings.cpp
    src/settings_window.cpp
    src/take_over.cpp
    src/target_pipes.cpp
    src/theme.cpp
    src/shortcut_hold.cpp
    src/tray.cpp
    src/wording.cpp
)
target_include_directories(clip_app PUBLIC src)
target_link_libraries(clip_app PUBLIC clip::core clip_handover clip_desktop_entries Qt6::Widgets Qt6::DBus
    PRIVATE Qt6::Svg KF6::WindowSystem KF6::GlobalAccel LayerShellQt::Interface KF6::GuiAddons PkgConfig::WAYLAND PkgConfig::XCB_KEYS
    PkgConfig::XCB_PASTE clip_warnings)
foreach(protocol plasma-window-management fake-input keystate wayland/keyboard-shortcuts-inhibit-unstable-v1)
    clip_wayland_protocol(clip_app ${CMAKE_CURRENT_SOURCE_DIR}/protocols/${protocol}.xml)
endforeach()

file(GLOB CLIP_ICONS CONFIGURE_DEPENDS RELATIVE ${CMAKE_CURRENT_SOURCE_DIR} resources/icons/*.svg)
set_source_files_properties(data/org.clip.Clip.svg PROPERTIES QT_RESOURCE_ALIAS icons/program.svg)
qt_add_resources(clip_app clip_icons PREFIX /clip BASE resources FILES ${CLIP_ICONS} data/org.clip.Clip.svg)
qt_add_resources(clip_app clip_help PREFIX /clip FILES help/ru.txt help/en.txt)

# The help names the versions of GNOME for which the extension was made.
set(metadata ${PROJECT_SOURCE_DIR}/gnome/extension/metadata.json.in)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${metadata})
file(READ ${metadata} metadata)
string(JSON count LENGTH ${metadata} shell-version)
math(EXPR last "${count} - 1")
set(gnome_versions)
foreach(index RANGE ${last})
    string(JSON gnome_version GET ${metadata} shell-version ${index})
    list(APPEND gnome_versions ${gnome_version})
endforeach()
list(JOIN gnome_versions " " gnome_versions)
set_source_files_properties(src/help_text.cpp PROPERTIES COMPILE_DEFINITIONS "CLIP_GNOME_VERSIONS=\"${gnome_versions}\"")

add_executable(clip src/main.cpp src/self_check.cpp)
target_link_libraries(clip PRIVATE clip_app clip_warnings)

install(TARGETS clip DESTINATION ${CMAKE_INSTALL_BINDIR})
# With the whole path of the program, because KWin up to 6.7 compares it with that of the program that asks for more rights.
configure_file(data/org.clip.Clip.desktop.in org.clip.Clip.desktop @ONLY)
configure_file(data/org.clip.Clip-autostart.desktop.in org.clip.Clip-autostart.desktop @ONLY)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.clip.Clip.desktop DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES ${CMAKE_CURRENT_BINARY_DIR}/org.clip.Clip-autostart.desktop DESTINATION ${CMAKE_INSTALL_FULL_SYSCONFDIR}/xdg/autostart RENAME org.clip.Clip.desktop)
install(FILES data/org.clip.Clip.svg DESTINATION ${CMAKE_INSTALL_DATADIR}/icons/hicolor/scalable/apps)

if(CLIP_DEVELOPER_PROGRAMS)
    add_subdirectory(dev)
endif()

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
