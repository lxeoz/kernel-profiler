#include "capture/disks.h"
#include "base/text.h"
#include "base/unique_handle.h"

#include <windows.h>
#include <winioctl.h>
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <map>

namespace kprof
{
namespace
{
// Maker and model. The serial number is left out.
std::string modelOf(HANDLE volume)
{
    STORAGE_PROPERTY_QUERY query{ StorageDeviceProperty, PropertyStandardQuery, {} };
    alignas(STORAGE_DEVICE_DESCRIPTOR) char buffer[1024]{};
    DWORD size = 0;
    if (!DeviceIoControl(volume, IOCTL_STORAGE_QUERY_PROPERTY, &query, sizeof(query), buffer, sizeof(buffer) - 1, &size, nullptr)) return {};
    const auto& device = *reinterpret_cast<const STORAGE_DEVICE_DESCRIPTOR*>(buffer);
    std::string model;
    for (DWORD offset : { device.VendorIdOffset, device.ProductIdOffset })
    {
        if (!offset || offset >= sizeof(buffer)) continue;
        std::string part(buffer + offset, strnlen(buffer + offset, sizeof(buffer) - offset));
        part.erase(0, part.find_first_not_of(' '));
        part.erase(part.find_last_not_of(' ') + 1);
        if (part.empty() || part == "NVMe") continue;       // the bus, not a maker
        model += (model.empty() ? "" : " ") + part;
    }
    return model;
}
}

Environment queryDisks()
{
    struct Disk { std::string model, drives; };
    std::map<DWORD, Disk> disks;
    Environment result;
    for (wchar_t letter = L'A'; letter <= L'Z'; ++letter)
    {
        const wchar_t root[] = { letter, L':', L'\\', 0 }, drive[] = { letter, L':', 0 };
        wchar_t device[256];
        // Only disks of this PC: asking about a network drive would go through the network.
        if (GetDriveTypeW(root) != DRIVE_FIXED || !QueryDosDeviceW(drive, device, (DWORD)std::size(device))) continue;
        result.emplace_back(std::string("drive_") + (char)letter, narrow(device));

        // Opened without read access, which does not wake a sleeping disk.
        UniqueHandle volume(CreateFileW((std::wstring(L"\\\\.\\") + drive).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr));
        STORAGE_DEVICE_NUMBER number{};
        DWORD size = 0;
        if (!volume || !DeviceIoControl(volume.get(), IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &number, sizeof(number), &size, nullptr)) continue;
        Disk& disk = disks[number.DeviceNumber];
        if (disk.model.empty()) disk.model = modelOf(volume.get());
        disk.drives += (disk.drives.empty() ? "" : " ") + narrow(drive);
    }
    for (const auto& [number, disk] : disks)
        result.emplace_back("disk_" + std::to_string(number), (disk.model.empty() ? "Unknown model" : disk.model) + " (" + disk.drives + ")");
    return result;
}
}
