include(GNUInstallDirs)

set(CLIP_EXTENSION_FOLDER ${CMAKE_INSTALL_DATADIR}/gnome-shell/extensions/clip@devlab.by)
configure_file(extension/metadata.json.in metadata.json @ONLY)
install(DIRECTORY extension/ DESTINATION ${CLIP_EXTENSION_FOLDER} FILES_MATCHING PATTERN "*.js")
install(FILES extension/COPYING ${CMAKE_CURRENT_BINARY_DIR}/metadata.json DESTINATION ${CLIP_EXTENSION_FOLDER})

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
