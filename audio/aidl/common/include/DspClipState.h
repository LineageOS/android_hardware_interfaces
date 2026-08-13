/*
 * Copyright (C) 2026 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#pragma once

#include <string>
#include <vector>

namespace android::hardware::audio::common {

/**
 * The `DspClipState` class manages a queue of audio clips to track the
 * relationship between compressed bitstream sizes and their corresponding
 * playback duration in frames. Each clip consists of multiple chunks that
 * map a specific source units count to a frame count, allowing the class to
 * calculate proportional source offsets when consuming or trimming data
 * based on time. It supports a limited queue to handle transitions between
 * audio segments and includes logic to process zero-frame metadata chunks,
 * ensuring precise synchronization between compressed audio blocks and
 * their actual output duration.
 */
class DspClipState {
  public:
    static constexpr int64_t kError = -1;
    static constexpr size_t kClipCountLimit = 2;

    // Chunk can be:
    //  - empty (0, 0)
    //  - metadata (N, 0), N != 0
    //  - audio (N, M), N, M != 0
    // chunks with no bytes but with non-zero frames are not allowed
    struct Chunk {
        int64_t sourceCount = 0;
        int64_t frames = 0;
    };
    struct Clip {
        std::vector<Chunk> chunks;
        int64_t framesLeft = 0;
        int64_t delayFrames = 0;
        int64_t delayFramesLeft = 0;
        int64_t paddingFrames = 0;
    };

    bool addClip() {
        if (mClips.size() < kClipCountLimit) {
            mClips.push_back(Clip());
            return true;
        }
        return false;
    }
    bool addChunk(int64_t sourceCount, int64_t frames);
    int64_t consumeCurrent(int64_t* frames);
    int64_t currentDelayFramesLeft() const {
        if (mClips.empty()) return 0;
        return mClips.front().delayFramesLeft;
    }
    int64_t currentFrames() const {
        if (mClips.empty()) return kError;
        const auto& clip = mClips.front();
        return std::max(static_cast<int64_t>(0),
                        clip.framesLeft - clip.delayFramesLeft - clip.paddingFrames);
    }
    bool empty() const { return mClips.empty(); }
    int64_t erase();
    int64_t eraseAllNext();
    bool hasNext() const { return mClips.size() > 1; }
    int64_t removeCurrent();
    // Trims the active (front) clip until at most targetRemainingFrames remain.
    int64_t trimCurrentFrames(int64_t targetRemainingFrames);
    // Trims the latest queued (back) clip until at most targetRemainingFrames remain.
    int64_t trimLastFrames(int64_t targetRemainingFrames);
    int64_t updateLastSourceCount(int64_t delta) {
        if (mClips.empty() || delta < 0) return kError;
        auto& lastClip = mClips.back();
        if (lastClip.chunks.empty()) return kError;
        return lastClip.chunks.back().sourceCount += delta;
    }

    void setLastMetadata(int64_t delay, int64_t padding);

    std::string log() const;

  private:
    // Processes chunks within the given clip from the specified
    // direction to satisfy a target frame count. It decrements the
    // `framesToProcess` reference by the number of frames successfully
    // accounted for (stopping at zero if the request is fully satisfied)
    // and returns the total `sourceCount` associated with those frames.
    // This return value includes both the proportional source units of
    // partially processed chunks and the full source units of any metadata
    // (zero-frame) chunks encountered during the operation.
    int64_t processClip(Clip& clip, int64_t* framesToProcess, bool fromFront);
    int64_t trimClipFrames(Clip& clip, int64_t targetRemainingFrames);

    std::vector<Clip> mClips;
};

}  // namespace android::hardware::audio::common
