kprof_module(session SOURCES
    background.cpp
    capture_copy.cpp
    capture_library.cpp
    code_loader.cpp
    developer_file.cpp
    document.cpp
    driver_names.cpp
    name_table.cpp
    other_capture.cpp
    play_session.cpp
    selection.cpp
    session_files.cpp
    session_library.cpp
    session_summary.cpp
    symbol_storage.cpp
    DEPENDS kprof_base kprof_model kprof_trace kprof_symbols kprof_analysis SYSTEM user32)
