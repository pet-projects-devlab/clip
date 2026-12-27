# Shows the window with invented data. Never installed.
add_executable(clip-sample main.cpp sample_data.cpp sample_pictures.cpp)
target_include_directories(clip-sample PRIVATE ../../core/tests)
target_link_libraries(clip-sample PRIVATE clip_app clip_warnings)
