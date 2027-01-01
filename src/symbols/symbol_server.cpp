#include "symbols/symbol_server.h"
#include "base/error.h"
#include "base/text.h"
#include "base/unique_handle.h"
#include "symbols/local_path.h"

#include <winhttp.h>
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <memory>
#include <mutex>
#include <span>
#include <thread>

namespace fs = std::filesystem;

namespace kprof
{
namespace
{
constexpr size_t kMaxParallel = 8;
constexpr wchar_t kServer[] = L"msdl.microsoft.com";

struct InternetCloser { void operator()(void* h) const { WinHttpCloseHandle(h); } };
using InternetHandle = std::unique_ptr<void, InternetCloser>;

bool isPlainNameChar(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr("._-+ ()[]{}@!$&'~,=", c);
}

// An allow list. Besides slashes, it leaves out ';' and '*', which have a meaning in the search path of
// DbgHelp, and '%', '#' and '?', which have one in a URL.
bool isSafePdbName(const std::string& name)
{
    if (name.empty() || name.size() > 128 || name.find('\0') != std::string::npos) return false;
    if (!std::ranges::all_of(name, isPlainNameChar)) return false;
    return name.front() != ' ' && name.back() != '.' && name.back() != ' ' && !isDeviceName(widen(name));
}

bool isHexId(const std::string& id)
{
    return id.size() > 32 && id.size() <= 40 && id.find_first_not_of("0123456789abcdefABCDEF") == std::string::npos;
}

// An HTTP request with blocking calls that can be canceled. Inside it is asynchronous, because closing a
// synchronous request from another thread while it is in progress is a race.
class Request
{
public:
    Request(HINTERNET connection, const std::wstring& url, std::stop_token stop) : stop_(std::move(stop))
    {
        handle_.reset(WinHttpOpenRequest(connection, L"GET", url.c_str(), nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE));
        if (!handle_) return;
        // WinHTTP may still notify after the request is closed, so it has its own reference to the state,
        // which is released with the last notification.
        auto owner = std::make_unique<std::shared_ptr<Shared>>(shared_);
        DWORD_PTR context = reinterpret_cast<DWORD_PTR>(owner.get());
        constexpr DWORD kNotifications = WINHTTP_CALLBACK_FLAG_ALL_COMPLETIONS | WINHTTP_CALLBACK_FLAG_HANDLES;
        if (!WinHttpSetOption(handle_.get(), WINHTTP_OPTION_CONTEXT_VALUE, &context, sizeof(context))
            || WinHttpSetStatusCallback(handle_.get(), onStatus, kNotifications, 0) == WINHTTP_INVALID_STATUS_CALLBACK)
        {
            handle_.reset();
            return;
        }
        (void)owner.release();
    }

    explicit operator bool() const { return handle_ != nullptr; }
    HINTERNET get() const { return handle_.get(); }

    // All three return 0 or an error code.
    DWORD send() { return run([&] { return WinHttpSendRequest(get(), WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0); }); }
    DWORD receive() { return run([&] { return WinHttpReceiveResponse(get(), nullptr); }); }
    // data() is valid until the next read; empty at the end of the response.
    DWORD read() { return run([&] { return WinHttpReadData(get(), shared_->buffer.data(), (DWORD)shared_->buffer.size(), nullptr); }); }
    std::span<const char> data() const { return std::span(shared_->buffer).first(shared_->received); }

private:
    struct Shared
    {
        std::mutex mutex;
        std::condition_variable_any changed;
        bool done = false;
        DWORD error = 0;
        DWORD received = 0;
        std::vector<char> buffer = std::vector<char>(1 << 18);
    };

    template <class Call> DWORD run(Call call)
    {
        {
            std::scoped_lock lock(shared_->mutex);
            shared_->done = false;
            shared_->error = shared_->received = 0;
        }
        // Outside the lock: WinHTTP may notify from inside the call itself.
        if (!call()) return GetLastError();
        std::unique_lock lock(shared_->mutex);
        if (!shared_->changed.wait(lock, stop_, [&] { return shared_->done; })) return ERROR_WINHTTP_OPERATION_CANCELLED;
        return shared_->error;
    }

    static void CALLBACK onStatus(HINTERNET, DWORD_PTR context, DWORD status, void* info, DWORD length)
    {
        auto* owner = reinterpret_cast<std::shared_ptr<Shared>*>(context);
        if (!owner) return;
        if (status == WINHTTP_CALLBACK_STATUS_HANDLE_CLOSING) { delete owner; return; }

        DWORD error = 0;
        if (status == WINHTTP_CALLBACK_STATUS_REQUEST_ERROR) error = static_cast<WINHTTP_ASYNC_RESULT*>(info)->dwError;
        else if (status != WINHTTP_CALLBACK_STATUS_SENDREQUEST_COMPLETE && status != WINHTTP_CALLBACK_STATUS_HEADERS_AVAILABLE
            && status != WINHTTP_CALLBACK_STATUS_READ_COMPLETE) return;

        std::shared_ptr<Shared> shared = *owner;
        std::scoped_lock lock(shared->mutex);
        shared->done = true;
        shared->error = error;
        shared->received = status == WINHTTP_CALLBACK_STATUS_READ_COMPLETE ? length : 0;
        shared->changed.notify_all();
    }

    std::shared_ptr<Shared> shared_ = std::make_shared<Shared>();
    std::stop_token stop_;
    InternetHandle handle_;
};

enum class Outcome { Downloaded, NotPublished, Failed, Unreachable };
struct Attempt { Outcome outcome; std::string error; };

Attempt failed(const char* what, DWORD code = GetLastError())
{
    return { Outcome::Failed, std::string(what) + ": " + describeWin32(code) };
}

// Deletes the temporary file unless it ends up renamed.
struct PartFile
{
    fs::path path;
    bool keep = false;
    ~PartFile() { if (!keep) DeleteFileW(path.c_str()); }
};

// Opens the file without sharing it. If another copy of the program is downloading the same PDB, it waits
// for that one to finish.
UniqueHandle openAlone(const fs::path& path, const std::stop_token& stop)
{
    constexpr DWORD kStepMs = 50, kPatienceMs = 60'000;
    for (DWORD waited = 0;; waited += kStepMs)
    {
        UniqueHandle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        if (file || GetLastError() != ERROR_SHARING_VIOLATION || waited >= kPatienceMs || stop.stop_requested()) return file;
        Sleep(kStepMs);
    }
}

// Writes the response. The caller closes the file before renaming it.
Attempt saveBody(Request& request, HANDLE file, uint64_t expected, bool sizeKnown)
{
    uint64_t total = 0;
    for (;;)
    {
        if (DWORD error = request.read()) return failed("connection lost", error);
        auto data = request.data();
        if (data.empty()) break;
        DWORD written = 0;
        if (!WriteFile(file, data.data(), (DWORD)data.size(), &written, nullptr) || written != data.size()) return failed("could not write to the cache");
        total += data.size();
    }
    if (sizeKnown && total != expected) return { Outcome::Failed, "incomplete download" };
    return { Outcome::Downloaded, {} };
}

Attempt download(HINTERNET connection, const PdbRequest& pdb, const std::stop_token& stop)
{
    std::wstring name = widen(pdb.name);
    Request request(connection, L"/download/symbols/" + name + L"/" + widen(pdb.id) + L"/" + name, stop);
    if (!request) return failed("could not prepare the request");
    DWORD error = request.send();
    if (!error) error = request.receive();
    if (error) return { Outcome::Unreachable, "cannot reach the symbol server: " + describeWin32(error) };

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        return failed("invalid response");
    if (status == HTTP_STATUS_NOT_FOUND) return { Outcome::NotPublished, {} };
    if (status != HTTP_STATUS_OK) return { Outcome::Failed, "the server answered " + std::to_string(status) };

    uint64_t expected = 0;
    size = sizeof(expected);
    bool sizeKnown = WinHttpQueryHeaders(request.get(), WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER64, WINHTTP_HEADER_NAME_BY_INDEX, &expected, &size, WINHTTP_NO_HEADER_INDEX);

    std::error_code ec;
    fs::create_directories(pdb.target.parent_path(), ec);
    fs::path partPath = pdb.target;
    partPath += kPartExtension;
    UniqueHandle file = openAlone(partPath, stop);
    if (!file) return failed("could not write to the cache");
    PartFile part{ partPath };
    if (isCompletePdb(pdb.target)) { file = UniqueHandle(); return { Outcome::Downloaded, {} }; }      // by the other copy of the program

    Attempt body = saveBody(request, file.get(), expected, sizeKnown);
    file = UniqueHandle();
    if (body.outcome != Outcome::Downloaded) return body;
    if (!isCompletePdb(partPath)) return { Outcome::Failed, "the server did not return a valid PDB" };
    if (!MoveFileExW(partPath.c_str(), pdb.target.c_str(), MOVEFILE_REPLACE_EXISTING)) return failed("could not save to the cache");
    part.keep = true;
    return body;
}
}

bool isCachedPdbName(const std::string& name, const std::string& id) { return isSafePdbName(name) && isHexId(id); }

std::optional<fs::path> cachedPdbPath(const fs::path& cacheDir, const std::string& name, const std::string& id)
{
    if (!isCachedPdbName(name, id)) return {};
    return cacheDir / widen(name) / widen(id) / widen(name);
}

bool isCompletePdb(const fs::path& path)
{
    struct
    {
        char magic[32];
        uint32_t blockSize, freeMap, blockCount;
    } header{};
    static_assert(sizeof(header) == 44);
    constexpr char kMagic[] = "Microsoft C/C++ MSF 7.00\r\n\x1A" "DS\0\0";
    static_assert(sizeof(kMagic) == sizeof(header.magic));

    UniqueHandle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER size{};
    DWORD got = 0;
    if (!file || !GetFileSizeEx(file.get(), &size) || !ReadFile(file.get(), &header, sizeof(header), &got, nullptr)) return false;
    if (got >= 4 && memcmp(header.magic, "BSJB", 4) == 0) return true;  // portable .NET PDB: it does not declare its size
    return got == sizeof(header) && memcmp(header.magic, kMagic, sizeof(kMagic)) == 0
        && header.blockCount && (uint64_t)size.QuadPart >= (uint64_t)header.blockSize * header.blockCount;
}

DownloadReport downloadPdbs(const std::vector<PdbRequest>& requests, std::stop_token stop)
{
    DownloadReport report;
    if (requests.empty()) return report;
    auto giveUp = [&](const char* what) {
        report.failed = requests.size();
        report.firstError = failed(what).error;
        return report;
    };

    InternetHandle session(WinHttpOpen(L"SymbolClient/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, WINHTTP_FLAG_ASYNC));
    if (!session) return giveUp("could not start the connection");
    // Resolve, connect, send and receive. The last one is for each read and not for the whole file, so a
    // large PDB on a slow line is not cut off while data keeps arriving.
    WinHttpSetTimeouts(session.get(), 10'000, 10'000, 15'000, 30'000);
    // The server redirects to its storage: refuse redirects to unencrypted HTTP.
    DWORD redirects = WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP;
    WinHttpSetOption(session.get(), WINHTTP_OPTION_REDIRECT_POLICY, &redirects, sizeof(redirects));
    InternetHandle connection(WinHttpConnect(session.get(), kServer, INTERNET_DEFAULT_HTTPS_PORT, 0));
    if (!connection) return giveUp("could not start the connection");

    std::mutex mutex;   // protects report
    std::atomic<size_t> next = 0;
    std::atomic<size_t> unreachable = 0;
    std::atomic<bool> answered = false;
    size_t workerCount = std::min(kMaxParallel, requests.size());
    auto work = [&] {
        for (size_t i; !stop.stop_requested() && (i = next++) < requests.size();)
        {
            Attempt attempt;
            // Without a network every PDB would wait for its timeout: stop trying after one failed round.
            if (!answered && unreachable >= workerCount) attempt = { Outcome::Unreachable, {} };
            else
            {
                // An exception that leaves the thread would end the process.
                try { attempt = download(connection.get(), requests[i], stop); }
                catch (const std::exception& e) { attempt = { Outcome::Failed, e.what() }; }
            }
            if (attempt.outcome == Outcome::Unreachable) ++unreachable;
            else answered = true;

            std::scoped_lock lock(mutex);
            if (attempt.outcome == Outcome::Downloaded) ++report.downloaded;
            else if (attempt.outcome == Outcome::NotPublished) ++report.notPublished;
            else
            {
                ++report.failed;
                if (report.firstError.empty()) report.firstError = attempt.error;
            }
        }
    };
    {
        std::vector<std::jthread> workers;
        for (size_t i = 0; i < workerCount; ++i) workers.emplace_back(work);
    }
    return report;
}
}
