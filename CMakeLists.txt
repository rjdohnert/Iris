cmake_minimum_required(VERSION 3.16)
project(Iris LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(SOURCES
    src/lua_all.c
    src/iris.cpp
    src/iris_app.cpp
    src/iris_console.cpp
    src/iris_editor.cpp
    src/iris_file_io.cpp
    src/iris_fuzzy.cpp
    src/iris_git.cpp
    src/iris_grep.cpp
    src/iris_largefile.cpp
    src/iris_lsp.cpp
    src/iris_pipe.cpp
    src/iris_script.cpp
    src/iris_theme.cpp
)

add_executable(iris ${SOURCES})

if(WIN32)
    target_link_libraries(iris PRIVATE user32)
else()
    target_compile_definitions(iris PRIVATE LUA_USE_LINUX)
    target_link_libraries(iris PRIVATE pthread dl m)
endif()

set_target_properties(iris PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin")

# Installation rules
install(TARGETS iris RUNTIME DESTINATION bin)
install(FILES readme.md user_guide.md LICENSE DESTINATION share/doc/iris)

# Testing configuration
enable_testing()

set(TEST_SOURCES
    tests/test_tiers.cpp
    src/iris_fuzzy.cpp
    src/iris_git.cpp
    src/iris_grep.cpp
    src/iris_file_io.cpp
    src/iris_largefile.cpp
    src/iris_lsp.cpp
    src/iris_console.cpp
    src/iris_theme.cpp
)

add_executable(test_tiers ${TEST_SOURCES})
target_include_directories(test_tiers PRIVATE src)

if(WIN32)
    target_link_libraries(test_tiers PRIVATE user32)
else()
    target_link_libraries(test_tiers PRIVATE pthread dl m)
endif()

set_target_properties(test_tiers PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_SOURCE_DIR}/bin")

add_test(NAME ModularTiers COMMAND test_tiers)
