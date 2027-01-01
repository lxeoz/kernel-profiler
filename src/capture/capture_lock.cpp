#include "capture/capture_lock.h"

#include <sddl.h>
#include <memory>

namespace kprof
{
namespace
{
constexpr wchar_t kNamespace[] = L"Kernel-Profiler";
constexpr wchar_t kMutex[] = L"Kernel-Profiler\\Capture";

// Says which processes can use the namespace.
struct Boundary
{
    HANDLE handle = CreateBoundaryDescriptorW(kNamespace, 0);
    ~Boundary() { if (handle) DeleteBoundaryDescriptor(handle); }

    bool onlyAdministrators()
    {
        BYTE sid[SECURITY_MAX_SID_SIZE];
        DWORD size = sizeof(sid);
        return handle && CreateWellKnownSid(WinBuiltinAdministratorsSid, nullptr, sid, &size) && AddSIDToBoundaryDescriptor(&handle, sid);
    }
};
}

CaptureLock::~CaptureLock()
{
    mutex_ = UniqueHandle();
    if (namespace_) ClosePrivateNamespace(namespace_, 0);
}

DWORD CaptureLock::acquire()
{
    // Another administrator's capture must be seen as such, not as an access error.
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:(A;;GA;;;SY)(A;;GA;;;BA)", SDDL_REVISION_1, &raw, nullptr)) return GetLastError();
    std::unique_ptr<void, LocalFreeDeleter> descriptor(raw);
    SECURITY_ATTRIBUTES attributes{ sizeof(attributes), raw, FALSE };

    Boundary boundary;
    if (!boundary.onlyAdministrators()) return GetLastError();
    // One that exists can disappear before it is opened, if the capture that had it ends.
    for (int attempt = 0; !namespace_ && attempt < 5; ++attempt)
    {
        namespace_ = CreatePrivateNamespaceW(&attributes, boundary.handle, kNamespace);
        if (!namespace_ && GetLastError() == ERROR_ALREADY_EXISTS) namespace_ = OpenPrivateNamespaceW(boundary.handle, kNamespace);
    }
    // ERROR_DUP_NAME: this process already has it open.
    if (!namespace_) return GetLastError() == ERROR_DUP_NAME ? ERROR_ALREADY_EXISTS : GetLastError();

    HANDLE mutex = CreateMutexW(&attributes, FALSE, kMutex);
    const DWORD status = GetLastError();
    mutex_ = UniqueHandle(mutex);
    if (mutex && status != ERROR_ALREADY_EXISTS) return ERROR_SUCCESS;
    mutex_ = UniqueHandle();
    return status;
}
}
