#pragma once
#include <filesystem>
#include <string>

// What a binary says about itself in its version resource. Anyone can write that, so it proves nothing.
namespace kprof
{
// "NVIDIA Windows Kernel Mode Driver, version 32.0.15.6603"; empty if it says nothing.
std::string fileDescription(const std::filesystem::path& file);
// Whether it names Microsoft as its company.
bool claimsToBeMicrosofts(const std::filesystem::path& file);
}
