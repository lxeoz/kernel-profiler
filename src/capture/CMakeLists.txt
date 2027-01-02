kprof_module(capture
    SOURCES
        capture_lock.cpp
        capture_session.cpp
        counter_plan.cpp
        disks.cpp
        environment.cpp
        environment_event.cpp
        etl_file.cpp
        flight_recorder.cpp
        gpu_meter.cpp
        graphics_providers.cpp
        graphics_watch.cpp
        hardware_counters.cpp
        input_meter.cpp
        kernel_session.cpp
        live_frames.cpp
        managed_code.cpp
        mark_writer.cpp
        network_meter.cpp
        network_slices.cpp
        new_file.cpp
        output_folder.cpp
        present_listener.cpp
        private_listener.cpp
        processor_layout.cpp
        recording_limit.cpp
        screens.cpp
        services.cpp
        session_properties.cpp
        system_providers.cpp
    DEPENDS kprof_base
    SYSTEM advapi32 delayimp dxgi gdi32 ntdll powrprof user32)
# These import other DLLs without saying from which folder. Since they are loaded on first use, the folders that the program
# has allowed by then apply to them.
target_link_options(kprof_capture INTERFACE /DELAYLOAD:powrprof.dll /DELAYLOAD:dxgi.dll)
