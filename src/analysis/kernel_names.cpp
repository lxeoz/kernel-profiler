#include "analysis/kernel_names.h"
#include "analysis/formatters.h"

#include <format>

namespace kprof
{
KernelNamesNote kernelNamesNote(const SequenceBlame& blame)
{
    KernelNamesNote note{ .source = blame.undecided ? blame.kernelNames : NameSource::Symbols };
    if (!note.needed()) return note;
    const std::string frames = blame.slow.size() == 1 ? "the slow frame" : countText(blame.undecided, "of the ", "of the ") + countText(blame.slow.size(), "slow frame", "slow frames");
    if (note.loading())
    {
        note.title = "Some causes may change: the function names of Windows were still loading";
        note.effect = std::format("What is said of {} may be another thing once they are there.", frames);
        note.reason = "They were still being looked for when this was worked out.";
        note.remedy = "Wait until they are loaded.";
        return note;
    }
    note.title = "Some causes cannot be told apart: the function names of Windows are missing";
    note.effect = std::format("In {}, a timer cannot be told from other waits: the cause may be missing, or be another one.", frames);
    if (note.source == NameSource::NoFile)
    {
        note.reason = "This PC does not have the version of Windows that was recorded.";
        note.remedy = "On the PC where it was recorded, \"Save a copy with names…\" in the File menu makes a capture that brings them.";
    }
    else
    {
        note.reason = "They come in the symbols that Microsoft publishes, and those are not on this PC.";
        note.remedy = "With a connection they are downloaded: with \"Download Windows symbols\" on in the Symbols menu, or without --offline in the console. Then open the capture again.";
    }
    return note;
}
}
