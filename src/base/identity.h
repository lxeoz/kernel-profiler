#pragma once
#include <string>
#include <vector>

namespace kprof
{
// The names of this PC and its user, so that they can be removed from files for sharing.
std::vector<std::string> privateNames();
// Documents, Desktop, Downloads, Pictures, Music, Videos and OneDrive of this user, who may have moved them anywhere. For one
// that is a whole drive, its device path is included too.
std::vector<std::wstring> personalFolders();
}
