#pragma once
#include "capture/private_listener.h"

#include <array>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace kprof
{
// Goes before the original event of Windows, which follows unchanged.
struct GraphicsStateHeader
{
    uint16_t id = 0;
    uint8_t version = 0, zero = 0;
    uint32_t pid = 0;
};
static_assert(sizeof(GraphicsStateHeader) == 8);    // as it is written in the capture

// The objects that are open now in the graphics cards: the last event about each one that has not been closed.
class GraphicsObjects
{
public:
    struct Event
    {
        GraphicsStateHeader header;
        std::vector<std::byte> payload;
    };

    void hear(const GraphicsStateHeader& header, std::span<const std::byte> payload);
    // Each object comes after the one that it belongs to.
    std::vector<Event> all() const;
    bool complete() const { return complete_; }             // false if some object did not fit

private:
    std::map<std::pair<int, std::string>, Event> events_;   // by kind and identifier
    bool complete_ = true;
};

// A snapshot has to say what was already open in the graphics card, or its work would have no owner. When Windows is asked for
// that list, everything that draws stops for some 20 ms. So this asks once, at the start, and then follows the changes.
class GraphicsWatch final : public PrivateListener
{
public:
    static Result<std::unique_ptr<GraphicsWatch>> start();
    ~GraphicsWatch() { close(); }

    // False if something was missed or could not be written. Then the caller asks Windows for the list, and repeated entries do no harm.
    bool copyTo(TRACEHANDLE session);

private:
    GraphicsWatch();
    void hear(const EVENT_RECORD& record) override;
    void write(int64_t until) override { written_ = until; }

    std::mutex mutex_;
    GraphicsObjects objects_;
};
}
