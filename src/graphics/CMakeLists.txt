add_subdirectory(${PROJECT_SOURCE_DIR}/third_party/presentdata ${CMAKE_BINARY_DIR}/third_party/presentdata)
kprof_module(graphics
    SOURCES
        frame_gpu.cpp
        frame_tracker.cpp
        game_markers.cpp
        gpu_events.cpp
        gpu_timeline.cpp
        graphics_collector.cpp
        memory_waits.cpp
        scheduling_log.cpp
    DEPENDS kprof_base kprof_model
    SYSTEM presentdata)
