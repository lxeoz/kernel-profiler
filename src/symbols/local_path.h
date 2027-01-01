#pragma once
#include <filesystem>
#include <string_view>
#include <vector>

// Paths written inside a binary or a PDB are chosen by whoever built it. Opening a network one
// would send the user's credentials there, so only plain paths to a disk of this PC are followed.
namespace kprof
{
// Whether Windows takes that name of a file, without its folder, as a device: "nul.txt", "com1.cpp".
bool isDeviceName(std::wstring_view name);

// "C:\folder\file.cpp", without device names, alternate streams or "..".
bool isPlainPath(std::wstring_view path);
bool isLocalDiskPath(std::wstring_view path);       // plain, and on a fixed disk

// Folders chosen by the user, separated by semicolons. Only folders with a drive letter that are not on
// the network are accepted: a symbol server ("srv*https://...") would contact other computers.
struct FolderList
{
    std::vector<std::filesystem::path> folders;
    std::vector<std::wstring> rejected;
};
FolderList splitFolders(std::wstring_view text);
}
