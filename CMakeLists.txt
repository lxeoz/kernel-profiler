cmake_minimum_required(VERSION 3.25)
# Raise the version in every release: by it, the window knows whether the kprof.exe next to it is its own.
project(KernelProfiler VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

option(KPROF_ASAN "Check every access to memory" OFF)
if(KPROF_ASAN)
    add_compile_options(/fsanitize=address)
else()
    # Load DLLs only from the folder of Windows. kprof runs as administrator, and next to it, in the downloads folder for example,
    # there could be another one with the same name. AddressSanitizer cannot have this: its DLL comes with the compiler.
    add_link_options(/DEPENDENTLOADFLAG:0x800)
endif()

# What every module is compiled and linked with.
add_library(kprof_options INTERFACE)
target_compile_definitions(kprof_options INTERFACE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(kprof_options INTERFACE /W4 /WX /permissive- /utf-8 /Zi)
target_link_options(kprof_options INTERFACE /DEBUG $<$<CONFIG:Release>:/OPT:REF /OPT:ICF>)

add_subdirectory(src)

# The tests are kept outside the repository.
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt")
    enable_testing()
    add_subdirectory(tests)
endif()
