cmake_minimum_required(VERSION 3.20)
project(sample LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)

add_library(shapes shapes/shapes.cpp)
target_include_directories(shapes PUBLIC shapes/include)
target_compile_definitions(shapes PUBLIC SCALE=2)

add_executable(area app/main.cpp)
target_link_libraries(area shapes)

add_executable(check app/check.cpp)
target_link_libraries(check shapes)

enable_testing()
add_test(NAME check COMMAND check)
