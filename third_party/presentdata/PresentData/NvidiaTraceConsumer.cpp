// Copyright (c) 2025 NVIDIA CORPORATION & AFFILIATES. All rights reserved
// SPDX-License-Identifier: MIT

#include "PresentMonTraceConsumer.hpp"
#include "NvidiaTraceConsumer.hpp"

NVTraceConsumer::NVTraceConsumer()
{
    // Nothing to do
}

NVTraceConsumer::~NVTraceConsumer()
{
    // Nothing to do
}

void NVTraceConsumer::HandleNvidiaDisplayDriverEvent(EVENT_RECORD* const pEventRecord, PMTraceConsumer* const pmConsumer)
{
    enum {
        FlipRequest = 1
    };

    auto const& hdr = pEventRecord->EventHeader;
    switch (hdr.EventDescriptor.Id) {
    case FlipRequest: {
        // Kernel-Profiler: this provider has no manifest registered in the system, so decode the
        // layout of ddETWExternal.xml directly instead of loading a manifest into TDH.
#pragma pack(push, 1)
        struct FlipRequestData {
            uint64_t presentId;
            uint32_t token;
            uint32_t delay;
            uint64_t ts;
            uint32_t head;
            uint32_t vidPnSourceId;
            uint32_t gpu;
            uint64_t alloc;
        } data;
#pragma pack(pop)
        if (hdr.EventDescriptor.Version != 0 || pEventRecord->UserDataLength < sizeof(data)) {
            return;
        }
        memcpy(&data, pEventRecord->UserData, sizeof(data));
        (void) pmConsumer;

        auto alloc = data.alloc;
        auto vidPnSourceId = data.vidPnSourceId;
        auto& lastFlipTime = mLastFlipTimeByHead[vidPnSourceId];
        auto ts = data.ts;
        auto token = data.token;
        uint64_t proposedFlipTime = 0;
        uint64_t delay = 0;

        if (token == mLastFlipToken) {
            return;
        }
        mLastFlipToken = token;

        if (alloc == 0) {
            assert(!delay);
            assert(ts);
            // proposedFlipTime in number of ticks
            proposedFlipTime = ts;
            auto t1 = *(uint64_t*)&hdr.TimeStamp;
            if (proposedFlipTime >= t1) {
                delay = proposedFlipTime - t1;
            }

            if (proposedFlipTime && lastFlipTime && (proposedFlipTime < lastFlipTime)) {
                delay = lastFlipTime - proposedFlipTime;
                proposedFlipTime = lastFlipTime;
            }
        }

        lastFlipTime = proposedFlipTime;

        {
            NvFlipRequest flipRequest;
            flipRequest.FlipDelay = delay;
            flipRequest.FlipToken = token;
            // A flip that waits for VSync (DWM's, for example) never reaches ApplyFlipDelay, so its
            // entry may still be here. The newest request is the one the thread's next flip belongs
            // to; keeping the old entry would hand the DWM flip's delay to the application's flip.
            mNvFlipRequestByThreadId.insert_or_assign(hdr.ThreadId, flipRequest);
        }
        break;
    }
    default:
        break;
    }
}

void NVTraceConsumer::ApplyFlipDelay(PresentEvent* present, uint32_t threadId)
{
    auto flipIter = mNvFlipRequestByThreadId.find(threadId);
    if (flipIter != mNvFlipRequestByThreadId.end()) {
        present->FlipDelay = flipIter->second.FlipDelay;
        present->FlipToken = flipIter->second.FlipToken;
        // Clear the map (we want the whole map cleared, not just the element with the thread)
        mNvFlipRequestByThreadId.clear();
    }
}