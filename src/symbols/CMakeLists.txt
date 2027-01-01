add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/zydis ${CMAKE_BINARY_DIR}/third_party/zydis)
kprof_module(symbols
    SOURCES
        dbghelp_session.cpp
        device_paths.cpp
        disassembler.cpp
        file_version.cpp
        image_description.cpp
        local_path.cpp
        module_symbols.cpp
        name_pack.cpp
        pe_image.cpp
        pe_links.cpp
        pe_reader.cpp
        signature.cpp
        source_finder.cpp
        symbol_cache.cpp
        symbol_server.cpp
        symbolizer.cpp
    DEPENDS kprof_base kprof_model
    SYSTEM bcrypt crypt32 dbghelp version winhttp wintrust zydis)
