#pragma once
#include "base/error.h"
#include "base/unique_handle.h"
#include "remote/message.h"

#include <chrono>
#include <memory>
#include <mutex>
#include <string>

namespace kprof::remote
{
// "<prefix><GUID>", which cannot be guessed. Empty if Windows could not make the GUID.
std::wstring uniqueName(const wchar_t* prefix);

// One end of a private pipe between the window and the recorder. Reading belongs to one thread;
// anyone can send. When the other program ends, however it ends, the pipe closes.
class Pipe
{
public:
    // The window creates it, under a name that cannot be guessed, and accepts a single program.
    static Result<std::unique_ptr<Pipe>> create(std::wstring& name);
    static Result<std::unique_ptr<Pipe>> connect(const std::wstring& name);
    ~Pipe();
    Pipe(const Pipe&) = delete;
    Pipe& operator=(const Pipe&) = delete;

    // Waits until `program` connects. False if it ends first or `abandon` is set.
    bool accept(HANDLE program, HANDLE abandon);

    HANDLE readable() const { return arrived_.get(); }      // set while receive() has something to return, or the pipe has closed
    // The next message; empty if there is none yet, or if the pipe has closed.
    std::optional<Message> receive();
    bool closed() const { return closed_; }

    unsigned long owner() const;                            // PID of the program that created it

    void send(const Message& message);                      // a closed pipe ignores it

private:
    explicit Pipe(HANDLE handle);
    void startReading();

    static constexpr std::chrono::milliseconds kSendLimit{ 2000 };

    UniqueHandle handle_, arrived_, sent_;
    OVERLAPPED reading_{};
    std::string buffer_;
    bool pending_ = false;
    bool closed_ = false;
    std::mutex sending_;
};
}
