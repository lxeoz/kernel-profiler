#pragma once
#include "trace/kernel_events.h"

#include <cstring>
#include <string>

namespace kprof
{
// Reads a payload in order without leaving its bounds. After the first overrun every read returns zeros and ok() is false.
class Reader
{
public:
    explicit Reader(Payload data) : data_(data) {}

    template <class T> T get()
    {
        T value{};
        if (!take(sizeof(T))) return value;
        memcpy(&value, data_.data() - sizeof(T), sizeof(T));
        return value;
    }

    void skip(size_t bytes) { take(bytes); }
    size_t left() const { return data_.size(); }
    Payload rest() const { return data_; }
    bool ok() const { return ok_; }

    // The account of a process event: four zero bytes if there is none, otherwise a TOKEN_USER (16 bytes) and the SID.
    void skipAccount()
    {
        if (!get<uint32_t>()) return;
        skip(12 + 1);
        const size_t subAuthorities = get<uint8_t>();
        skip(6 + 4 * subAuthorities);
    }

    // Strings may be unterminated if the event is truncated.
    std::string ansi() { return text<char>(); }
    std::wstring wide() { return text<wchar_t>(); }

private:
    // Measures the string before copying it: a capture can have millions of them.
    template <class Char> std::basic_string<Char> text()
    {
        const auto at = [&](size_t i) {
            Char c;
            memcpy(&c, data_.data() + i * sizeof(Char), sizeof(Char));
            return c;
        };
        const size_t most = left() / sizeof(Char);
        size_t length = 0;
        while (length < most && at(length)) ++length;
        std::basic_string<Char> out(length, Char{});
        if (length) memcpy(out.data(), data_.data(), length * sizeof(Char));
        data_ = data_.subspan((length < most ? length + 1 : length) * sizeof(Char));
        return out;
    }

    bool take(size_t bytes)
    {
        if (data_.size() < bytes)
        {
            ok_ = false;
            data_ = {};
            return false;
        }
        data_ = data_.subspan(bytes);
        return true;
    }

    Payload data_;
    bool ok_ = true;
};
}
