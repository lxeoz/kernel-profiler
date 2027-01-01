#pragma once
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace kprof::gui
{
// For a player who cannot see the window behind the game. The notes tell them apart: rising when it starts, falling when
// it ends, three rising ones when a file is saved, a single one for a mark and two low ones when something fails.
enum class Sound : uint8_t { Started, Ended, Saved, Marked, Failed };
constexpr Sound kSounds[] = { Sound::Started, Sound::Ended, Sound::Saved, Sound::Marked, Sound::Failed };

constexpr uint32_t kSoundHertz = 44'100;
std::vector<int16_t> soundSamples(Sound sound);     // one channel
std::vector<uint8_t> soundFile(Sound sound);        // the same as a .wav, which is what Windows plays from memory

// Plays them one after another on its own thread. Opening the audio device can take a while, or hang if the driver does not
// answer, so nothing waits for it, not even when the program closes.
class SoundPlayer
{
public:
    SoundPlayer() = default;
    SoundPlayer(const SoundPlayer&) = delete;
    SoundPlayer& operator=(const SoundPlayer&) = delete;
    ~SoundPlayer();

    void play(Sound sound);

private:
    struct Queue
    {
        std::mutex mutex;
        std::condition_variable changed;
        std::deque<Sound> sounds;
        bool closing = false, ended = false;
    };
    static void run(const std::shared_ptr<Queue>& queue);

    std::shared_ptr<Queue> queue_;      // created with the first sound
};
}
