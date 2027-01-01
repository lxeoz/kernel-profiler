#include "base/zip.h"
#include "base/text.h"
#include "base/unique_handle.h"

namespace kprof
{
namespace
{
std::filesystem::path archiver()
{
    // The full path, because the tar.exe of Git may come first in PATH and cannot write a zip.
    wchar_t system[MAX_PATH]{};
    const UINT size = GetSystemDirectoryW(system, MAX_PATH);
    return size && size < MAX_PATH ? std::filesystem::path(system) / L"tar.exe" : std::filesystem::path();
}
}

bool canZip()
{
    std::error_code ignored;
    return std::filesystem::is_regular_file(archiver(), ignored);
}

Result<void> writeZip(const std::filesystem::path& zip, const std::filesystem::path& folder, const std::vector<std::wstring>& names, std::stop_token stop)
{
    const std::filesystem::path program = archiver();
    // The format can hold the IDs and names of the user's account. Leave them empty.
    std::wstring command = L"\"" + program.wstring() + L"\" --format zip --uid 0 --gid 0 --uname \"\" --gname \"\" -c -f \"" + zip.wstring() + L"\"";
    for (const std::wstring& name : names) command += L" \"" + name + L"\"";

    // The job ends the other program if this one dies.
    UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job || !SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) return fail("Could not make the .zip: " + describeWin32(GetLastError()));

    STARTUPINFOW startup{ .cb = sizeof(startup) };
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(program.c_str(), command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_SUSPENDED | BELOW_NORMAL_PRIORITY_CLASS, nullptr, folder.c_str(), &startup, &info))
        return fail("Could not make the .zip: " + describeWin32(GetLastError()));
    const UniqueHandle process(info.hProcess), thread(info.hThread);
    AssignProcessToJobObject(job.get(), process.get());
    ResumeThread(thread.get());

    constexpr DWORD kStopCheckMs = 100;
    while (WaitForSingleObject(process.get(), kStopCheckMs) == WAIT_TIMEOUT)
        if (stop.stop_requested())
        {
            TerminateProcess(process.get(), 1);
            WaitForSingleObject(process.get(), INFINITE);
        }
    DWORD code = 1;
    GetExitCodeProcess(process.get(), &code);
    if (!code && !stop.stop_requested()) return {};
    std::error_code ignored;
    std::filesystem::remove(zip, ignored);
    return fail(stop.stop_requested() ? "Canceled." : "Windows could not make the .zip.");
}
}
