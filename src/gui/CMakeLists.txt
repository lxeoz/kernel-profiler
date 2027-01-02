option(KPROF_GUI "Build the graphical interface" ON)
if(NOT KPROF_GUI)
    return()
endif()

# Dear ImGui 1.93.1, docking branch. The commit pins the version and the hash, the contents.
include(FetchContent)
FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/144727fad6ded3055d388dadc4072c9c25ee1891.tar.gz
    URL_HASH SHA256=030bb83d923df2e51ab9ec0b899675ec677b7644caf93851f13994a0723b3ce5)
FetchContent_MakeAvailable(imgui)

# Without kprof_options: third-party code is not held to /W4 /WX.
add_library(imgui STATIC
    ${imgui_SOURCE_DIR}/imgui.cpp
    ${imgui_SOURCE_DIR}/imgui_draw.cpp
    ${imgui_SOURCE_DIR}/imgui_tables.cpp
    ${imgui_SOURCE_DIR}/imgui_widgets.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_win32.cpp
    ${imgui_SOURCE_DIR}/backends/imgui_impl_dx11.cpp)
target_include_directories(imgui SYSTEM PUBLIC ${imgui_SOURCE_DIR} ${imgui_SOURCE_DIR}/backends)
target_compile_definitions(imgui PUBLIC IMGUI_DISABLE_OBSOLETE_FUNCTIONS IMGUI_DISABLE_DEMO_WINDOWS IMGUI_IMPL_WIN32_DISABLE_GAMEPAD)
target_link_libraries(imgui PUBLIC d3d11 dxgi d3dcompiler dwmapi)

# What does not depend on the program or its views, so that it can be tested.
kprof_module(gui_core SOURCES window.cpp renderer.cpp theme.cpp image_file.cpp clipboard_image.cpp settings.cpp recorder.cpp notices.cpp sounds.cpp code_colors.cpp
    DEPENDS kprof_base kprof_remote imgui SYSTEM delayimp ole32 shell32 windowscodecs winmm)

# Views are picked up on their own: adding one does not touch this file.
file(GLOB views CONFIGURE_DEPENDS views/*.cpp)
enable_language(RC)
add_executable(kprof-gui WIN32
    icon.rc
    main.cpp app.cpp app_chrome.cpp arguments.cpp copy_window.cpp developer_window.cpp export_window.cpp file_dialog.cpp file_writing.cpp glossary_window.cpp keyboard.cpp notice_bar.cpp quick_open.cpp report_window.cpp session_chart.cpp session_page.cpp session_tracker.cpp settings_window.cpp share_window.cpp shortcuts_window.cpp slow_frame_keys.cpp start_page.cpp
    view.cpp widgets.cpp ${views} kprof-gui.manifest)
target_include_directories(kprof-gui PRIVATE "$<$<COMPILE_LANGUAGE:RC>:${CMAKE_CURRENT_SOURCE_DIR}>")
target_link_libraries(kprof-gui PRIVATE kprof_session kprof_gui_core delayimp ole32 shell32)
# Direct3D brings other DLLs with it: it has to wait until main has restricted where they come from.
target_link_options(kprof-gui PRIVATE /DELAYLOAD:d3d11.dll)
set_target_properties(kprof-gui PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
