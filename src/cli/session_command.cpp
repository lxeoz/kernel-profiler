#include "cli/session_command.h"
#include "base/data_folder.h"
#include "base/text.h"
#include "session/session_files.h"
#include "session/session_summary.h"

#include <cstdio>

namespace fs = std::filesystem;

namespace kprof::cli
{
namespace
{
NamingOptions namingOf(const Options& options)
{
    NamingOptions naming{ .symbolCache = options.symbolCache, .allowDownload = !options.offline };
    for (const fs::path& folder : options.symbolFolders) naming.symbolPath += (naming.symbolPath.empty() ? L"" : L";") + folder.wstring();
    return naming;
}

std::vector<fs::path> capturesOf(const PlaySession& session, const fs::path& file, const Options& options)
{
    if (!options.captures.empty()) return findCaptures(session, options.captures);
    std::vector<fs::path> found = findCaptures(session, fs::absolute(file).parent_path());
    const std::vector<fs::path> usual = findCaptures(session, dataFolder() / L"captures");
    for (size_t i = 0; i < found.size(); ++i)
        if (found[i].empty()) found[i] = usual[i];
    return found;
}

bool lookAt(PlaySession& session, const std::vector<fs::path>& captures, const NamingOptions& naming)
{
    bool any = false;
    for (size_t i = 0; i < captures.size(); ++i)
    {
        if (captures[i].empty() || session.captures[i].state == SessionCapture::State::Read) continue;
        fprintf(stderr, "Looking at %s...\n", narrow(captures[i].filename().wstring()).c_str());
        auto digest = digestCapture(captures[i], session, session.captures[i], naming, {}, {});
        if (!digest) fprintf(stderr, "Warning: %s\n", digest.error().message.c_str());
        applyDigest(session, i, std::move(digest));
        any = true;
    }
    return any;
}
}

Result<void> playSession(const Options& options)
{
    fs::path file = options.trace;
    if (file.empty())
    {
        const std::vector<fs::path> latest = listSessions(sessionsFolder(), 1);
        if (latest.empty()) return fail("There is no session yet. The window keeps one each time that it watches for stutters, and so does watch with --auto.");
        file = latest[0];
    }
    auto session = loadSession(file);
    if (!session) return std::unexpected(session.error());
    const std::vector<fs::path> captures = capturesOf(*session, file, options);
    // A session that has not ended belongs to the window, which is still writing it.
    if (lookAt(*session, captures, namingOf(options)) && session->ended)
        if (auto saved = saveSession(file, *session); !saved) fprintf(stderr, "Warning: %s\n", saved.error().message.c_str());

    std::vector<bool> there;
    for (const fs::path& capture : captures) there.push_back(!capture.empty());
    printf("%s", sessionText(*session, summarizeSession(*session, there)).c_str());
    return {};
}
}
