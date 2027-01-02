#include "capture/services.h"
#include "base/text.h"

#include <windows.h>
#include <winsvc.h>
#include <algorithm>
#include <memory>
#include <vector>

namespace kprof
{
namespace
{
constexpr DWORD kCopyOfUser = 0x80;     // SERVICE_USERSERVICE_INSTANCE

struct CloseService { void operator()(SC_HANDLE service) const { CloseServiceHandle(service); } };
}

std::string_view withoutUserSuffix(std::string_view name)
{
    const size_t at = name.rfind('_');
    if (at == std::string_view::npos || at == 0 || at + 1 == name.size()) return name;
    const bool number = std::ranges::all_of(name.substr(at + 1), [](char c) { return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); });
    return number ? name.substr(0, at) : name;
}

std::string queryServices()
{
    const std::unique_ptr<SC_HANDLE__, CloseService> manager(OpenSCManagerW(nullptr, nullptr, SC_MANAGER_ENUMERATE_SERVICE));
    if (!manager) return {};
    std::string text;
    std::vector<BYTE> room(256 * 1024);         // the most that Windows accepts; what does not fit comes with the next call
    DWORD resume = 0;
    for (;;)
    {
        DWORD missing = 0, count = 0;
        const bool all = EnumServicesStatusExW(manager.get(), SC_ENUM_PROCESS_INFO, SERVICE_WIN32, SERVICE_ACTIVE, room.data(), (DWORD)room.size(), &missing, &count, &resume, nullptr);
        if (!all && GetLastError() != ERROR_MORE_DATA) return {};
        const auto* services = reinterpret_cast<const ENUM_SERVICE_STATUS_PROCESSW*>(room.data());
        for (DWORD i = 0; i < count; ++i)
        {
            const SERVICE_STATUS_PROCESS& status = services[i].ServiceStatusProcess;
            if (!status.dwProcessId) continue;
            const std::string title = narrow(services[i].lpDisplayName);
            std::string name(status.dwServiceType & kCopyOfUser ? withoutUserSuffix(title) : std::string_view(title));
            std::ranges::replace_if(name, [](unsigned char c) { return c < 0x20 || c == 0x7F; }, ' ');
            if (!name.empty()) text += std::to_string(status.dwProcessId) + " " + name + "\n";
        }
        if (all || !count) return text;
    }
}
}
