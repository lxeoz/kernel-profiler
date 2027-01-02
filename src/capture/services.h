#pragma once
#include <string>
#include <string_view>

namespace kprof
{
// The Windows services that are running, one `pid name\n` line each, as it is stored in the capture: several of them share the name
// svchost.exe, and without this there is no telling what each one does. The names are those that Windows shows, in its language.
// Empty if Windows does not give the list.
std::string queryServices();

// Without what tells apart the copies of a service that each user has: "Clipboard User Service_4a3f2" -> "Clipboard User Service".
std::string_view withoutUserSuffix(std::string_view name);
}
