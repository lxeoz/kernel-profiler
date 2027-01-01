#include "gui/sounds.h"

#include <windows.h>
#include <mmsystem.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <span>
#include <string_view>
#include <thread>

namespace kprof::gui
{
namespace
{
struct Note { double hertz; double at, seconds; };     // seconds from the start of the sound

constexpr Note kStarted[] = { { 659, 0, 0.09 }, { 988, 0.09, 0.16 } };
constexpr Note kEnded[] = { { 988, 0, 0.09 }, { 659, 0.09, 0.16 } };
constexpr Note kSaved[] = { { 784, 0, 0.07 }, { 988, 0.07, 0.07 }, { 1319, 0.14, 0.18 } };
constexpr Note kMarked[] = { { 1568, 0, 0.07 } };
constexpr Note kFailed[] = { { 330, 0, 0.13 }, { 262, 0.17, 0.2 } };

constexpr double kLoudness = 0.15;          // of full scale: loud enough to hear over a game without startling
constexpr double kRise = 0.005, kFall = 0.02;       // seconds; without these fades each note would start and end with a click
constexpr size_t kMostWaiting = 3;          // more would be heard long after what they announce
constexpr std::chrono::milliseconds kPatience{ 600 };

std::span<const Note> notesOf(Sound sound)
{
    switch (sound)
    {
    case Sound::Started: return kStarted;
    case Sound::Ended: return kEnded;
    case Sound::Saved: return kSaved;
    case Sound::Marked: return kMarked;
    default: return kFailed;
    }
}

template <class Value> void append(std::vector<uint8_t>& out, Value value)
{
    const auto* bytes = reinterpret_cast<const uint8_t*>(&value);
    out.insert(out.end(), bytes, bytes + sizeof(value));
}
void appendTag(std::vector<uint8_t>& out, std::string_view tag) { out.insert(out.end(), tag.begin(), tag.end()); }
}

std::vector<int16_t> soundSamples(Sound sound)
{
    const std::span<const Note> notes = notesOf(sound);
    std::vector<int16_t> samples((size_t)std::ceil((notes.back().at + notes.back().seconds) * kSoundHertz));
    for (const Note& note : notes)
    {
        const size_t first = (size_t)(note.at * kSoundHertz), count = std::min((size_t)(note.seconds * kSoundHertz), samples.size() - first);
        for (size_t i = 0; i < count; ++i)
        {
            const double t = (double)i / kSoundHertz, left = (double)(count - 1 - i) / kSoundHertz, turn = 2 * std::numbers::pi * note.hertz * t;
            const double shape = std::min({ t / kRise, left / kFall, 1.0 }) * std::exp(-t / note.seconds);
            // Some of the octave above, because small speakers hardly play the low notes.
            samples[first + i] = (int16_t)std::lround(INT16_MAX * kLoudness * shape * (0.8 * std::sin(turn) + 0.2 * std::sin(2 * turn)));
        }
    }
    return samples;
}

std::vector<uint8_t> soundFile(Sound sound)
{
    const std::vector<int16_t> samples = soundSamples(sound);
    const auto bytes = (uint32_t)(samples.size() * sizeof(int16_t));
    std::vector<uint8_t> file;
    appendTag(file, "RIFF");
    append(file, 36 + bytes);
    appendTag(file, "WAVEfmt ");
    append(file, uint32_t(16));
    append(file, uint16_t(WAVE_FORMAT_PCM));
    append(file, uint16_t(1));                                      // channels
    append(file, kSoundHertz);
    append(file, uint32_t(kSoundHertz * sizeof(int16_t)));          // bytes per second
    append(file, uint16_t(sizeof(int16_t)));
    append(file, uint16_t(16));                                     // bits
    appendTag(file, "data");
    append(file, bytes);
    for (int16_t sample : samples) append(file, sample);
    return file;
}

SoundPlayer::~SoundPlayer()
{
    if (!queue_) return;
    std::unique_lock lock(queue_->mutex);
    queue_->closing = true;
    queue_->changed.notify_all();
    // Gives the current sound time to end. If the driver is stuck, the thread dies with the program.
    queue_->changed.wait_for(lock, kPatience, [this] { return queue_->ended; });
}

void SoundPlayer::play(Sound sound)
{
    if (!queue_)
    {
        queue_ = std::make_shared<Queue>();
        std::thread(run, queue_).detach();
    }
    {
        std::scoped_lock lock(queue_->mutex);
        // The same sound twice in a row is played once.
        if (queue_->sounds.size() >= kMostWaiting || (!queue_->sounds.empty() && queue_->sounds.back() == sound)) return;
        queue_->sounds.push_back(sound);
    }
    queue_->changed.notify_all();
}

void SoundPlayer::run(const std::shared_ptr<Queue>& queue)
{
    std::unique_lock lock(queue->mutex);
    for (;;)
    {
        queue->changed.wait(lock, [&] { return queue->closing || !queue->sounds.empty(); });
        if (queue->closing) break;
        const Sound sound = queue->sounds.front();
        queue->sounds.pop_front();
        lock.unlock();
        const std::vector<uint8_t> file = soundFile(sound);
        // SND_NODEFAULT: if it cannot be played, Windows must not play its default sound instead.
        PlaySoundW(reinterpret_cast<LPCWSTR>(file.data()), nullptr, SND_MEMORY | SND_SYNC | SND_NODEFAULT);
        lock.lock();
    }
    queue->ended = true;
    queue->changed.notify_all();
}
}
