#include "symbols/signature.h"
#include "base/unique_handle.h"

#include <windows.h>
#include <softpub.h>
#include <wintrust.h>
#include <mscat.h>
#include <optional>
#include <string>
#include <string_view>

namespace kprof
{
namespace
{
constexpr DWORD kMaxHash = 64;

// Verifies what `data` points to and, if it is valid, returns the organization that signed it.
std::optional<std::wstring> verifiedSigner(WINTRUST_DATA& data)
{
    data.cbStruct = sizeof(data);
    data.dwUIChoice = WTD_UI_NONE;
    data.fdwRevocationChecks = WTD_REVOKE_NONE;
    data.dwProvFlags = WTD_CACHE_ONLY_URL_RETRIEVAL;
    data.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID action = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const HWND noWindow = static_cast<HWND>(INVALID_HANDLE_VALUE);

    std::optional<std::wstring> signer;
    if (WinVerifyTrust(noWindow, &action, &data) == ERROR_SUCCESS)
    {
        auto* provider = WTHelperProvDataFromStateData(data.hWVTStateData);
        auto* chain = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        auto* leaf = chain ? WTHelperGetProvCertFromChain(chain, 0) : nullptr;
        if (leaf && leaf->pCert)
        {
            char organization[] = szOID_ORGANIZATION_NAME;
            wchar_t name[256];
            CertGetNameStringW(leaf->pCert, CERT_NAME_ATTR_TYPE, 0, organization, name, (DWORD)std::size(name));
            signer = name;
        }
    }
    data.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(noWindow, &action, &data);
    return signer;
}

std::optional<std::wstring> embeddedSigner(const wchar_t* path)
{
    WINTRUST_FILE_INFO file{ .cbStruct = sizeof(file), .pcwszFilePath = path };
    WINTRUST_DATA data{};
    data.dwUnionChoice = WTD_CHOICE_FILE;
    data.pFile = &file;
    return verifiedSigner(data);
}

// The catalogs installed in Windows, indexed by the hash of the files they vouch for.
class Catalogs
{
public:
    explicit Catalogs(const wchar_t* algorithm) { CryptCATAdminAcquireContext2(&admin_, nullptr, algorithm, nullptr, 0); }
    ~Catalogs()
    {
        if (found_) CryptCATAdminReleaseCatalogContext(admin_, found_, 0);
        if (admin_) CryptCATAdminReleaseContext(admin_, 0);
    }
    Catalogs(const Catalogs&) = delete;
    Catalogs& operator=(const Catalogs&) = delete;

    std::optional<std::wstring> signerOf(const wchar_t* path)
    {
        UniqueHandle file(CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
        BYTE hash[kMaxHash];
        DWORD size = sizeof(hash);
        if (!admin_ || !file || !CryptCATAdminCalcHashFromFileHandle2(admin_, file.get(), &size, hash, 0)) return {};
        found_ = CryptCATAdminEnumCatalogFromHash(admin_, hash, size, 0, nullptr);
        CATALOG_INFO info{ .cbStruct = sizeof(info) };
        if (!found_ || !CryptCATCatalogInfoFromContext(found_, &info, 0)) return {};

        // Catalogs name their entries by the hash in hexadecimal.
        std::wstring tag;
        for (DWORD i = 0; i < size; ++i)
            for (int digit : { hash[i] >> 4, hash[i] & 15 }) tag += L"0123456789ABCDEF"[digit];
        WINTRUST_CATALOG_INFO catalog{ .cbStruct = sizeof(catalog) };
        catalog.pcwszCatalogFilePath = info.wszCatalogFile;
        catalog.pcwszMemberTag = tag.c_str();
        catalog.pcwszMemberFilePath = path;
        catalog.hMemberFile = file.get();
        catalog.pbCalculatedFileHash = hash;
        catalog.cbCalculatedFileHash = size;
        catalog.hCatAdmin = admin_;
        WINTRUST_DATA data{};
        data.dwUnionChoice = WTD_CHOICE_CATALOG;
        data.pCatalog = &catalog;
        return verifiedSigner(data);
    }

private:
    HCATADMIN admin_ = nullptr;
    HCATINFO found_ = nullptr;
};
}

bool signedByMicrosoft(const std::filesystem::path& file)
{
    constexpr std::wstring_view kMicrosoft = L"Microsoft Corporation";
    if (auto signer = embeddedSigner(file.c_str())) return *signer == kMicrosoft;
    for (const wchar_t* algorithm : { BCRYPT_SHA256_ALGORITHM, BCRYPT_SHA1_ALGORITHM })
        if (auto signer = Catalogs(algorithm).signerOf(file.c_str())) return *signer == kMicrosoft;
    return false;
}
}
