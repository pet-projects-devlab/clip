find_package(Catch2 3 REQUIRED)
include(Catch)

add_executable(clip_core_tests
    database_test.cpp
    delete_test.cpp
    entry_test.cpp
    open_test.cpp
    repeat_test.cpp
    replacement_test.cpp
    retention_test.cpp
    rewrite_test.cpp
    search_test.cpp
    text_match_test.cpp
    trouble_test.cpp
)
# The tests also use the internal headers, to prepare and to damage history files.
target_include_directories(clip_core_tests PRIVATE ../src)
target_link_libraries(clip_core_tests PRIVATE clip::core clip_warnings SQLite::SQLite3 Catch2::Catch2WithMain)

catch_discover_tests(clip_core_tests PROPERTIES LABELS core)

if(CLIP_PERFORMANCE_TESTS)
    add_executable(clip_performance_tests performance_test.cpp)
    target_include_directories(clip_performance_tests PRIVATE ../src)
    target_link_libraries(clip_performance_tests PRIVATE clip::core clip_warnings SQLite::SQLite3 Catch2::Catch2WithMain)
    catch_discover_tests(clip_performance_tests)
endif()
