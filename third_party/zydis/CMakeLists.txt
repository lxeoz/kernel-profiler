# Built with its own options: third-party code does not meet ours.
enable_language(C)
add_library(zydis STATIC Zydis.c)
target_include_directories(zydis SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(zydis PUBLIC ZYDIS_STATIC_BUILD ZYCORE_STATIC_BUILD)
target_compile_options(zydis PRIVATE /W3 /utf-8 /Zi)
