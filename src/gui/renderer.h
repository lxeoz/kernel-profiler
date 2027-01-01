#pragma once
#include "base/error.h"
#include "gui/image_file.h"
#include <windows.h>
#include <imgui.h>
#include <memory>

namespace kprof::gui
{
// Direct3D 11 and the ImGui backend that draws with it. If the device is lost (driver update, GPU
// reset) it creates everything again, and the rest of the program does not notice.
class Renderer
{
public:
    // Without a visible window (offscreen) it draws to a texture that capture() can read.
    static Result<std::unique_ptr<Renderer>> create(HWND window, uint32_t width, uint32_t height, bool offscreen);
    ~Renderer();

    void beginFrame();
    bool draw(ImDrawData* data);        // false: no GPU yet; try again later
    void resize(uint32_t width, uint32_t height);
    bool recreate();                    // drops the device and starts from scratch
    Result<Image> capture();

    // Draws a list into an image, without touching the window. Call it outside a frame, with a list made in the last one, so that the
    // glyphs it needs are already on the card. It fails if the device was lost: draw another frame and try again with a new list.
    Result<Image> render(ImDrawList& list, uint32_t width, uint32_t height, ImU32 background);
    // A picture for the interface to show, which survives the loss of the device. An empty image removes it.
    void setPicture(Image picture);
    ImTextureID picture();              // ask for it in every frame, because it can change; 0 = there is none

private:
    struct State;
    explicit Renderer(std::unique_ptr<State> state);
    std::unique_ptr<State> state_;
};
}
