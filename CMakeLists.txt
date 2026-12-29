cmake_minimum_required(VERSION 3.25)
project(Clip VERSION 0.10.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
# Clip has no C++ modules, and ccache cannot store the scanning steps.
set(CMAKE_CXX_SCAN_FOR_MODULES OFF)

option(CLIP_WERROR "Treat compiler warnings as errors" OFF)
option(CLIP_SANITIZE "Check memory, undefined behaviour and leaks at run time" OFF)
option(CLIP_PERFORMANCE_TESTS "Build the performance tests" OFF)
option(CLIP_CORE_TESTS_ONLY "Build only the tests of the storage, for packages" OFF)
option(CLIP_GNOME_EXTENSION "Install the extension for GNOME Shell" ON)
option(CLIP_DEVELOPER_PROGRAMS "Build clip-sample and clip-offer, and the tests that need them" OFF)

include(CTest)

# Warning flags shared by every target of the project.
add_library(clip_warnings INTERFACE)
target_compile_options(clip_warnings INTERFACE -Wall -Wextra -Wpedantic)
if(CLIP_WERROR)
    target_compile_options(clip_warnings INTERFACE -Werror)
endif()

if(CLIP_SANITIZE)
    add_compile_options(-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer)
    add_link_options(-fsanitize=address,undefined)
endif()

if(CLIP_DEVELOPER_PROGRAMS)
    # clip-sample is also started on systems with another Qt than the one it was built with. Those whose Qt was built
    # for indirect access refuse programs with copies of its data, which -fPIE allows and -fPIC does not.
    add_compile_options(-fPIC)
endif()

add_subdirectory(core)
if(CLIP_CORE_TESTS_ONLY)
    set(BUILD_TESTING OFF)
endif()
add_subdirectory(recorder)
add_subdirectory(app)
if(CLIP_GNOME_EXTENSION)
    add_subdirectory(gnome)
endif()

if(BUILD_TESTING)
    # The script of the folder that is handed over.
    foreach(name IN ITEMS "Install and update with one command" "System without a package" "Damaged package file"
            "Older than the installed version" "Steps left on GNOME" "GNOME version unknown to the extension" "Nobody answers" "README is short")
        add_test(NAME "${name}" COMMAND bash ${CMAKE_CURRENT_SOURCE_DIR}/packaging/tests/install_test.sh "${name}")
    endforeach()
endif()
