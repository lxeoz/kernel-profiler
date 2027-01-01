#include "gui/image_file.h"

#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace kprof::gui
{
namespace
{
HRESULT encode(const Image& image, IWICImagingFactory* factory, IStream* stream)
{
    // Without alpha, because the image is opaque.
    std::vector<uint8_t> bgr;
    bgr.reserve(image.rgba.size() / 4 * 3);
    for (size_t i = 0; i + 3 < image.rgba.size(); i += 4) bgr.insert(bgr.end(), { image.rgba[i + 2], image.rgba[i + 1], image.rgba[i] });

    ComPtr<IWICBitmapEncoder> encoder;
    ComPtr<IWICBitmapFrameEncode> frame;
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    const UINT stride = image.width * 3;
    HRESULT hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, nullptr);
    if (SUCCEEDED(hr)) hr = frame->Initialize(nullptr);
    if (SUCCEEDED(hr)) hr = frame->SetSize(image.width, image.height);
    if (SUCCEEDED(hr)) hr = frame->SetPixelFormat(&format);
    if (SUCCEEDED(hr) && format != GUID_WICPixelFormat24bppBGR) hr = E_UNEXPECTED;
    if (SUCCEEDED(hr)) hr = frame->WritePixels(image.height, stride, (UINT)bgr.size(), bgr.data());
    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    return hr;
}
}

Result<void> savePng(const Image& image, const std::filesystem::path& file)
{
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) hr = stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE);
    if (SUCCEEDED(hr)) hr = encode(image, factory.Get(), stream.Get());
    if (FAILED(hr)) return fail("Could not save the image: " + describeWin32((unsigned long)hr));
    return {};
}

Result<std::vector<uint8_t>> pngOf(const Image& image)
{
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IStream> stream;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(nullptr, TRUE, &stream);
    if (SUCCEEDED(hr)) hr = encode(image, factory.Get(), stream.Get());
    STATSTG info{};
    if (SUCCEEDED(hr)) hr = stream->Stat(&info, STATFLAG_NONAME);
    std::vector<uint8_t> bytes((size_t)info.cbSize.QuadPart);
    ULONG read = 0;
    if (SUCCEEDED(hr)) hr = stream->Seek({}, STREAM_SEEK_SET, nullptr);
    if (SUCCEEDED(hr)) hr = stream->Read(bytes.data(), (ULONG)bytes.size(), &read);
    if (SUCCEEDED(hr) && read != bytes.size()) hr = E_UNEXPECTED;
    if (FAILED(hr)) return fail("Could not make the image: " + describeWin32((unsigned long)hr));
    return bytes;
}
}
