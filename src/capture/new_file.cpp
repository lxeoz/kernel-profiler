#include "capture/new_file.h"

#include <aclapi.h>
#include <sddl.h>
#include <cstring>
#include <memory>

namespace kprof
{
namespace
{
// Full access for the system and administrators. The owner of a file can always change its permissions unless there is an entry
// for it, so the last one only lets it read them.
constexpr wchar_t kOnlyAdministrators[] = L"D:P(A;;FA;;;SY)(A;;FA;;;BA)(A;;RC;;;OW)";

// Removes its own permissions, so that only those inherited from the folder are left. It fails on disks without permissions, which need nothing.
bool giveBack(HANDLE file)
{
    ACL none{};
    return InitializeAcl(&none, sizeof(none), ACL_REVISION)
        && SetSecurityInfo(file, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION | UNPROTECTED_DACL_SECURITY_INFORMATION, nullptr, nullptr, &none, nullptr) == ERROR_SUCCESS;
}

bool onlyForAdministrators(HANDLE file)
{
    PSECURITY_DESCRIPTOR raw = nullptr, rawExpected = nullptr;
    PACL list = nullptr, expected = nullptr;
    if (GetSecurityInfo(file, SE_FILE_OBJECT, DACL_SECURITY_INFORMATION, nullptr, nullptr, &list, nullptr, &raw) != ERROR_SUCCESS) return false;
    const std::unique_ptr<void, LocalFreeDeleter> found(raw);
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kOnlyAdministrators, SDDL_REVISION_1, &rawExpected, nullptr)) return false;
    const std::unique_ptr<void, LocalFreeDeleter> wanted(rawExpected);
    SECURITY_DESCRIPTOR_CONTROL control = 0;
    DWORD revision = 0;
    BOOL present = FALSE, defaulted = FALSE;
    if (!GetSecurityDescriptorControl(raw, &control, &revision) || !(control & SE_DACL_PROTECTED)) return false;
    if (!GetSecurityDescriptorDacl(rawExpected, &present, &expected, &defaulted) || !list || !expected || list->AceCount != expected->AceCount) return false;
    for (DWORD i = 0; i < list->AceCount; ++i)
    {
        void *a = nullptr, *b = nullptr;
        if (!GetAce(list, i, &a) || !GetAce(expected, i, &b)) return false;
        const WORD size = static_cast<ACE_HEADER*>(a)->AceSize;
        if (size != static_cast<ACE_HEADER*>(b)->AceSize || memcmp(a, b, size) != 0) return false;
    }
    return true;
}
}

std::expected<NewFile, unsigned long> NewFile::create(std::filesystem::path path)
{
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(kOnlyAdministrators, SDDL_REVISION_1, &raw, nullptr)) return std::unexpected(GetLastError());
    const std::unique_ptr<void, LocalFreeDeleter> descriptor(raw);
    SECURITY_ATTRIBUTES attributes{ sizeof(attributes), raw, FALSE };
    // FILE_FLAG_OPEN_REPARSE_POINT: a link with this name counts as an existing file. Without it, the
    // target of a broken link would be created.
    UniqueHandle handle(CreateFileW(path.c_str(), GENERIC_READ | WRITE_DAC, FILE_SHARE_READ | FILE_SHARE_WRITE, &attributes, CREATE_NEW,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    if (!handle) return std::unexpected(GetLastError());
    return NewFile(std::move(path), std::move(handle));
}

NewFile::~NewFile()
{
    if (handle_) giveBack(handle_.get());
}

bool NewFile::recover(const std::filesystem::path& path)
{
    // Not shared for writing: if somebody is still writing it, this fails.
    const UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ | WRITE_DAC, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr));
    BY_HANDLE_FILE_INFORMATION info{};
    if (!file || !GetFileInformationByHandle(file.get(), &info)) return false;
    if ((info.dwFileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) || info.nNumberOfLinks != 1) return false;
    return onlyForAdministrators(file.get()) && giveBack(file.get());
}

void NewFile::remove()
{
    handle_ = UniqueHandle();
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
}
}
