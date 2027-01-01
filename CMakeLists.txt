cmake_minimum_required(VERSION 3.25)
project(tempra VERSION 0.1.3 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release)
endif()

# The program needs no other files, and this is how LLVM is built.
set(CMAKE_MSVC_RUNTIME_LIBRARY MultiThreaded)

# What 'tempra version' says. A new commit runs this file again.
find_package(Git QUIET)
if(Git_FOUND AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git")
  execute_process(COMMAND ${GIT_EXECUTABLE} log -1 "--format=%h, %cs"
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}" OUTPUT_VARIABLE TEMPRA_COMMIT OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/.git/logs/HEAD")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS .git/logs/HEAD)
  endif()
endif()
configure_file(cmake/Version.h.in "${CMAKE_CURRENT_BINARY_DIR}/generated/Version.h")

option(TEMPRA_SANITIZE "Build with the address and undefined-behavior sanitizers" OFF)

add_library(tempraSyntax STATIC
  source/syntax/Comments.cpp
  source/syntax/Declarations.cpp
  source/syntax/Dump.cpp
  source/syntax/Format.cpp
  source/syntax/Lexer.cpp
  source/syntax/Parser.cpp
  source/syntax/Token.cpp
  source/syntax/Walk.cpp
  source/text/CommentText.cpp
  source/text/Diagnostics.cpp
  source/text/SourceFile.cpp)
target_include_directories(tempraSyntax PUBLIC source "${CMAKE_CURRENT_BINARY_DIR}/generated")
if(MSVC)
  target_compile_options(tempraSyntax PUBLIC /W4 /utf-8 /permissive-)
else()
  target_compile_options(tempraSyntax PUBLIC -Wall -Wextra -Wpedantic)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  target_compile_options(tempraSyntax PUBLIC -Wshadow=local) # MSVC warns about this too.
endif()
if(TEMPRA_SANITIZE)
  # LLVM has no information about types, which `vptr` needs.
  target_compile_options(tempraSyntax PUBLIC -fsanitize=address,undefined -fno-sanitize=vptr -fno-sanitize-recover=all -g)
  target_link_options(tempraSyntax PUBLIC -fsanitize=address,undefined)
endif()

# The parser limits how deep code may nest, and that limit assumes this stack.
if(WIN32)
  add_link_options(/STACK:8388608)
  # So that a crash tells the names of the functions.
  add_link_options(/DEBUG /OPT:REF /OPT:NOICF)
endif()

# Without LLVM, only the parser is built. Set CMAKE_PREFIX_PATH to an unpacked
# package from github.com/AlpineCone/LlvmClangLldPackage to get the compiler.
find_package(LLVMClangStatic CONFIG)
if(LLVMClangStatic_FOUND)
  include(cmake/EmbedLibrary.cmake)
  embed_library("${CMAKE_CURRENT_BINARY_DIR}/Library.cpp")
  include(cmake/EmbedArchives.cmake)
  embed_clang_headers("${LLVMClangStatic_RESOURCE_DIR}/include" "${CMAKE_CURRENT_BINARY_DIR}/ClangHeaders.cpp")
  # The number is a little more than the size of what is in the archive.
  foreach(archive IN ITEMS "Linux 8000000" "Windows 100000000" "Glibc 20000000" "Android 20000000" "Macos 1000000"
      "Cpp 14000000")
    separate_arguments(archive)
    list(GET archive 0 name)
    list(GET archive 1 size)
    string(TOLOWER "${name}" file)
    embed_archive("${CMAKE_CURRENT_SOURCE_DIR}/runtime/${file}.tar.zst" Packed${name} ${size} "${CMAKE_CURRENT_BINARY_DIR}/${name}.cpp")
  endforeach()
  if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC" AND CMAKE_CXX_COMPILER_ARCHITECTURE_ID MATCHES "ARM64")
    message(FATAL_ERROR "MSVC generates code for ARM64 that breaks Clang. Use '-G Ninja -DCMAKE_C_COMPILER=clang-cl -DCMAKE_CXX_COMPILER=clang-cl'.")
  endif()
  # The headers of Clang do not compile as C++23 with MSVC.
  add_library(tempraClang OBJECT
    source/backend/Linker.cpp
  source/backend/Pieces.cpp
    source/c/Archives.cpp
    source/c/Cache.cpp
    source/c/Clang.cpp
    source/c/Compile.cpp
    source/c/CppReader.cpp
    source/c/HeaderReader.cpp
    source/c/Headers.cpp
    source/c/ObjectFiles.cpp
    source/c/Progress.cpp
    source/c/SystemLibrary.cpp)
  set_target_properties(tempraClang PROPERTIES CXX_STANDARD 20)
  add_library(tempraCompiler STATIC
    $<TARGET_OBJECTS:tempraClang>
    "${CMAKE_CURRENT_BINARY_DIR}/Android.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/ClangHeaders.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/Cpp.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/Glibc.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/Library.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/Linux.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/Macos.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/Windows.cpp"
    source/backend/Generator.cpp
    source/backend/GeneratorAssembly.cpp
    source/backend/GeneratorAtomics.cpp
    source/backend/GeneratorConstants.cpp
    source/backend/GeneratorDebug.cpp
    source/backend/GeneratorNumbers.cpp
    source/backend/GeneratorSteps.cpp
    source/backend/IndexChecks.cpp
    source/backend/Target.cpp
    source/c/Calls.cpp
    source/comptime/Machine.cpp
    source/comptime/MachineConstants.cpp
    source/comptime/MachineNumbers.cpp
    source/comptime/MachineSteps.cpp
    source/comptime/Memory.cpp
    source/driver/Build.cpp
    source/driver/Clangd.cpp
    source/driver/CompileCommands.cpp
    source/driver/Debug.cpp
    source/driver/Docs.cpp
    source/driver/Explain.cpp
    source/driver/Format.cpp
    source/driver/Options.cpp
    source/driver/PackageList.cpp
    source/driver/Packages.cpp
    source/driver/Prebuilt.cpp
    source/driver/Project.cpp
    source/driver/Tools.cpp
    source/driver/Unchanged.cpp
  source/driver/Upgrade.cpp
    source/server/Answers.cpp
    source/server/Explanations.cpp
    source/server/Fixes.cpp
    source/server/Keywords.cpp
    source/server/LanguageServer.cpp
    source/server/Messages.cpp
    source/server/Methods.cpp
    source/server/Suggestions.cpp
    source/server/Workspace.cpp
    source/middle/Analyze.cpp
    source/middle/Builder.cpp
    source/middle/Glue.cpp
    source/middle/Graph.cpp
    source/middle/Loans.cpp
    source/middle/Moves.cpp
    source/middle/Nulls.cpp
    source/middle/Properties.cpp
    source/middle/Report.cpp
    source/middle/Writer.cpp
    source/semantic/Checker.cpp
    source/semantic/CheckerCalls.cpp
    source/semantic/CheckerConstants.cpp
    source/semantic/CheckerConversions.cpp
    source/semantic/CheckerDeclarations.cpp
    source/semantic/CheckerEditorNames.cpp
    source/semantic/CheckerExpressions.cpp
    source/semantic/CheckerGenerated.cpp
    source/semantic/CheckerGenerics.cpp
    source/semantic/CheckerInterfaces.cpp
    source/semantic/CheckerLayout.cpp
    source/semantic/CheckerLiterals.cpp
    source/semantic/CheckerMessages.cpp
    source/semantic/CheckerOperators.cpp
    source/semantic/CheckerPlaces.cpp
    source/semantic/CheckerReflection.cpp
    source/semantic/CheckerStatements.cpp
    source/semantic/CheckerSwitch.cpp
    source/semantic/CheckerText.cpp
    source/semantic/CheckerThreads.cpp
    source/semantic/CheckerTypeNames.cpp
    source/semantic/CheckerWarnings.cpp
    source/semantic/Floats.cpp
    source/semantic/Index.cpp
    source/semantic/Layout.cpp
    source/semantic/LibraryFiles.cpp
    source/semantic/Module.cpp
    source/semantic/Registers.cpp
    source/semantic/Types.cpp)
  foreach(library IN ITEMS tempraClang tempraCompiler)
    target_link_libraries(${library} PUBLIC tempraSyntax LLVMClangStatic::LLVMClangStatic)
    # As LLVM itself is built.
    if(MSVC)
      target_compile_options(${library} PRIVATE /GR-)
      if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
        target_compile_options(${library} PRIVATE /Zc:preprocessor /external:W0 /wd4244 /wd4702) # Those two are about LLVM.
      endif()
      target_compile_definitions(${library} PRIVATE _CRT_SECURE_NO_WARNINGS CLANG_BUILD_STATIC)
    else()
      target_compile_options(${library} PRIVATE -fno-rtti)
      # GCC takes the number in a small APInt for the address of a large one.
      target_compile_options(${library} PRIVATE $<$<CXX_COMPILER_ID:GNU>:-Wno-free-nonheap-object>)
    endif()
  endforeach()
  if(NOT TARGET LLVMClangStatic::clangd)
    message(FATAL_ERROR "This package of LLVM has no clangd. Get the newest one from github.com/AlpineCone/LlvmClangLldPackage")
  endif()
  add_executable(tempra source/driver/Main.cpp)
  target_link_libraries(tempra PRIVATE tempraCompiler LLVMClangStatic::clangd)
  # Its memory comes from the allocator of Tempra, which MSVC cannot compile. Clang does it there.
  # The sanitizers need their own.
  if(NOT TEMPRA_SANITIZE)
    if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
      find_program(TEMPRA_CLANG clang PATHS "$ENV{ProgramFiles}/LLVM/bin" "$ENV{VCINSTALLDIR}/Tools/Llvm/x64/bin")
      if(TEMPRA_CLANG)
        set(allocator "${CMAKE_CURRENT_BINARY_DIR}/Allocator.obj")
        add_custom_command(OUTPUT "${allocator}"
          COMMAND "${TEMPRA_CLANG}" --target=x86_64-pc-windows-msvc -O2 -c "${CMAKE_CURRENT_SOURCE_DIR}/source/driver/Allocator.c" -o "${allocator}"
          DEPENDS source/driver/Allocator.c runtime/allocator.c VERBATIM)
        target_sources(tempra PRIVATE "${allocator}" source/driver/Memory.cpp)
      else()
        message(STATUS "Clang was not found, so the compiler uses the slower allocator of Windows")
      endif()
    else()
      add_library(tempraAllocator OBJECT source/driver/Allocator.c)
      target_sources(tempra PRIVATE $<TARGET_OBJECTS:tempraAllocator> source/driver/Memory.cpp)
    endif()
  endif()
else()
  message(WARNING "LLVMClangStatic was not found, so only the parser is built")
endif()

enable_testing()
add_executable(parserTests tests/compiler/ParserTests.cpp)
target_link_libraries(parserTests PRIVATE tempraSyntax)
target_compile_definitions(parserTests PRIVATE TEMPRA_ROOT="${CMAKE_CURRENT_SOURCE_DIR}")
add_test(NAME parser COMMAND parserTests)
if(LLVMClangStatic_FOUND)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME check COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/check.py" $<TARGET_FILE:tempra>)
  add_test(NAME run COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/run.py" $<TARGET_FILE:tempra>)
  find_program(NODE_EXECUTABLE node)
  if(NODE_EXECUTABLE)
    add_test(NAME web COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/run.py" $<TARGET_FILE:tempra> --web)
  endif()
  add_test(NAME projects COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/projects.py" $<TARGET_FILE:tempra>)
  add_test(NAME debugger COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/debugger.py" $<TARGET_FILE:tempra>)
  add_test(NAME format COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/format.py" $<TARGET_FILE:tempra>)
  add_test(NAME docs COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/docs.py" $<TARGET_FILE:tempra>)
  add_test(NAME tutorials COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/tutorials.py" $<TARGET_FILE:tempra>)
  add_test(NAME languageServer COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/languageServer.py" $<TARGET_FILE:tempra> 25 1)
  add_test(NAME memory COMMAND Python3::Interpreter "${CMAKE_CURRENT_SOURCE_DIR}/tests/memory.py" $<TARGET_FILE:tempra> 5 1)
endif()
