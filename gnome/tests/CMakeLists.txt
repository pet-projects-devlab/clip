# The name of each test is that of a test in the file. Each has a GNOME Shell of its own.
function(clip_shell_tests file)
    foreach(name IN LISTS ARGN)
        add_test(NAME "${name}" COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/run-shell.sh gjs -m ${CMAKE_CURRENT_SOURCE_DIR}/${file} "${name}")
        set_tests_properties("${name}" PROPERTIES LABELS gnome TIMEOUT 90)
    endforeach()
endfunction()

clip_shell_tests(shell_test.js
    "Shell loads the extension")

add_test(NAME "Installed extension" COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/installed.sh ${CMAKE_COMMAND} ${CMAKE_BINARY_DIR}/gnome)
set_tests_properties("Installed extension" PROPERTIES LABELS gnome)

