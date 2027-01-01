// Copyright (C) 2017-2024 Intel Corporation
// SPDX-License-Identifier: MIT

#pragma once
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>
#include <windows.h>
#include <tdh.h> // Must include after windows.h
#include "TraceLogging.h"

struct EventMetadataKey {
    GUID guid_;
    EVENT_DESCRIPTOR desc_;
};

struct EventMetadataKeyHash { size_t operator()(EventMetadataKey const& k) const; }; 
struct EventMetadataKeyEqual { bool operator()(EventMetadataKey const& lhs, EventMetadataKey const& rhs) const; };

// Kernel-Profiler: an ETL is untrusted input, so an event whose payload doesn't match its
// metadata throws instead of being read out of bounds.
struct EventDataError : std::runtime_error { using std::runtime_error::runtime_error; };

enum PropertyStatus {
    PROP_STATUS_NOT_FOUND       = 0,
    PROP_STATUS_FOUND           = 1 << 0,
    PROP_STATUS_CHAR_STRING     = 1 << 1,
    PROP_STATUS_WCHAR_STRING    = 1 << 2,
    PROP_STATUS_NULL_TERMINATED = 1 << 3,
    PROP_STATUS_POINTER_SIZE    = 1 << 4,
};

struct EventDataDesc {
    wchar_t const* name_;   // Property name
    void* data_;            // OUT pointer to property data
    uint32_t size_;         // OUT size of a property data element
    uint32_t count_;        // OUT number of elements (if it's an array property)
    uint32_t status_;       // OUT PropertyStatus result of search

    template<typename T> T GetData() const
    {
        assert(status_ & PROP_STATUS_FOUND);
        assert(data_ != nullptr);

        // Expect the correct size, except allow 32-bit pointer/size_t to promote to u64
        assert(
            size_ == sizeof(T) ||
            ((status_ & PROP_STATUS_POINTER_SIZE) != 0 && size_ == 4 && sizeof(T) == 8));

        // Kernel-Profiler: enforce the asserts above in every build.
        if ((status_ & PROP_STATUS_FOUND) == 0 ||
            !(size_ == sizeof(T) || ((status_ & PROP_STATUS_POINTER_SIZE) != 0 && size_ == 4 && sizeof(T) == 8))) {
            throw EventDataError("unexpected property size");
        }

        T t {};
        memcpy(&t, data_, size_);
        return t;
    }

    template<typename T> T* GetArray(uint32_t expectedCount) const
    {
        assert(status_ & PROP_STATUS_FOUND);
        assert(data_ != nullptr);
        assert(size_ == sizeof(T));
        assert(count_ == expectedCount); (void) expectedCount;

        // Kernel-Profiler: enforce the asserts above in every build.
        if ((status_ & PROP_STATUS_FOUND) == 0 || size_ != sizeof(T) || count_ != expectedCount) {
            throw EventDataError("unexpected array size");
        }

        return (T*) data_;
    }
};

template<> std::string EventDataDesc::GetData<std::string>() const;
template<> std::wstring EventDataDesc::GetData<std::wstring>() const;
// specialization for bool because it is actually stored as uint32_t
template<> bool EventDataDesc::GetData<bool>() const;

struct EventMetadata {
    std::unordered_map<EventMetadataKey, std::vector<uint8_t>, EventMetadataKeyHash, EventMetadataKeyEqual> metadata_;

    void AddMetadata(EVENT_RECORD* eventRecord);
    void GetEventData(EVENT_RECORD* eventRecord, EventDataDesc* desc, uint32_t descCount, uint32_t optionalCount=0);
    void GetEventData(EVENT_RECORD* eventRecord, EventDataDesc* desc, uint32_t* descCount);

    template<typename T> T GetEventData(EVENT_RECORD* eventRecord, wchar_t const* name)
    {
        EventDataDesc desc = { name };
        GetEventData(eventRecord, &desc, 1);
        return desc.GetData<T>();
    }

private:
    uint32_t GetEventDataWithCount(EVENT_RECORD* eventRecord, EventDataDesc* desc, uint32_t descCount);
};
