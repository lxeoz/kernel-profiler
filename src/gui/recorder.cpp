#include "gui/recorder.h"
#include "base/text.h"

#include <objbase.h>
#include <shellapi.h>
#include <format>

namespace fs = std::filesystem;

namespace kprof::gui
{
namespace
{
constexpr wchar_t kRecorderName[] = L"kprof.exe";
constexpr size_t kHistory = 60 * remote::kSlicesPerSecond;
constexpr DWORD kQueryLimit = 5000;     // ms

fs::path recorderProgram()
{
    std::wstring path(MAX_PATH, 0);
    for (;;)
    {
        DWORD size = GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size());
        if (size < path.size()) { path.resize(size); return fs::path(path).parent_path() / kRecorderName; }
        path.resize(path.size() * 2);
    }
}

// A backslash before the closing quote would escape it.
std::wstring quoted(const fs::path& path)
{
    std::wstring text = path.wstring();
    return L"\"" + text + (text.ends_with(L'\\') ? L"\\\"" : L"\"");
}

int64_t moment()
{
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return counter.QuadPart;
}

struct ComApartment
{
    HRESULT result = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    ~ComApartment() { if (SUCCEEDED(result)) CoUninitialize(); }
};
}

const char* profileName(CaptureKind kind)
{
    switch (kind)
    {
    case CaptureKind::Light: return "light";
    case CaptureKind::CpuOnly: return "cpu";
    default: return "diagnose";
    }
}

Recorder::~Recorder()
{
    std::shared_ptr<Link> link;
    {
        std::scoped_lock lock(mutex_);
        link = link_;
    }
    if (link) SetEvent(link->abandon.get());
}

void Recorder::configure(const fs::path& folder, const remote::RecordingSettings& settings)
{
    std::scoped_lock lock(mutex_);
    folder_ = folder;
    leaveOldFolder();
    if (settings == settings_) return;
    settings_ = settings;
    if (link_ && status_.ready) link_->pipe->send(toMessage("settings", settings));
}

// kprof.exe only writes in the folder it was started with, so another folder needs another kprof.exe. A recording in progress ends in the old one.
void Recorder::leaveOldFolder()
{
    if (link_ && link_->folder != folder_ && stage_ == Stage::Idle) SetEvent(link_->abandon.get());
}

Result<void> Recorder::connect(HWND owner) { return reach(owner, std::nullopt); }

Result<void> Recorder::reach(HWND owner, std::optional<remote::Message> order)
{
    {
        std::scoped_lock lock(mutex_);
        if (link_ && WaitForSingleObject(link_->abandon.get(), 0) == WAIT_TIMEOUT)
        {
            if (!order) return {};
            stage_ = Stage::Starting;
            status_.live = {};              // it belonged to the previous recording
            status_.frameMs.clear();
            if (status_.ready) link_->pipe->send(*order);
            else pending_ = std::move(order);
            return {};
        }
        if (link_ && link_->asking) return fail("Windows is still asking for permission to record in the previous folder. Answer that first, and then try again.");
    }
    if (thread_.joinable()) thread_.join();     // it has finished, or is about to

    const fs::path program = recorderProgram();
    std::error_code error;
    if (!fs::exists(program, error)) return fail("kprof.exe is missing from the program folder.");
    fs::create_directories(folder_, error);
    if (error) return fail("Could not create the captures folder: " + narrow(folder_.wstring()));

    auto link = std::make_shared<Link>();
    link->folder = folder_;
    std::wstring name;
    auto pipe = remote::Pipe::create(name);
    if (!pipe) return fail("Could not prepare the recording: " + pipe.error().message);
    link->pipe = std::move(*pipe);
    const std::wstring proof = remote::uniqueName(L"recording-") + L".lock";
    link->proof = UniqueHandle(CreateFileW((folder_ / proof).c_str(), GENERIC_READ | GENERIC_WRITE | DELETE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_NEW,
        FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr));
    if (!link->proof) return fail("Could not write in the captures folder: " + describeWin32(GetLastError()));
    link->abandon = UniqueHandle(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!link->abandon) return fail("Could not prepare the recording: " + describeWin32(GetLastError()));

    const std::wstring arguments = std::format(L"serve --pipe {} --proof {} --folder {}", name, proof, quoted(folder_));
    {
        std::scoped_lock lock(mutex_);
        link_ = link;
        status_ = {};
        if (order) stage_ = Stage::Starting;
        pending_ = std::move(order);
    }
    // On another thread: the permission prompt does not return until the user answers.
    thread_ = std::jthread([this, owner, link, program = program.wstring(), arguments, folder = folder_] { run(owner, link, program, arguments, folder); });
    return {};
}

Result<void> Recorder::start(HWND owner)
{
    std::unique_lock lock(mutex_);
    const remote::RecordingSettings settings = settings_;
    lock.unlock();
    if (stage() != Stage::Idle) return fail("Another recording is in progress.");
    limit_ = std::chrono::seconds(settings.memory ? 0 : settings.seconds);
    return reach(owner, toMessage("start", settings));
}

void Recorder::run(HWND owner, std::shared_ptr<Link> link, std::wstring program, std::wstring arguments, fs::path folder)
{
    ComApartment com;
    SHELLEXECUTEINFOW info{ sizeof(info) };
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
    info.hwnd = owner;
    info.lpVerb = L"runas";
    info.lpFile = program.c_str();
    info.lpParameters = arguments.c_str();
    info.nShow = SW_HIDE;
    const bool started = ShellExecuteExW(&info);
    const DWORD error = GetLastError();
    {
        std::scoped_lock lock(mutex_);
        link->asking = false;
    }
    if (!started)
    {
        return finish(error == ERROR_CANCELLED ? "Recording requires administrator permission." : "Could not start kprof.exe: " + describeWin32(error));
    }
    const UniqueHandle process(info.hProcess);
    if (!process || !link->pipe->accept(process.get(), link->abandon.get()))
        return finish(WaitForSingleObject(link->abandon.get(), 0) == WAIT_OBJECT_0 ? "" : "kprof.exe did not start. To see why, run \"kprof record\" in an administrator console.");

    HANDLE handles[] = { link->abandon.get(), link->pipe->readable() };
    while (WaitForMultipleObjects(2, handles, FALSE, INFINITE) == WAIT_OBJECT_0 + 1)
    {
        while (auto message = link->pipe->receive())
        {
            if (message->verb() == "ready")
            {
                // It has no orders yet, and it ends when the pipe closes.
                if (!sameVersion(*message)) return finish("kprof.exe is from another version of Kernel Profiler. Keep the two programs of the same download together.");
                link->proof = UniqueHandle();
            }
            handle(*message, folder);
        }
        if (link->pipe->closed())
            return finish(stage() == Stage::Idle ? "kprof.exe ended, so the hotkeys no longer work. Turn them on again to use them."
                : "kprof.exe ended unexpectedly while it was recording. The next recording puts back what it changed in Windows.");
        onChange_();
    }
    finish("");
}

void Recorder::handle(const remote::Message& m, const fs::path& folder)
{
    using enum RecorderEvent::Kind;
    std::scoped_lock lock(mutex_);
    if (m.verb() == "ready")
    {
        status_.ready = true;
        link_->pipe->send(toMessage("settings", settings_));
        if (pending_) link_->pipe->send(*std::exchange(pending_, std::nullopt));
    }
    else if (m.verb() == "hotkeys")
    {
        status_.record = valueOf(m, "record", remote::HotkeyState::Taken).value_or(remote::HotkeyState::Off);
        status_.save = valueOf(m, "save", remote::HotkeyState::Taken).value_or(remote::HotkeyState::Off);
        status_.mark = valueOf(m, "mark", remote::HotkeyState::Taken).value_or(remote::HotkeyState::Off);
    }
    else if (m.verb() == "stage")
    {
        const auto stage = valueOf(m, "value", remote::Stage::Saving);
        if (!stage) return;
        m.read("memory", status_.memory);
        const Stage before = stage_;
        switch (*stage)
        {
        case remote::Stage::Idle: stage_ = Stage::Idle; break;
        case remote::Stage::Saving: stage_ = Stage::Stopping; break;
        case remote::Stage::Countdown:
            stage_ = Stage::Countdown;
            m.read("left", status_.countdown, 0u, 86'400u);
            break;
        case remote::Stage::Recording:
            stage_ = Stage::Recording;
            if (before == Stage::Stopping) break;       // it was saving a snapshot, and the recording continues
            started_ = std::chrono::steady_clock::now();
            status_.live = {};
            status_.frameMs.clear();
            events_.push_back({ .kind = Started, .memory = status_.memory, .at = moment() });
            break;
        }
        if (stage_ == Stage::Idle && before != Stage::Idle) events_.push_back({ .kind = Stopped, .at = moment() });
        leaveOldFolder();
    }
    else if (auto live = liveStatus(m))
    {
        live->recentMs.resize(remote::kSlicesPerSecond);
        // Frames of whatever was drawing before the game are not part of its graph.
        if (!live->game.empty() && live->game != graphed_) status_.frameMs.clear(), graphed_ = live->game;
        status_.frameMs.insert(status_.frameMs.end(), live->recentMs.begin(), live->recentMs.end());
        while (status_.frameMs.size() > kHistory) status_.frameMs.pop_front();
        if (status_.memory && live->played.process) events_.push_back({ .kind = Played, .played = live->played, .game = live->game });
        status_.live = std::move(*live);
    }
    else if (auto saved = savedCapture(m))
    {
        const fs::path file = folder / widen(saved->file);
        events_.push_back({ .kind = Saved, .saved = std::move(*saved), .file = file });
    }
    else if (auto slow = slowFrames(m)) events_.push_back({ .kind = Slow, .slow = std::move(*slow) });
    else if (auto watched = watchSummary(m)) events_.push_back({ .kind = Watched, .watched = std::move(*watched) });
    else if (auto undone = recovered(m)) events_.push_back({ .kind = Recovered, .file = folder, .recovered = std::move(*undone) });
    else if (auto trouble = problem(m)) events_.push_back({ .kind = Problem, .text = std::move(trouble->text), .goesOn = trouble->goesOn });
    else if (m.verb() == "marked") events_.push_back({ .kind = Marked });
    else if (m.verb() == "ending") events_.push_back({ .kind = Ending });
}

void Recorder::finish(std::string problem)
{
    {
        std::scoped_lock lock(mutex_);
        link_.reset();
        pending_.reset();
        status_ = {};
        const bool working = std::exchange(stage_, Stage::Idle) != Stage::Idle;
        if (!problem.empty()) events_.push_back({ .kind = RecorderEvent::Kind::Lost, .text = std::move(problem) });
        if (working) events_.push_back({ .kind = RecorderEvent::Kind::Stopped, .at = moment() });
    }
    onChange_();
}

void Recorder::send(const remote::Message& message)
{
    std::scoped_lock lock(mutex_);
    if (link_ && status_.ready) link_->pipe->send(message);
}

void Recorder::stop()
{
    {
        std::scoped_lock lock(mutex_);
        // Without permission yet there is no kprof.exe to tell.
        if (stage_ == Stage::Starting && std::exchange(pending_, std::nullopt)) stage_ = Stage::Idle;
        if (stage_ == Stage::Idle) return events_.push_back({ .kind = RecorderEvent::Kind::Stopped, .at = moment() });
        if (stage_ == Stage::Recording) stage_ = Stage::Stopping;
    }
    send(remote::Message("stop"));
}

Result<void> Recorder::endLeftBehind(HWND owner)
{
    if (!status().ready) return reach(owner, std::nullopt);         // kprof.exe ends it when it starts
    send(remote::Message("recover"));
    return {};
}

void Recorder::saveNow() { send(remote::Message("snapshot")); }

Recorder::Stage Recorder::stage() const
{
    std::scoped_lock lock(mutex_);
    return stage_;
}

std::chrono::seconds Recorder::elapsed() const
{
    std::scoped_lock lock(mutex_);
    if (stage_ != Stage::Recording) return {};
    return std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - started_);
}

RecorderStatus Recorder::status() const
{
    std::scoped_lock lock(mutex_);
    return status_;
}

std::vector<RecorderEvent> Recorder::takeEvents()
{
    std::scoped_lock lock(mutex_);
    return std::exchange(events_, {});
}

namespace
{
bool answersYes(const wchar_t* question)
{
    std::wstring command = quoted(recorderProgram()) + L" " + question;
    STARTUPINFOW startup{ sizeof(startup) };
    PROCESS_INFORMATION info{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &info)) return false;
    const UniqueHandle process(info.hProcess), thread(info.hThread);
    DWORD code = 1;
    if (WaitForSingleObject(process.get(), kQueryLimit) != WAIT_OBJECT_0) TerminateProcess(process.get(), code);
    return GetExitCodeProcess(process.get(), &code) && code == 0;
}
}

bool hardwareCountersAvailable() { return answersYes(L"counters"); }
bool recordingLeftBehind() { return answersYes(L"leftovers"); }
}
