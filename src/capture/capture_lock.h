#pragma once
#include "base/unique_handle.h"

namespace kprof
{
// Allows a single capture at a time on the whole PC. The name lives in a namespace that only
// administrators can create: with a plain global name, any program could take it first and block
// every capture.
class CaptureLock
{
public:
    CaptureLock() = default;
    CaptureLock(const CaptureLock&) = delete;
    CaptureLock& operator=(const CaptureLock&) = delete;
    ~CaptureLock();

    // ERROR_ALREADY_EXISTS if another capture has it. Released on destruction, or by Windows if the
    // process dies.
    DWORD acquire();

private:
    HANDLE namespace_ = nullptr;
    UniqueHandle mutex_;
};
}
