# PresentData from PresentMon. Built with its own options: third-party code does not meet ours.
add_library(presentdata STATIC
    PresentData/GpuTrace.cpp
    PresentData/InterPresentActivity.cpp
    PresentData/NvidiaTraceConsumer.cpp
    PresentData/PresentMonTraceConsumer.cpp
    PresentData/TraceConsumer.cpp
    PresentData/TraceLogging.cpp
    debug_stubs.cpp)
target_include_directories(presentdata SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(presentdata
    PUBLIC PRESENTMON_ENABLE_DEBUG_TRACE=0
    # Its asserts would take the trace as valid; with corrupt data the event is dropped.
    PRIVATE NDEBUG UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN _WIN32_WINNT=0x0A00)
target_compile_options(presentdata PRIVATE /W3 /permissive- /utf-8 /Zi "/FI${CMAKE_CURRENT_SOURCE_DIR}/no_output.h")
target_link_libraries(presentdata PUBLIC tdh)
