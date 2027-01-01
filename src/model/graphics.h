#pragma once
#include <cstdint>
#include <string>
#include <vector>

// Presented frames and GPU work. Times in QPC ticks; 0 = unknown.
namespace kprof
{
enum class PresentMode : uint8_t { Unknown, LegacyFlip, LegacyCopy, IndependentFlip, ComposedFlip, ComposedCopyGpu, ComposedCopyCpu, HardwareComposed };
enum class PresentApi : uint8_t { Other, Dxgi, D3D9 };   // Other: Vulkan, OpenGL...
// Who made the image. Only some frame generators report it, so NotSaid does not mean rendered.
enum class FrameOrigin : uint8_t { NotSaid, Rendered, Repeated, GeneratedXess, GeneratedAfmf, GeneratedFsr };
constexpr bool isGenerated(FrameOrigin origin) { return origin >= FrameOrigin::Repeated; }

struct GameFrame
{
    uint32_t process = 0;           // indices into Trace. GraphicsCollector fills them with the PID and TID, and the loader converts them
    uint32_t thread = 0;            // the one that called Present
    uint64_t swapChain = 0;
    int64_t cpuStart = 0;           // end of the previous Present on the same swap chain
    int64_t presentStart = 0, presentEnd = 0;
    int64_t gpuStart = 0, gpuEnd = 0;
    int64_t gpuBusy = 0;            // ticks of work between gpuStart and gpuEnd
    bool gpuEstimated = false;      // some of its packets are estimated, so gpuBusy is only an upper bound
    int64_t shown = 0;              // when it reached the screen
    PresentMode mode = PresentMode::Unknown;
    PresentApi api = PresentApi::Other;
    bool dropped = false;           // it never reached the screen
    bool tearing = false;           // could change the picture halfway through a refresh
    int8_t syncInterval = -1;       // refreshes that the program asked Present to wait for; -1 = unknown. The driver may ignore it
    FrameOrigin origin = FrameOrigin::NotSaid;
    uint32_t output = UINT32_MAX;   // index into Graphics::outputs. Only known for frames that went straight to the screen
};

// One of the video outputs of a graphics card.
struct ScreenOutput
{
    uint64_t adapter = 0;           // as in GpuEngine
    uint32_t source = 0;
    uint64_t luid = 0;              // identifies the same card in the programming interfaces of Windows; 0 = unknown
};

// An image that the driver made and showed along with a frame of the game, without a Present of its own.
struct GeneratedDisplay
{
    uint32_t frame = 0;             // index into Graphics::frames
    int64_t shown = 0;
    FrameOrigin origin = FrameOrigin::NotSaid;
};

// Games with NVIDIA Reflex announce each step of their frames. It is the only way to count the rendered frames under DLSS frame
// generation. The values are those of the event.
enum class GameStep : uint8_t { SimulationStart, SimulationEnd, SubmitStart, SubmitEnd, PresentStart, PresentEnd, Count };
struct GameMarker
{
    int64_t time = 0;
    uint32_t process = 0;           // as in GameFrame
    uint64_t id = 0;                // of the frame, the same in all its steps
    GameStep step = GameStep::SimulationStart;
};

struct GpuEngine
{
    uint64_t adapter = 0;
    uint32_t node = 0;
    std::string name;               // "3D", "Copy"...
};

// A thread or a queue could not continue until Windows had video memory ready: new memory, or memory brought back into the card.
struct MemoryWait
{
    static constexpr uint32_t kNone = UINT32_MAX;
    int64_t t0 = 0, t1 = 0;
    uint32_t process = 0;           // as in GameFrame
    uint32_t thread = kNone;        // the one that waited, as in GameFrame; kNone if it was a queue of the graphics card
    uint64_t bytes = 0;             // size of the request that it waited for; 0 = unknown
};

struct GpuPacket
{
    int64_t queued = 0, t0 = 0, t1 = 0;
    uint32_t process = 0;           // as in GameFrame
    uint32_t engine = 0;            // index into Graphics::engines
    uint32_t memoryWait = MemoryWait::kNone;    // index into Graphics::memoryWaits: the wait that held back its queue while it was queued
    bool estimated = false;         // the GPU schedules its own queue, so t0 is deduced
};

struct Graphics
{
    std::vector<GameFrame> frames;  // by presentStart
    std::vector<GpuEngine> engines;
    std::vector<GpuPacket> packets; // by t0
    std::vector<MemoryWait> memoryWaits;        // by t1
    std::vector<GeneratedDisplay> generated;    // by frame
    std::vector<GameMarker> markers;            // by time
    std::vector<ScreenOutput> outputs;
};
}
