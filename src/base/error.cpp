#include "base/error.h"
#include "base/text.h"

#include <windows.h>

namespace kprof
{
std::string describeWin32(unsigned long code)
{
    wchar_t text[512]{};
    // In English like the rest of the program, or in the system language if English is not installed.
    DWORD size = 0;
    for (DWORD language : { (DWORD)MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), 0ul })
        if (!size) size = FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, code, language, text, 512, nullptr);
    while (size && (text[size - 1] == L'\r' || text[size - 1] == L'\n' || text[size - 1] == L' ')) --size;
    return std::to_string(code) + (size ? " (" + narrow({ text, size }) + ")" : "");
}
}
