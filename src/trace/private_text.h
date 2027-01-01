#pragma once
#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace kprof
{
// Hides in the texts of a capture what tells whose PC it was. It writes an x over each character, so lengths do not change.
class PrivateText
{
public:
    // words: names of people and of the PC. ownFolder: the folder of the program that the capture is about. personal: paths of
    // Documents and folders like it, besides those recognized by their name.
    PrivateText(std::vector<std::wstring> words, std::wstring ownFolder, std::vector<std::wstring> personal = {});

    // Covers the name of the user in C:\Users\name, the words anywhere, and account identifiers like S-1-5-21-... With keepName the
    // words stay in the name of the file itself: for a program, it is also in other events that are not changed.
    void cover(std::wstring& text, bool keepName = false) const;
    // The same, and also the names of what is inside Documents, Downloads and folders like those, unless it is in ownFolder or in a
    // folder where games save. With keepName only the folders are covered, not the file.
    void coverFile(std::wstring& path, bool keepName = false) const;

    // Whether the bytes still hold, as text of one or two bytes per character, the name of a user in a path, a word as a folder or
    // a file, or the identifier of a Windows account, which is also looked for in binary. A short word needs more evidence, because
    // it can turn up by chance in bytes that are not text; words of one or two letters are only found as the name of a user.
    bool remains(std::span<const uint8_t> bytes) const;

private:
    struct Place
    {
        std::wstring volume;                    // only if the place is a whole volume; otherwise any volume matches, as each has several names
        std::vector<std::wstring> folders;
    };
    bool isOwn(const std::wstring& path) const;

    std::vector<std::wstring> words_;
    std::wstring ownFolder_;
    std::vector<Place> personal_;
};
}
