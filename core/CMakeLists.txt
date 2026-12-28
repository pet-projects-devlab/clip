find_package(Qt6 6.8 REQUIRED COMPONENTS Core)
find_package(SQLite3 3.46 REQUIRED)

add_library(clip_core STATIC
    src/database.cpp
    src/history_replacement.cpp
    src/history_retention.cpp
    src/history_rewrite.cpp
    src/history_search.cpp
    src/history_store.cpp
    src/schema.cpp
    src/text.cpp
    src/text_match.cpp
)
add_library(clip::core ALIAS clip_core)

target_include_directories(clip_core PUBLIC include)
target_compile_features(clip_core PUBLIC cxx_std_20)
target_link_libraries(clip_core PUBLIC Qt6::Core PRIVATE SQLite::SQLite3 clip_warnings)
set_target_properties(clip_core PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON)

if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
