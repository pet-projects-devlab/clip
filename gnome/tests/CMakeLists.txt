# The name of each test is that of a test in the file. Each has a GNOME Shell of its own.
function(clip_shell_tests file)
    foreach(name IN LISTS ARGN)
        add_test(NAME "${name}" COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/run-shell.sh gjs -m ${CMAKE_CURRENT_SOURCE_DIR}/${file} "${name}")
        set_tests_properties("${name}" PROPERTIES LABELS gnome TIMEOUT 90 WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR})
    endforeach()
endfunction()

clip_shell_tests(shell_test.js
    "Shell loads the extension"
    "Supported GNOME versions"
    "Refill in the Shell"
    "Programs in the Shell"
    "Fault in the Shell"
    "Open files of the Shell"
    "Extension is switched off and on"
    "Desktop answers during slow and large copies"
    "Time for 63 MB")
clip_shell_tests(desktop_test.js
    "Class that is only a title"
    "Clips come and go"
    "Hotkeys for Clip"
    "Windows for Clip"
    "Reports about windows"
    "Only own windows are brought forward"
    "Request without a choice is refused"
    "Extension stops between the keys"
    "Paste function fails inside the Shell"
    "Another window takes the keyboard before the last key arrives"
    "Paste combination is free after every paste"
    "Window without the shortcuts of the Shell"
    "Quick paste is switched off and on")
set_tests_properties("Windows for Clip" PROPERTIES ENVIRONMENT CLIP_SHELL_MONITORS=2)

add_test(NAME "Installed extension" COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/installed.sh ${CMAKE_COMMAND} ${CMAKE_BINARY_DIR}/gnome)
set_tests_properties("Installed extension" PROPERTIES LABELS gnome)

# These need no GNOME Shell.
function(clip_gjs_tests file)
    foreach(name IN LISTS ARGN)
        add_test(NAME "${name}" COMMAND gjs -m ${CMAKE_CURRENT_SOURCE_DIR}/${file} "${name}")
        set_tests_properties("${name}" PROPERTIES LABELS gnome TIMEOUT 90)
    endforeach()
endfunction()

clip_gjs_tests(watcher_test.js
    "Changes are told apart"
    "Present content is told apart"
    "Recent programs"
    "Strange format names"
    "Fault inside the extension"
    "Watcher stops at once")
clip_gjs_tests(paste_test.js
    "Sequence of a paste")
clip_gjs_tests(link_test.js
    "Extension connects and reports"
    "Changes while the recorder does not answer"
    "Every end of a reading"
    "Program that never answers"
    "Content that changes around a reading"
    "Method that does not exist"
    "Recorder with another interface"
    "Recorders come and go"
    "Methods are there after every new connection"
    "Process on the other side")
clip_gjs_tests(process_test.js
    "Command line of Mono in the extension"
    "Process in the extension")
