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

#include "include/DspClipState.h"

#include <sstream>

namespace android::hardware::audio::common {

bool DspClipState::addChunk(int64_t sourceCount, int64_t frames) {
    if (mClips.empty() || (frames > 0 && sourceCount == 0)) return false;
    mClips.back().chunks.push_back({sourceCount, frames});
    mClips.back().framesLeft += frames;
    return true;
}

int64_t DspClipState::erase() {
    int64_t sourceTrimmed = 0;
    for (const auto& clip : mClips) {
        for (const auto& chunk : clip.chunks) {
            sourceTrimmed += chunk.sourceCount;
        }
    }
    mClips.clear();
    return sourceTrimmed;
}

int64_t DspClipState::eraseAllNext() {
    int64_t sourceTrimmed = 0;
    while (mClips.size() > 1) {
        for (const auto& chunk : mClips.back().chunks) {
            sourceTrimmed += chunk.sourceCount;
        }
        mClips.pop_back();
    }
    return sourceTrimmed;
}

int64_t DspClipState::processClip(Clip& clip, int64_t* framesToProcess, bool fromFront) {
    const int64_t initialFramesToProcess = *framesToProcess;
    int64_t sourceProcessed = 0;
    while (!clip.chunks.empty() &&
           (*framesToProcess > 0 ||
            (fromFront ? clip.chunks.front().frames : clip.chunks.back().frames) == 0)) {
        Chunk& chunk = fromFront ? clip.chunks.front() : clip.chunks.back();
        if (chunk.frames == 0) {
            sourceProcessed += chunk.sourceCount;
            if (fromFront) {
                clip.chunks.erase(clip.chunks.begin());
            } else {
                clip.chunks.pop_back();
            }
        } else if (chunk.frames > *framesToProcess) {
            int64_t processed = chunk.sourceCount * *framesToProcess / chunk.frames;
            chunk.frames -= *framesToProcess;
            chunk.sourceCount -= processed;
            clip.framesLeft -= *framesToProcess;
            sourceProcessed += processed;
            *framesToProcess = 0;
        } else {
            *framesToProcess -= chunk.frames;
            clip.framesLeft -= chunk.frames;
            sourceProcessed += chunk.sourceCount;
            if (fromFront) {
                clip.chunks.erase(clip.chunks.begin());
            } else {
                clip.chunks.pop_back();
            }
        }
    }
    if (fromFront) {
        if (clip.delayFramesLeft > 0) {
            const int64_t framesConsumed = initialFramesToProcess - *framesToProcess;
            clip.delayFramesLeft =
                    std::max(static_cast<int64_t>(0), clip.delayFramesLeft - framesConsumed);
        }
        // Clamp paddingFrames if consuming from the front cuts into the end padding.
        clip.paddingFrames = std::min(clip.paddingFrames, clip.framesLeft);
    } else {
        if (clip.paddingFrames > 0) {
            const int64_t framesTrimmed = initialFramesToProcess - *framesToProcess;
            clip.paddingFrames =
                    std::max(static_cast<int64_t>(0), clip.paddingFrames - framesTrimmed);
        }
        // Clamp delayFramesLeft if aggressive backward trimming cuts into the initial delay.
        clip.delayFramesLeft = std::min(clip.delayFramesLeft, clip.framesLeft);
    }
    return sourceProcessed;
}

int64_t DspClipState::consumeCurrent(int64_t* frames) {
    if (mClips.empty()) return kError;
    return processClip(mClips.front(), frames, true /*fromFront*/);
}

int64_t DspClipState::removeCurrent() {
    if (!empty()) {
        int64_t sourceLeft = 0;
        for (const auto& chunk : mClips.front().chunks) {
            sourceLeft += chunk.sourceCount;
        }
        mClips.erase(mClips.begin());
        return sourceLeft;
    }
    return 0;
}

int64_t DspClipState::trimClipFrames(Clip& clip, int64_t targetRemainingFrames) {
    if (clip.framesLeft <= targetRemainingFrames) return 0;
    int64_t framesToTrim = clip.framesLeft - targetRemainingFrames;
    return processClip(clip, &framesToTrim, false /*fromFront*/);
}

int64_t DspClipState::trimCurrentFrames(int64_t targetRemainingFrames) {
    if (mClips.empty()) return kError;
    return trimClipFrames(mClips.front(), targetRemainingFrames);
}

int64_t DspClipState::trimLastFrames(int64_t targetRemainingFrames) {
    if (mClips.empty()) return kError;
    return trimClipFrames(mClips.back(), targetRemainingFrames);
}

void DspClipState::setLastMetadata(int64_t delay, int64_t padding) {
    if (!mClips.empty()) {
        auto& clip = mClips.back();
        const int64_t consumedDelay = clip.delayFrames - clip.delayFramesLeft;
        clip.delayFramesLeft = std::max(static_cast<int64_t>(0), delay - consumedDelay);
        clip.delayFrames = delay;
        clip.paddingFrames = padding;
    }
}

std::string DspClipState::log() const {
    std::ostringstream s;
    s << "[";
    for (size_t i = 0; i < mClips.size(); ++i) {
        const auto& c = mClips[i];
        if (i > 0) s << ", ";
        s << c.framesLeft << " frames (";
        int64_t u = 0;
        for (const auto& chunk : c.chunks) u += chunk.sourceCount;
        s << u << " srcCnt)";
    }
    s << "]";
    return s.str();
}

}  // namespace android::hardware::audio::common
