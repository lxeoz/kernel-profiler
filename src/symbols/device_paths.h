#pragma once
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace kprof
{
// Turns the paths that the kernel gives into paths with a drive letter.
class DevicePaths
{
public:
    struct Volume
    {
        std::wstring device;    // \Device\HarddiskVolume3
        std::wstring drive;     // C:
    };

    static DevicePaths fromSystem();
    DevicePaths(std::wstring windowsDir, std::vector<Volume> volumes);

    // Empty for network paths: the trace may come from another PC, and opening one would send the
    // user's credentials to the server that the trace names.
    std::optional<std::wstring> toDos(std::wstring_view kernelPath) const;

private:
    std::wstring windowsDir_;   // no trailing slash
    std::vector<Volume> volumes_;
};
}
