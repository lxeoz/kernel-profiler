kprof_module(base
    SOURCES
        clock.cpp
        data_folder.cpp
        error.cpp
        identity.cpp
        json.cpp
        text.cpp
        version.cpp
        zip.cpp)
set_source_files_properties(version.cpp PROPERTIES COMPILE_DEFINITIONS "KPROF_VERSION=\"${PROJECT_VERSION}\"")
