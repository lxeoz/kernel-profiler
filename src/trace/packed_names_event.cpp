#include "trace/packed_names_event.h"
#include "base/event_sources.h"
#include "trace/clean_text.h"
#include "trace/payload_reader.h"

#include <algorithm>
#include <cstring>
#include <string_view>
#include <unordered_map>
#include <utility>

// Layout of an event. Every list comes after its count:
//
//     u32 date, u32 size, u16 length and UTF-16 path of the file; text description
//     u32 count, texts              u16 length and UTF-8
//     u32 count, functions          u32 start, u32 text, u8 whether the name is real
//     u32 count, runs               u32 first, u32 last, u32 function
//     u32 count, lists              u8 count, u32 texts
//     u32 count, places             u32 address, u32 list, u8 whether it is a return address
//
// The indices refer to the lists of the same event.
namespace kprof
{
const EVENT_DESCRIPTOR kPackedNamesEvent = { .Id = 1, .Level = TRACE_LEVEL_INFORMATION, .Keyword = 1 };

namespace
{
constexpr size_t kMaxText = 4096;                   // bytes
constexpr size_t kMaxPath = 32768;                  // characters
constexpr size_t kMaxDepth = 255;                   // texts in a list: its count is a byte
// A short event can refer to the same long text many times. No real capture comes near this limit.
constexpr size_t kMaxMemory = 512u << 20;

constexpr size_t kFunctionBytes = 9, kRunBytes = 12, kPlaceBytes = 9;
constexpr size_t kCounts = 5 * sizeof(uint32_t);

struct Bytes
{
    std::vector<uint8_t> data;
    uint32_t count = 0;

    template <class T> void put(T value)
    {
        const size_t at = data.size();
        data.resize(at + sizeof(T));
        memcpy(data.data() + at, &value, sizeof(T));
    }
    void putText(std::string_view text)
    {
        put((uint16_t)text.size());
        data.append_range(text);
    }
};

std::string_view cut(std::string_view text) { return text.substr(0, kMaxText); }

// Fills events one after another. What several of them need is repeated in each one.
class Writer
{
public:
    Writer(const Module& module, const PackedNames& names, size_t largest) : names_(names), largest_(largest)
    {
        const std::wstring_view path = std::wstring_view(module.path).substr(0, kMaxPath);
        start_.put(module.timeDateStamp);
        start_.put(module.size);
        start_.put((uint16_t)path.size());
        for (wchar_t c : path) start_.put(c);
        start_.putText(cut(names.description));
    }

    void add(const PackedNames::Run& run)
    {
        const PackedNames::Function& function = names_.functions[run.function];
        if (!makeRoom([&] { return kRunBytes + (functionIndex_.contains(run.function) ? 0 : kFunctionBytes + textBytes(function.text)); })) return;
        const auto [index, added] = functionIndex_.try_emplace(run.function, functions_.count);
        if (added)
        {
            const uint32_t text = textIndex(function.text);
            functions_.put(function.start);
            functions_.put(text);
            functions_.put((uint8_t)function.known);
            ++functions_.count;
        }
        runs_.put(run.first);
        runs_.put(run.last);
        runs_.put(index->second);
        ++runs_.count;
    }

    void add(const PackedNames::Place& place, bool returnAddress)
    {
        const std::vector<uint32_t>& list = names_.lists[place.list];
        const auto needed = [&] {
            size_t bytes = kPlaceBytes;
            if (listIndex_.contains(place.list)) return bytes;
            bytes += 1 + list.size() * sizeof(uint32_t);
            for (uint32_t text : list) bytes += textBytes(text);
            return bytes;
        };
        if (list.size() > kMaxDepth || !makeRoom(needed)) return;
        const auto [index, added] = listIndex_.try_emplace(place.list, lists_.count);
        if (added)
        {
            lists_.put((uint8_t)list.size());
            for (uint32_t text : list) lists_.put(textIndex(text));
            ++lists_.count;
        }
        places_.put(place.rva);
        places_.put(index->second);
        places_.put((uint8_t)returnAddress);
        ++places_.count;
    }

    std::vector<std::vector<uint8_t>> finish()
    {
        if (size() <= largest_ && (!empty() || events_.empty())) flush();
        return std::move(events_);
    }

private:
    bool empty() const { return !runs_.count && !places_.count; }
    size_t size() const
    {
        size_t bytes = start_.data.size() + kCounts;
        for (const Bytes* part : { &texts_, &functions_, &runs_, &lists_, &places_ }) bytes += part->data.size();
        return bytes;
    }
    // At most: a text that is already in this event takes nothing.
    size_t textBytes(uint32_t text) const { return sizeof(uint16_t) + cut(names_.texts[text]).size(); }

    // Starts another event if what comes next does not fit in this one. Returns false if it does not fit
    // even in an empty event. `needed` is asked again because a new event repeats what the old one had.
    template <class Needed> bool makeRoom(Needed needed)
    {
        if (size() + needed() <= largest_) return true;
        if (empty()) return false;
        flush();
        return size() + needed() <= largest_;
    }

    uint32_t textIndex(uint32_t text)
    {
        const auto [index, added] = textIndex_.try_emplace(text, texts_.count);
        if (added)
        {
            texts_.putText(cut(names_.texts[text]));
            ++texts_.count;
        }
        return index->second;
    }

    void flush()
    {
        Bytes event = start_;
        for (Bytes* part : { &texts_, &functions_, &runs_, &lists_, &places_ })
        {
            event.put(part->count);
            event.data.append_range(part->data);
            *part = {};
        }
        events_.push_back(std::move(event.data));
        textIndex_.clear();
        functionIndex_.clear();
        listIndex_.clear();
    }

    const PackedNames& names_;
    size_t largest_;
    Bytes start_, texts_, functions_, runs_, lists_, places_;
    std::unordered_map<uint32_t, uint32_t> textIndex_, functionIndex_, listIndex_;      // index in names_ -> index in the event
    std::vector<std::vector<uint8_t>> events_;
};

std::string readText(Reader& in)
{
    const uint16_t length = in.get<uint16_t>();
    const Payload rest = in.rest();
    in.skip(length);
    return in.ok() ? cleanText({ reinterpret_cast<const char*>(rest.data()), length }, kMaxText) : std::string();
}

// How many items come next, each of at least `shortest` bytes, or empty if they cannot fit in what is left.
std::optional<uint32_t> readCount(Reader& in, size_t shortest)
{
    const uint32_t count = in.get<uint32_t>();
    return in.ok() && count <= in.left() / shortest ? std::optional(count) : std::nullopt;
}

// Memory that the names can end up taking once each list is written out as text.
size_t memoryOf(const PackedModule& part)
{
    const PackedNames& names = part.names;
    size_t bytes = part.module.path.size() * sizeof(wchar_t) + names.functions.size() * sizeof(PackedNames::Function) + names.runs.size() * sizeof(PackedNames::Run)
        + (names.inlined[0].size() + names.inlined[1].size()) * sizeof(PackedNames::Place);
    for (const std::string& text : names.texts) bytes += sizeof(text) + text.size();
    for (const auto& list : names.lists)
        for (uint32_t text : list) bytes += 2 * sizeof(std::string) + names.texts[text].size() + part.module.path.size();
    return bytes;
}
}

std::vector<std::vector<uint8_t>> encodePackedNames(const Module& module, const PackedNames& names, size_t largest)
{
    Writer writer(module, names, largest);
    for (const PackedNames::Run& run : names.runs) writer.add(run);
    for (bool returnAddress : { false, true })
        for (const PackedNames::Place& place : names.inlined[returnAddress]) writer.add(place, returnAddress);
    return writer.finish();
}

std::optional<PackedModule> decodePackedNames(Payload data)
{
    Reader in(data);
    PackedModule out;
    out.module.timeDateStamp = in.get<uint32_t>();
    out.module.size = in.get<uint32_t>();
    const uint16_t length = in.get<uint16_t>();
    if (!in.ok() || length > in.left() / sizeof(wchar_t)) return std::nullopt;
    out.module.path.resize(length);
    for (wchar_t& c : out.module.path) c = in.get<wchar_t>();
    PackedNames& names = out.names;
    names.description = readText(in);

    const auto texts = readCount(in, sizeof(uint16_t));
    if (!texts) return std::nullopt;
    names.texts.reserve(*texts);
    for (uint32_t i = 0; i < *texts; ++i) names.texts.push_back(readText(in));

    const auto functions = readCount(in, kFunctionBytes);
    if (!functions) return std::nullopt;
    names.functions.reserve(*functions);
    for (uint32_t i = 0; i < *functions; ++i)
    {
        PackedNames::Function function;
        function.start = in.get<uint32_t>();
        function.text = in.get<uint32_t>();
        function.known = in.get<uint8_t>() != 0;
        if (function.text >= *texts) return std::nullopt;
        names.functions.push_back(function);
    }

    const auto runs = readCount(in, kRunBytes);
    if (!runs) return std::nullopt;
    names.runs.reserve(*runs);
    for (uint32_t i = 0; i < *runs; ++i)
    {
        PackedNames::Run run;
        run.first = in.get<uint32_t>();
        run.last = in.get<uint32_t>();
        run.function = in.get<uint32_t>();
        if (run.last < run.first || run.function >= *functions) return std::nullopt;
        names.runs.push_back(run);
    }

    const auto lists = readCount(in, 1);
    if (!lists) return std::nullopt;
    for (uint32_t i = 0; i < *lists; ++i)
    {
        std::vector<uint32_t>& list = names.lists.emplace_back();
        const uint8_t count = in.get<uint8_t>();
        if (count > in.left() / sizeof(uint32_t)) return std::nullopt;
        for (uint32_t k = 0; k < count; ++k)
            if (list.emplace_back(in.get<uint32_t>()) >= *texts) return std::nullopt;
    }

    const auto places = readCount(in, kPlaceBytes);
    if (!places) return std::nullopt;
    for (uint32_t i = 0; i < *places; ++i)
    {
        PackedNames::Place place;
        place.rva = in.get<uint32_t>();
        place.list = in.get<uint32_t>();
        const uint8_t kind = in.get<uint8_t>();
        if (place.list >= *lists || kind > 1) return std::nullopt;
        names.inlined[kind].push_back(place);
    }
    return in.ok() ? std::optional(std::move(out)) : std::nullopt;
}

void PackedNamesReader::onEvent(const EVENT_RECORD& record)
{
    const EVENT_HEADER& header = record.EventHeader;
    if (header.ProviderId != source::OwnNames || header.EventDescriptor.Id != kPackedNamesEvent.Id || header.EventDescriptor.Version != kPackedNamesEvent.Version) return;
    if (auto part = decodePackedNames({ static_cast<const uint8_t*>(record.UserData), record.UserDataLength })) add(std::move(*part));
}

void PackedNamesReader::add(PackedModule part)
{
    const size_t bytes = memoryOf(part);
    if (bytes > kMaxMemory - taken_) return;
    taken_ += bytes;

    PackedNames& all = found_[identityOf(part.module)];
    PackedNames& more = part.names;
    const auto texts = (uint32_t)all.texts.size(), functions = (uint32_t)all.functions.size(), lists = (uint32_t)all.lists.size();
    if (all.description.empty()) all.description = std::move(more.description);
    all.texts.append_range(std::move(more.texts));
    for (PackedNames::Function function : more.functions)
    {
        function.text += texts;
        all.functions.push_back(function);
    }
    for (PackedNames::Run run : more.runs)
    {
        run.function += functions;
        all.runs.push_back(run);
    }
    for (std::vector<uint32_t>& list : more.lists)
    {
        for (uint32_t& text : list) text += texts;
        all.lists.push_back(std::move(list));
    }
    for (bool returnAddress : { false, true })
        for (PackedNames::Place place : more.inlined[returnAddress])
        {
            place.list += lists;
            all.inlined[returnAddress].push_back(place);
        }
}

std::map<uint32_t, PackedNames> PackedNamesReader::take(const std::vector<Module>& modules)
{
    std::map<uint32_t, PackedNames> out;
    if (found_.empty()) return out;
    for (uint32_t i = 0; i < modules.size(); ++i)
    {
        auto known = found_.extract(identityOf(modules[i]));
        if (!known) continue;
        PackedNames& names = out[i] = std::move(known.mapped());
        std::ranges::stable_sort(names.runs, {}, &PackedNames::Run::first);
        // Runs that overlap contradict each other: the first one stays.
        size_t kept = 0;
        for (const PackedNames::Run& run : names.runs)
            if (!kept || run.first > names.runs[kept - 1].last) names.runs[kept++] = run;
        names.runs.resize(kept);
        for (std::vector<PackedNames::Place>& places : names.inlined)
        {
            std::ranges::stable_sort(places, {}, &PackedNames::Place::rva);
            const auto repeated = std::ranges::unique(places, {}, &PackedNames::Place::rva);
            places.erase(repeated.begin(), repeated.end());
        }
    }
    found_.clear();
    taken_ = 0;
    return out;
}
}
