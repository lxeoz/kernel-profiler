#include "gui/glossary_window.h"
#include "analysis/findings.h"
#include "analysis/frame_text.h"
#include "gui/widgets.h"

#include <algorithm>
#include <span>
#include <utility>

namespace kprof::gui
{
namespace
{
constexpr char kTitle[] = "What the words mean";
constexpr float kWordWidth = 170, kWidth = 760;         // px at 96 DPI

struct Word { std::string_view word, meaning; };

constexpr Word kFrames[] = {
    { "Frame", "One picture of the game. The more there are per second (FPS), and the more alike the time that each one takes, the smoother it looks." },
    { "Slow frame, stutter", "A frame that took clearly longer than the ones around it. A game that runs slowly all the time has none." },
    { "1% low", "The average FPS of the slowest 1% of the frames." },
    { "Median", "The value in the middle: half of the frames took less and half took more. One very long frame does not change it, as it does with an average." },
    { kPlainP99, "99 of every 100 frames took this long or less. Other tools call it the 99th percentile, or P99." },
    { "Latency", "From the start of a frame until it is seen on the screen." },
    { "Motion error", "How far the time between two frames on the screen was from the time between the moments when the game made them. When it is high, what moves looks jerky, even at a steady FPS. Also called animation error." },
    { "VSync", "The game waits for the screen to refresh before showing the next frame. The picture does not tear, but a frame that comes a little late has to wait for the next refresh." },
    { "Frame generation", "The graphics card makes up pictures between those that the game draws. It looks smoother, but the game does not react any faster." },
    { "Present", "The moment when a program hands over a finished frame to Windows. The time of each frame is measured from one to the next." },
};
constexpr Word kCauses[] = {
    { "Thread", "Each of the workers inside a program. Several can work at the same time, each on a CPU, and often one has to wait for another." },
    { "CPU, core", "A CPU here is each of the ones that Windows can use (logical CPUs). A core of the processor can count as two, which then share its strength." },
    { "Waiting for a thread", "The game could not finish the frame until another of its threads, or another program, was done. That thread did not take the CPU from anybody: both can be running at the same time, each on its own CPU." },
    { "Losing the CPU", "A thread of the game was ready to work, but Windows gave its CPU to another thread, as a rule because that one has a higher priority or it was its turn. Also called preemption." },
    { "Driver interrupt", "A device asks for attention and its driver stops whatever the CPU was doing. The short answer is called ISR, and the work left for a moment later, DPC." },
    { "CPU slow to wake", "The thread was ready and its CPU had nothing else to do, but took a while to let it in, as a rule because it was saving power. Also called scheduler delay." },
    { "CPUs set aside", "The ones that Windows leaves without work to save power. Its own name for them is parked CPUs." },
    { "Waiting in a loop", "The program asks again and again if something is ready, letting others use the CPU in between (yielding). It is waiting, although it looks busy." },
    { "Memory from disk", "The program touched memory that was not in RAM, and stopped until it was read from the disk. Also called a hard page fault." },
    { "Shaders", "Small programs that tell the graphics card how to draw. They have to be compiled before they are used for the first time, and that can stop a game." },
    { "Overlay", "A program that draws over the game from inside it, such as a chat, an FPS counter or a recorder." },
    { "Hardware counters", "Counts that the processor itself keeps, such as how many instructions it ran, or how many times it had to wait for memory (cache misses)." },
};
const Word kCertainty[] = {
    { confidenceText(Confidence::Medium), confidenceMeaning(Confidence::Medium) },
    { confidenceText(Confidence::Low), confidenceMeaning(Confidence::Low) },
    { "Conclusive", "The recording explains most of the delay of that frame, and nothing in it gives reason to doubt." },
    { "Unexplained", "Time that was lost and that the recording does not say why. It is never blamed on anybody." },
    { "CPU reading, sample", "Many times per second, the recording looks at what code each CPU is running. The code that is seen more often is the one that takes more time." },
    { "Self, Total", "Self is the time that the CPUs spent in the code of a function itself. Total also counts the functions that it called, so the same time counts in all those that led to it." },
    { "Call stack", "Which function called which, down to the one that was running." },
    { "Symbols", "The names of the functions of a program. Without them, only their addresses are known." },
    { "Lost events", "What the PC did not have time to write down while recording. What is missing cannot be explained." },
};

void group(const char* title, std::span<const Word> words)
{
    heading(title);
    if (ImGui::BeginTable(title, 2, ImGuiTableFlags_NoPadOuterX))
    {
        ImGui::TableSetupColumn("word", ImGuiTableColumnFlags_WidthFixed, px(kWordWidth));
        ImGui::TableSetupColumn("meaning", ImGuiTableColumnFlags_WidthStretch);
        for (const Word& word : words)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            wrapped(palette().text, word.word);
            ImGui::TableNextColumn();
            wrapped(palette().muted, word.meaning);
        }
        ImGui::EndTable();
    }
    ImGui::Dummy({ 0, px(10) });
}
}

void GlossaryWindow::draw()
{
    if (std::exchange(opening_, false)) ImGui::OpenPopup(kTitle);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float width = std::min(px(kWidth), viewport->WorkSize.x - px(40));
    ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, { 0.5f, 0.5f });
    ImGui::SetNextWindowSizeConstraints({ width, 0 }, { width, viewport->WorkSize.y - px(24) });
    bool open = true;
    if (!beginDialog(kTitle, &open, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove)) return;
    group("The frames", kFrames);
    group("What can make them late", kCauses);
    group("How sure it is, and how it is known", kCertainty);
    endDialog();
}
}
