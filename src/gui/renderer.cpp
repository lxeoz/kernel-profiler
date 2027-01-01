#include "gui/renderer.h"
#include "gui/theme.h"

#include <algorithm>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <imgui_impl_dx11.h>
#include <imgui_impl_win32.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace kprof::gui
{
namespace
{
constexpr DXGI_FORMAT kFormat = DXGI_FORMAT_R8G8B8A8_UNORM;
}

struct Renderer::State
{
    HWND window = nullptr;
    uint32_t width = 0, height = 0;
    bool offscreen = false;

    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGISwapChain1> swapChain;      // only with a window
    ComPtr<ID3D11Texture2D> texture;        // only without one
    ComPtr<ID3D11RenderTargetView> target;
    bool attached = false;                  // ImGui is using this device
    bool ready = false;             // ImGui has begun a frame with it, which creates its shaders
    Image picture;
    ComPtr<ID3D11ShaderResourceView> pictureView;       // created from the picture when it is first needed

    HRESULT createDevice()
    {
        constexpr D3D_FEATURE_LEVEL kLevels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_0 };
        HRESULT hr = E_FAIL;
        // Without a usable card (remote desktop, virtual machine) it renders in software.
        for (D3D_DRIVER_TYPE type : { D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP })
        {
            hr = D3D11CreateDevice(nullptr, type, nullptr, D3D11_CREATE_DEVICE_SINGLETHREADED, kLevels, ARRAYSIZE(kLevels),
                D3D11_SDK_VERSION, &device, nullptr, &context);
            if (SUCCEEDED(hr)) break;
        }
        return hr;
    }

    HRESULT createSwapChain()
    {
        ComPtr<IDXGIDevice1> dxgi;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIFactory2> factory;
        HRESULT hr = device.As(&dxgi);
        if (SUCCEEDED(hr)) hr = dxgi->SetMaximumFrameLatency(1);
        if (SUCCEEDED(hr)) hr = dxgi->GetAdapter(&adapter);
        if (SUCCEEDED(hr)) hr = adapter->GetParent(IID_PPV_ARGS(&factory));
        if (FAILED(hr)) return hr;
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = kFormat;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Scaling = DXGI_SCALING_NONE;   // so that the image is not stretched while the window is resized
        hr = factory->CreateSwapChainForHwnd(device.Get(), window, &desc, nullptr, nullptr, &swapChain);
        if (SUCCEEDED(hr)) factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        return hr;
    }

    HRESULT createTarget()
    {
        ComPtr<ID3D11Texture2D> buffer;
        HRESULT hr = S_OK;
        if (offscreen)
        {
            CD3D11_TEXTURE2D_DESC desc(kFormat, width, height, 1, 1, D3D11_BIND_RENDER_TARGET);
            hr = device->CreateTexture2D(&desc, nullptr, texture.ReleaseAndGetAddressOf());
            buffer = texture;
        }
        else hr = swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer));
        return SUCCEEDED(hr) ? device->CreateRenderTargetView(buffer.Get(), nullptr, target.ReleaseAndGetAddressOf()) : hr;
    }

    HRESULT create()
    {
        HRESULT hr = createDevice();
        if (SUCCEEDED(hr) && !offscreen) hr = createSwapChain();
        if (SUCCEEDED(hr)) hr = createTarget();
        if (SUCCEEDED(hr) && !(attached = ImGui_ImplDX11_Init(device.Get(), context.Get()))) hr = E_FAIL;
        if (FAILED(hr)) release();
        return hr;
    }

    Result<Image> read(ID3D11Texture2D* source, uint32_t columns, uint32_t rows)
    {
        CD3D11_TEXTURE2D_DESC desc(kFormat, columns, rows, 1, 1, 0, D3D11_USAGE_STAGING, D3D11_CPU_ACCESS_READ);
        ComPtr<ID3D11Texture2D> copy;
        D3D11_MAPPED_SUBRESOURCE mapped{};
        HRESULT hr = device->CreateTexture2D(&desc, nullptr, &copy);
        if (SUCCEEDED(hr))
        {
            context->CopyResource(copy.Get(), source);
            hr = context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped);
        }
        if (FAILED(hr)) return fail("Could not read the image: " + describeWin32((unsigned long)hr));

        Image image{ columns, rows, {} };
        const size_t row = (size_t)columns * 4;
        image.rgba.reserve(row * rows);
        for (uint32_t y = 0; y < rows; ++y)
        {
            auto* line = static_cast<const uint8_t*>(mapped.pData) + (size_t)y * mapped.RowPitch;
            image.rgba.insert(image.rgba.end(), line, line + row);
        }
        context->Unmap(copy.Get(), 0);
        return image;
    }

    void release()
    {
        if (attached) ImGui_ImplDX11_Shutdown();
        attached = ready = false;
        if (context) context->ClearState();
        pictureView.Reset();
        target.Reset();
        texture.Reset();
        swapChain.Reset();
        context.Reset();
        device.Reset();
    }

    ~State() { release(); }
};

Renderer::Renderer(std::unique_ptr<State> state) : state_(std::move(state))
{
}

Renderer::~Renderer() = default;

Result<std::unique_ptr<Renderer>> Renderer::create(HWND window, uint32_t width, uint32_t height, bool offscreen)
{
    auto state = std::make_unique<State>();
    state->window = window;
    state->width = std::max(width, 1u);
    state->height = std::max(height, 1u);
    state->offscreen = offscreen;
    if (HRESULT hr = state->create(); FAILED(hr)) return fail("Could not start Direct3D 11: " + describeWin32((unsigned long)hr));
    return std::unique_ptr<Renderer>(new Renderer(std::move(state)));
}

bool Renderer::recreate()
{
    if (state_->attached)
    {
        state_->release();
        // Releasing the device also deletes the data that ImGui keeps for the main window, so this backend has to start again too.
        ImGui_ImplWin32_Shutdown();
        ImGui_ImplWin32_Init(state_->window);
    }
    return SUCCEEDED(state_->create());
}

void Renderer::beginFrame()
{
    if (state_->attached) ImGui_ImplDX11_NewFrame(), state_->ready = true;
}

bool Renderer::draw(ImDrawData* data)
{
    State& s = *state_;
    // The draw data is for the lost device. Create another device and wait for a new frame.
    if (!s.attached) { recreate(); return false; }

    const ImVec4 background = ImGui::ColorConvertU32ToFloat4(palette().surface);
    s.context->OMSetRenderTargets(1, s.target.GetAddressOf(), nullptr);
    s.context->ClearRenderTargetView(s.target.Get(), &background.x);
    ImGui_ImplDX11_RenderDrawData(data);
    HRESULT hr = s.offscreen ? s.device->GetDeviceRemovedReason() : s.swapChain->Present(1, 0);
    if (SUCCEEDED(hr)) return true;
    recreate();
    return false;
}

void Renderer::resize(uint32_t width, uint32_t height)
{
    State& s = *state_;
    if (!width || !height || (width == s.width && height == s.height)) return;
    s.width = width;
    s.height = height;
    if (!s.attached) return;
    s.context->OMSetRenderTargets(0, nullptr, nullptr);
    s.target.Reset();
    HRESULT hr = s.offscreen ? S_OK : s.swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0);
    if (SUCCEEDED(hr)) hr = s.createTarget();
    if (FAILED(hr)) recreate();
}

Result<Image> Renderer::capture()
{
    if (!state_->texture) return fail("Nothing has been rendered yet.");
    return state_->read(state_->texture.Get(), state_->width, state_->height);
}

Result<Image> Renderer::render(ImDrawList& list, uint32_t width, uint32_t height, ImU32 background)
{
    State& s = *state_;
    // The device may have been lost in the frame that made the list. ImGui creates its shaders again in the next one.
    if (!s.ready) return fail("There is no graphics card to draw it with.");
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    CD3D11_TEXTURE2D_DESC desc(kFormat, width, height, 1, 1, D3D11_BIND_RENDER_TARGET);
    HRESULT hr = s.device->CreateTexture2D(&desc, nullptr, &texture);
    if (SUCCEEDED(hr)) hr = s.device->CreateRenderTargetView(texture.Get(), nullptr, &target);
    if (FAILED(hr)) return fail("Could not make the image: " + describeWin32((unsigned long)hr));

    ImDrawData data;
    data.DisplaySize = { (float)width, (float)height };
    data.FramebufferScale = { 1, 1 };
    data.AddDrawList(&list);
    data.Textures = &ImGui::GetPlatformIO().Textures;
    data.Valid = true;
    const ImVec4 color = ImGui::ColorConvertU32ToFloat4(background);
    s.context->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    s.context->ClearRenderTargetView(target.Get(), &color.x);
    ImGui_ImplDX11_RenderDrawData(&data);
    s.context->OMSetRenderTargets(0, nullptr, nullptr);     // draw() sets the one of the window every time
    if (hr = s.device->GetDeviceRemovedReason(); FAILED(hr)) return fail("The graphics card went away: " + describeWin32((unsigned long)hr));
    return s.read(texture.Get(), width, height);
}

void Renderer::setPicture(Image picture)
{
    state_->picture = std::move(picture);
    state_->pictureView.Reset();
}

ImTextureID Renderer::picture()
{
    State& s = *state_;
    if (!s.pictureView && s.attached && !s.picture.rgba.empty())
    {
        ComPtr<ID3D11Texture2D> texture;
        CD3D11_TEXTURE2D_DESC desc(kFormat, s.picture.width, s.picture.height, 1, 1, D3D11_BIND_SHADER_RESOURCE);
        const D3D11_SUBRESOURCE_DATA pixels{ s.picture.rgba.data(), s.picture.width * 4, 0 };
        if (SUCCEEDED(s.device->CreateTexture2D(&desc, &pixels, &texture))) s.device->CreateShaderResourceView(texture.Get(), nullptr, &s.pictureView);
    }
    return (ImTextureID)(uintptr_t)s.pictureView.Get();
}
}
