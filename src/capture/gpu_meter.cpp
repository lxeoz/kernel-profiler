#include "capture/gpu_meter.h"
#include "base/clock.h"
#include "base/event_sources.h"
#include "capture/luid.h"
#include "capture/session_properties.h"

#include <winternl.h>
#include <d3dkmthk.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <mutex>

namespace kprof
{
namespace
{
constexpr EVENT_DESCRIPTOR kReadingEvent = { 1, 0, 0, TRACE_LEVEL_INFORMATION, 0, 0, 1 };

// While the driver answers, it holds a lock that programs need to get video memory. Asking for the clock takes 1 ms, and for
// the power and the memory up to 5, so that is only done one time in four. What is limiting the clock is never asked: only
// NVIDIA's library tells it, and it holds the lock for 14 ms, which makes a game that is loading textures stutter.
constexpr std::chrono::milliseconds kEvery{ 500 };
constexpr int kPowerEvery = 4;

template <class T> bool query(D3DKMT_HANDLE adapter, KMTQUERYADAPTERINFOTYPE type, T& data)
{
    D3DKMT_QUERYADAPTERINFO info{ adapter, type, &data, sizeof(data) };
    return NT_SUCCESS(D3DKMTQueryAdapterInfo(&info));
}

uint32_t megahertz(uint64_t hertz) { return (uint32_t)std::min<uint64_t>((hertz + 500'000) / 1'000'000, UINT32_MAX); }

bool readClock(const D3DKMT_HANDLE adapter, uint32_t engine, GpuRecord& record)
{
    D3DKMT_NODE_PERFDATA data{};
    data.NodeOrdinal = engine;
    if (!query(adapter, KMTQAITYPE_NODEPERFDATA, data) || !data.Frequency) return false;
    record.coreMhz = megahertz(data.Frequency);
    record.mostCoreMhz = megahertz(std::max(data.MaxFrequency, data.MaxFrequencyOC));
    return true;
}

// The same query also returns the temperature and the fan speed, which are not recorded.
void readMemoryAndPower(D3DKMT_HANDLE adapter, GpuRecord& record)
{
    D3DKMT_ADAPTER_PERFDATA data{};
    if (!query(adapter, KMTQAITYPE_ADAPTERPERFDATA, data)) return;
    record.power = (uint16_t)std::min<ULONG>(data.Power, UINT16_MAX);
    record.memoryMhz = megahertz(data.MemoryFrequency);
    record.mostMemoryMhz = megahertz(std::max(data.MaxMemoryFrequency, data.MaxMemoryFrequencyOC));
}

uint32_t drawingEngine(D3DKMT_HANDLE adapter)
{
    for (UINT node = 0; node < 64; ++node)
    {
        D3DKMT_NODEMETADATA data{};
        data.NodeOrdinalAndAdapterIndex = node;
        if (!query(adapter, KMTQAITYPE_NODEMETADATA, data)) break;
        if (data.NodeData.EngineType == DXGK_ENGINE_TYPE_3D) return node;
    }
    return 0;
}

bool isGraphicsCard(D3DKMT_HANDLE adapter)
{
    D3DKMT_ADAPTERTYPE type{};
    return query(adapter, KMTQAITYPE_ADAPTERTYPE, type) && type.RenderSupported && !type.SoftwareDevice;
}

std::vector<D3DKMT_ADAPTERINFO> openAdapters()
{
    D3DKMT_ENUMADAPTERS2 all{};
    if (!NT_SUCCESS(D3DKMTEnumAdapters2(&all)) || !all.NumAdapters) return {};
    std::vector<D3DKMT_ADAPTERINFO> adapters(all.NumAdapters);
    all.pAdapters = adapters.data();
    if (!NT_SUCCESS(D3DKMTEnumAdapters2(&all))) return {};
    adapters.resize(std::min<size_t>(all.NumAdapters, adapters.size()));
    return adapters;
}

void closeAdapter(D3DKMT_HANDLE adapter)
{
    D3DKMT_CLOSEADAPTER close{ adapter };
    D3DKMTCloseAdapter(&close);
}
}

std::unique_ptr<GpuMeter> GpuMeter::prepare()
{
    std::unique_ptr<GpuMeter> meter(new GpuMeter());
    for (const D3DKMT_ADAPTERINFO& adapter : openAdapters())
    {
        Card card{ .handle = adapter.hAdapter };
        GpuRecord first;
        if (!isGraphicsCard(adapter.hAdapter) || (card.engine = drawingEngine(adapter.hAdapter), !readClock(adapter.hAdapter, card.engine, first)))
        {
            closeAdapter(adapter.hAdapter);
            continue;
        }
        card.adapter = luidNumber(adapter.AdapterLuid);
        meter->cards_.push_back(card);
    }
    return meter->cards_.empty() ? nullptr : std::move(meter);
}

Result<void> GpuMeter::start(TRACEHANDLE recording)
{
    if (ULONG s = EventRegister(&source::OwnGpu, nullptr, nullptr, &writer_); s != ERROR_SUCCESS) return fail(describeWin32(s));
    if (ULONG s = enableOwnProvider(recording, source::OwnGpu, kReadingEvent.Keyword); s != ERROR_SUCCESS) return fail(describeWin32(s));
    thread_ = std::jthread([this](std::stop_token stop) { run(stop); });
    return {};
}

GpuMeter::~GpuMeter()
{
    thread_ = {};
    for (const Card& card : cards_) closeAdapter(card.handle);
    if (writer_) EventUnregister(writer_);
}

void GpuMeter::run(std::stop_token stop)
{
    std::mutex mutex;
    std::condition_variable_any asleep;
    std::unique_lock lock(mutex);
    while (!stop.stop_requested())
    {
        for (Card& card : cards_) read(card);
        asleep.wait_for(lock, stop, kEvery, [] { return false; });
    }
}

void GpuMeter::read(Card& card)
{
    const int64_t time = currentTicks();
    GpuRecord record{ .adapter = card.adapter, .since = card.asked ? card.asked : time };
    // If this fails the record is written anyway, with an unknown clock: the previous one is no longer true.
    readClock(card.handle, card.engine, record);
    if (card.turn++ % kPowerEvery == 0) readMemoryAndPower(card.handle, record);
    else record.memoryMhz = card.last.memoryMhz, record.mostMemoryMhz = card.last.mostMemoryMhz, record.power = card.last.power;
    card.asked = time;
    card.last = record;
    EVENT_DATA_DESCRIPTOR data;
    EventDataDescCreate(&data, &record, sizeof(record));
    EventWrite(writer_, &kReadingEvent, 1, &data);
}
}
