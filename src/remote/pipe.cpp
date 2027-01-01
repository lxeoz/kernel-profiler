#include "remote/pipe.h"

#include <objbase.h>
#include <sddl.h>
#include <memory>

namespace kprof::remote
{
namespace
{
constexpr wchar_t kFolder[] = L"\\\\.\\pipe\\";

UniqueHandle newEvent() { return UniqueHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr)); }
}

std::wstring uniqueName(const wchar_t* prefix)
{
    GUID id{};
    wchar_t text[40]{};
    if (FAILED(CoCreateGuid(&id)) || !StringFromGUID2(id, text, ARRAYSIZE(text))) return {};
    return std::wstring(prefix).append(text + 1, 36);
}

Pipe::Pipe(HANDLE handle) : handle_(handle), arrived_(newEvent()), sent_(newEvent()), buffer_(Message::kMaxBytes, '\0') {}

Pipe::~Pipe()
{
    // Windows writes into buffer_ until the cancelled read has really ended.
    DWORD ignored = 0;
    if (pending_ && (CancelIoEx(handle_.get(), &reading_) || GetLastError() != ERROR_NOT_FOUND)) GetOverlappedResult(handle_.get(), &reading_, &ignored, TRUE);
}

Result<std::unique_ptr<Pipe>> Pipe::create(std::wstring& name)
{
    name = uniqueName(L"Kernel-Profiler-");
    if (name.empty()) return fail("Could not create an identifier.");

    // Administrators can also open it, because the user may have given permission with another account.
    PSECURITY_DESCRIPTOR raw = nullptr;
    if (!ConvertStringSecurityDescriptorToSecurityDescriptorW(L"D:P(A;;GA;;;OW)(A;;GA;;;SY)(A;;GRGW;;;BA)", SDDL_REVISION_1, &raw, nullptr))
        return fail(describeWin32(GetLastError()));
    std::unique_ptr<void, LocalFreeDeleter> descriptor(raw);
    SECURITY_ATTRIBUTES attributes{ sizeof(attributes), raw, FALSE };
    constexpr DWORD kSize = 4 * (DWORD)Message::kMaxBytes;
    HANDLE handle = CreateNamedPipeW((kFolder + name).c_str(), PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED | FILE_FLAG_FIRST_PIPE_INSTANCE,
        PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_REJECT_REMOTE_CLIENTS, 1, kSize, kSize, 0, &attributes);
    if (handle == INVALID_HANDLE_VALUE) return fail(describeWin32(GetLastError()));
    return std::unique_ptr<Pipe>(new Pipe(handle));
}

Result<std::unique_ptr<Pipe>> Pipe::connect(const std::wstring& name)
{
    // SECURITY_IDENTIFICATION: the other end must not be able to act with the permissions of this program.
    const std::wstring path = kFolder + name;
    auto open = [&] { return CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
        FILE_FLAG_OVERLAPPED | SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION, nullptr); };
    HANDLE handle = open();
    // If it is busy, another program connected first. The window is about to disconnect it.
    constexpr DWORD kTurnMs = 500;
    for (int i = 0; i < 4 && handle == INVALID_HANDLE_VALUE && GetLastError() == ERROR_PIPE_BUSY && WaitNamedPipeW(path.c_str(), kTurnMs); ++i) handle = open();
    if (handle == INVALID_HANDLE_VALUE) return fail(describeWin32(GetLastError()));
    std::unique_ptr<Pipe> pipe(new Pipe(handle));
    DWORD mode = PIPE_READMODE_MESSAGE;
    if (!SetNamedPipeHandleState(handle, &mode, nullptr, nullptr)) return fail(describeWin32(GetLastError()));
    pipe->startReading();
    return pipe;
}

bool Pipe::accept(HANDLE program, HANDLE abandon)
{
    for (;;)
    {
        OVERLAPPED waiting{ .hEvent = arrived_.get() };
        ResetEvent(arrived_.get());
        DWORD error = ConnectNamedPipe(handle_.get(), &waiting) ? ERROR_SUCCESS : GetLastError();
        if (error == ERROR_IO_PENDING)
        {
            HANDLE handles[] = { arrived_.get(), program, abandon };
            DWORD ignored = 0;
            if (WaitForMultipleObjects(3, handles, FALSE, INFINITE) != WAIT_OBJECT_0) CancelIoEx(handle_.get(), &waiting);
            error = GetOverlappedResult(handle_.get(), &waiting, &ignored, TRUE) ? ERROR_SUCCESS : GetLastError();
        }
        // ERROR_NO_DATA: a program connected and left before this call.
        if (error != ERROR_SUCCESS && error != ERROR_PIPE_CONNECTED && error != ERROR_NO_DATA) return false;

        // The name could have leaked: only the process that was started is accepted.
        ULONG client = 0;
        if (GetNamedPipeClientProcessId(handle_.get(), &client) && client == GetProcessId(program) && error != ERROR_NO_DATA) break;
        DisconnectNamedPipe(handle_.get());
    }
    startReading();
    return !closed_;
}

unsigned long Pipe::owner() const
{
    ULONG process = 0;
    GetNamedPipeServerProcessId(handle_.get(), &process);
    return process;
}

void Pipe::startReading()
{
    ResetEvent(arrived_.get());
    reading_ = { .hEvent = arrived_.get() };
    // Even if it completes at once, the event is set and receive() picks it up.
    pending_ = ReadFile(handle_.get(), buffer_.data(), (DWORD)buffer_.size(), nullptr, &reading_) || GetLastError() == ERROR_IO_PENDING;
    if (pending_) return;
    closed_ = true;
    SetEvent(arrived_.get());
}

std::optional<Message> Pipe::receive()
{
    while (!closed_)
    {
        DWORD size = 0;
        if (!GetOverlappedResult(handle_.get(), &reading_, &size, FALSE))
        {
            if (GetLastError() == ERROR_IO_INCOMPLETE) return std::nullopt;
            // This includes a message that does not fit, which the real program never sends.
            pending_ = false;
            closed_ = true;
            SetEvent(arrived_.get());
            break;
        }
        pending_ = false;
        std::optional<Message> message = Message::parse({ buffer_.data(), size });
        startReading();
        if (message) return message;
    }
    return std::nullopt;
}

void Pipe::send(const Message& message)
{
    const std::string line = message.serialize();
    if (line.size() > Message::kMaxBytes) return;
    std::scoped_lock lock(sending_);
    OVERLAPPED writing{ .hEvent = sent_.get() };
    ResetEvent(sent_.get());
    if (WriteFile(handle_.get(), line.data(), (DWORD)line.size(), nullptr, &writing) || GetLastError() != ERROR_IO_PENDING) return;
    DWORD ignored = 0;
    if (WaitForSingleObject(sent_.get(), (DWORD)kSendLimit.count()) != WAIT_OBJECT_0) CancelIoEx(handle_.get(), &writing);
    GetOverlappedResult(handle_.get(), &writing, &ignored, TRUE);
}
}
