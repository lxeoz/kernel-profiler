#pragma once
#include <windows.h>
#include <utility>

namespace kprof
{
// Owns a HANDLE that is closed with CloseHandle.
class UniqueHandle
{
public:
    UniqueHandle() = default;
    explicit UniqueHandle(HANDLE h) : handle_(h == INVALID_HANDLE_VALUE ? nullptr : h) {}
    UniqueHandle(UniqueHandle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
    UniqueHandle& operator=(UniqueHandle&& other) noexcept { std::swap(handle_, other.handle_); return *this; }
    ~UniqueHandle() { if (handle_) CloseHandle(handle_); }
    HANDLE get() const { return handle_; }
    explicit operator bool() const { return handle_ != nullptr; }
private:
    HANDLE handle_ = nullptr;
};

// For a std::unique_ptr to memory that Windows allocated and that is freed with LocalFree.
struct LocalFreeDeleter { void operator()(void* memory) const { LocalFree(memory); } };
}
