#include "gui/file_dialog.h"

#include <shobjidl.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace kprof::gui
{
std::optional<std::filesystem::path> askForTrace(HWND owner, const wchar_t* title)
{
    constexpr FileType types[] = { { L"ETW captures (*.etl)", L"*.etl" }, { L"All files", L"*.*" } };
    auto files = askForFiles(owner, title, types, false);
    return files.empty() ? std::nullopt : std::optional(std::move(files[0]));
}

namespace
{
std::optional<std::filesystem::path> chosen(IFileDialog& dialog)
{
    ComPtr<IShellItem> item;
    PWSTR name = nullptr;
    if (FAILED(dialog.GetResult(&item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) return {};
    std::filesystem::path path = name;
    CoTaskMemFree(name);
    return path;
}

void addOptions(IFileDialog& dialog, FILEOPENDIALOGOPTIONS extra)
{
    FILEOPENDIALOGOPTIONS options = 0;
    if (SUCCEEDED(dialog.GetOptions(&options))) dialog.SetOptions(options | FOS_FORCEFILESYSTEM | extra);
}
}

std::optional<std::filesystem::path> askForFolder(HWND owner, const wchar_t* title, const std::filesystem::path& current)
{
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return {};
    dialog->SetTitle(title);
    addOptions(*dialog.Get(), FOS_PICKFOLDERS | FOS_PATHMUSTEXIST);
    ComPtr<IShellItem> start;
    if (!current.empty() && SUCCEEDED(SHCreateItemFromParsingName(current.c_str(), nullptr, IID_PPV_ARGS(&start)))) dialog->SetFolder(start.Get());
    return FAILED(dialog->Show(owner)) ? std::nullopt : chosen(*dialog.Get());
}

std::optional<std::filesystem::path> askWhereToSave(HWND owner, const wchar_t* title, std::span<const FileType> types, const wchar_t* name, const wchar_t* extension)
{
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return {};
    std::vector<COMDLG_FILTERSPEC> filters;
    for (const FileType& type : types) filters.push_back({ type.name, type.pattern });
    dialog->SetFileTypes((UINT)filters.size(), filters.data());
    dialog->SetTitle(title);
    dialog->SetFileName(name);
    dialog->SetDefaultExtension(extension);
    addOptions(*dialog.Get(), FOS_OVERWRITEPROMPT);
    return FAILED(dialog->Show(owner)) ? std::nullopt : chosen(*dialog.Get());
}

std::vector<std::filesystem::path> askForFiles(HWND owner, const wchar_t* title, std::span<const FileType> types, bool several)
{
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return {};
    std::vector<COMDLG_FILTERSPEC> filters;
    for (const FileType& type : types) filters.push_back({ type.name, type.pattern });
    dialog->SetFileTypes((UINT)filters.size(), filters.data());
    dialog->SetTitle(title);
    addOptions(*dialog.Get(), FOS_FILEMUSTEXIST | (several ? FOS_ALLOWMULTISELECT : 0));
    if (FAILED(dialog->Show(owner))) return {};

    ComPtr<IShellItemArray> items;
    DWORD count = 0;
    if (FAILED(dialog->GetResults(&items)) || FAILED(items->GetCount(&count))) return {};
    std::vector<std::filesystem::path> files;
    for (DWORD i = 0; i < count; ++i)
    {
        ComPtr<IShellItem> item;
        PWSTR name = nullptr;
        if (FAILED(items->GetItemAt(i, &item)) || FAILED(item->GetDisplayName(SIGDN_FILESYSPATH, &name))) continue;
        files.emplace_back(name);
        CoTaskMemFree(name);
    }
    return files;
}
}
