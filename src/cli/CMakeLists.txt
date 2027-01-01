# A library separate from the executable so that it can be tested.
kprof_module(cli
    SOURCES options.cpp stop_signal.cpp requests.cpp capture_commands.cpp trace_commands.cpp pack_command.cpp session_command.cpp
        live_watch.cpp recording_service.cpp
        text_report.cpp findings_report.cpp frame_report.cpp file_report.cpp event_report.cpp network_report.cpp memory_report.cpp audio_report.cpp gpu_report.cpp code_report.cpp counter_report.cpp diff_report.cpp
    DEPENDS kprof_base kprof_analysis kprof_capture kprof_remote kprof_trace kprof_symbols kprof_session
    SYSTEM user32)

add_executable(kprof main.cpp)
target_link_libraries(kprof PRIVATE kprof_cli)
set_target_properties(kprof PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
