cmake_minimum_required(VERSION 3.25)
project(tempra VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# The program needs no other files, and this is how LLVM is built.
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

option(TEMPRA_SANITIZE "Build with the address and undefined-behavior sanitizers" OFF)

add_library(tempraSyntax STATIC
  source/syntax/Dump.cpp
  source/syntax/Lexer.cpp
  source/syntax/Parser.cpp
  source/syntax/Token.cpp
  source/text/Diagnostics.cpp
  source/text/SourceFile.cpp)
target_include_directories(tempraSyntax PUBLIC source)
if(MSVC)
  target_compile_options(tempraSyntax PUBLIC /W4 /WX /utf-8 /permissive-)
else()
  target_compile_options(tempraSyntax PUBLIC -Wall -Wextra -Wpedantic -Werror)
endif()
if(TEMPRA_SANITIZE)
  # LLVM has no information about types, which `vptr` needs.
  target_compile_options(tempraSyntax PUBLIC -fsanitize=address,undefined -fno-sanitize=vptr -fno-sanitize-recover=all -g)
  target_link_options(tempraSyntax PUBLIC -fsanitize=address,undefined)
endif()

# The parser limits how deep code may nest, and that limit assumes this stack.
if(WIN32)
  add_link_options(/STACK:8388608)
endif()

enable_testing()
add_executable(parserTests tests/compiler/ParserTests.cpp)
target_link_libraries(parserTests PRIVATE tempraSyntax)
target_compile_definitions(parserTests PRIVATE TEMPRA_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME parser COMMAND parserTests)
