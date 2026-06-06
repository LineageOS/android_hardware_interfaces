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

#include <DspClipState.h>

#include <gtest/gtest.h>
#define LOG_TAG "DspClipState_Test"
#include <log/log.h>

using android::hardware::audio::common::DspClipState;

TEST(DspClipStateTest, EmptyState) {
    DspClipState state;
    EXPECT_TRUE(state.empty());
    EXPECT_FALSE(state.hasNext());
    EXPECT_EQ(DspClipState::kError, state.currentFrames());
    int64_t frames = 5;
    EXPECT_EQ(DspClipState::kError, state.consumeCurrent(&frames));
    EXPECT_EQ(5, frames);
    EXPECT_EQ(DspClipState::kError, state.trimCurrentFrames(10));
    EXPECT_EQ(DspClipState::kError, state.updateLastSourceCount(10));
    EXPECT_EQ(0, state.erase());
    EXPECT_EQ(0, state.eraseAllNext());
    EXPECT_FALSE(state.removeCurrent());
    EXPECT_EQ("[]", state.log());

    EXPECT_FALSE(state.addChunk(100, 10));
    EXPECT_TRUE(state.empty());
    EXPECT_EQ("[]", state.log());
}

TEST(DspClipStateTest, AddAndLimit) {
    DspClipState state;
    EXPECT_TRUE(state.empty());
    for (size_t i = 0; i < DspClipState::kClipCountLimit; ++i) {
        EXPECT_TRUE(state.addClip());
        EXPECT_FALSE(state.empty());
        if (i == 0) {
            EXPECT_FALSE(state.hasNext());
        } else {
            EXPECT_TRUE(state.hasNext());
        }
    }
    // Attempt to exceed kClipCountLimit
    EXPECT_FALSE(state.addClip());
}

TEST(DspClipStateTest, AddChunk) {
    DspClipState state;
    state.addClip();
    EXPECT_TRUE(state.addChunk(20, 10));
    EXPECT_EQ(10, state.currentFrames());
    EXPECT_EQ("[10 frames (20 srcCnt)]", state.log());
}

TEST(DspClipStateTest, AddInvalidChunk) {
    DspClipState state;
    state.addClip();
    // Valid: zero frames, zero source units (metadata/padding)
    EXPECT_TRUE(state.addChunk(0, 0));
    // Valid: frames and source units
    EXPECT_TRUE(state.addChunk(100, 10));
    // Invalid: non-zero frames but zero source units
    EXPECT_FALSE(state.addChunk(0, 10));
    // Verify framesLeft only accounts for the valid 10-frame chunk
    EXPECT_EQ(10, state.currentFrames());
}

TEST(DspClipStateTest, ConsumeCurrent_ZeroFrameChunk) {
    DspClipState state;
    state.addClip();
    state.addChunk(15, 0);

    int64_t frames = 5;
    EXPECT_EQ(15, state.consumeCurrent(&frames));  // Consumes zero-frame chunk
    EXPECT_EQ(5, frames);                          // Target frame count is unmodified
}

TEST(DspClipStateTest, ConsumeCurrent_PartialChunk) {
    DspClipState state;
    state.addClip();
    state.addChunk(20, 10);  // chunk.frames > frames

    int64_t frames = 4;
    EXPECT_EQ(8, state.consumeCurrent(&frames));  // 20 * 4 / 10
    EXPECT_EQ(0, frames);
    EXPECT_EQ(6, state.currentFrames());
}

TEST(DspClipStateTest, ConsumeCurrent_ExactAndExceedChunk) {
    DspClipState state;
    state.addClip();
    state.addChunk(20, 10);  // chunk.frames <= frames

    int64_t frames = 15;
    EXPECT_EQ(20, state.consumeCurrent(&frames));
    EXPECT_EQ(5, frames);  // 5 frames left unsatisfied
    EXPECT_EQ(0, state.currentFrames());
}

TEST(DspClipStateTest, ConsumeAndTrimConsistency) {
    DspClipState state;
    state.addClip();
    state.addChunk(100, 10);
    int64_t frames = 2;
    EXPECT_EQ(20, state.consumeCurrent(&frames));  // Consumes from front
    EXPECT_EQ(8, state.currentFrames());
    EXPECT_EQ(20, state.trimCurrentFrames(6));  // Trims from back (8 - 6 = 2 frames)
    EXPECT_EQ(6, state.currentFrames());
}

TEST(DspClipStateTest, LinearMappingPrecision) {
    DspClipState state;
    state.addClip();

    const int64_t initialSource = 13;
    const int64_t initialFrames = 17;
    // 13 and 17 are prime, ensuring no common divisors.
    state.addChunk(initialSource, initialFrames);

    int64_t totalSourceConsumed = 0;
    // Consume 1 frame at a time to check that there are no rounding errors.
    for (int i = 0; i < initialFrames; ++i) {
        int64_t framesToConsume = 1;
        int64_t consumed = state.consumeCurrent(&framesToConsume);
        EXPECT_GE(consumed, 0);
        totalSourceConsumed += consumed;
        // After every step, framesToConsume should be 0 (satisfied)
        EXPECT_EQ(0, framesToConsume);
    }
    // Verify the mapping was preserved
    EXPECT_EQ(initialSource, totalSourceConsumed);
    EXPECT_EQ(0, state.currentFrames());
    // The last metadata/exhausted chunk should have been removed
    // (though a clip itself remains until removeCurrent is called)
    int64_t framesLeft = 0;
    // Should just clean up any 0-frame remainders
    EXPECT_EQ(0, state.consumeCurrent(&framesLeft));
    EXPECT_EQ(0, framesLeft);
}

TEST(DspClipStateTest, CoprimeLargeIncrements) {
    DspClipState state;
    state.addClip();
    state.addChunk(100, 151);  // 151 is prime

    int64_t totalSource = 0;
    int64_t step = 7;  // Coprime to both
    for (int i = 0; i < 151; i += step) {
        int64_t f = step;
        totalSource += state.consumeCurrent(&f);
    }
    EXPECT_EQ(100, totalSource);
    EXPECT_EQ(0, state.currentFrames());
}

TEST(DspClipStateTest, Erase) {
    DspClipState state;
    state.addClip();
    state.addChunk(10, 5);
    state.addClip();
    state.addChunk(20, 10);

    EXPECT_EQ(30, state.erase());
    EXPECT_TRUE(state.empty());
}

TEST(DspClipStateTest, EraseAllNext) {
    DspClipState state;
    state.addClip();
    state.addChunk(10, 5);
    state.addClip();
    state.addChunk(20, 10);

    EXPECT_EQ(20, state.eraseAllNext());
    EXPECT_FALSE(state.hasNext());
    EXPECT_EQ(5, state.currentFrames());
}

TEST(DspClipStateTest, RemoveCurrent) {
    DspClipState state;
    state.addClip();
    state.addChunk(10, 5);
    state.addClip();
    state.addChunk(20, 10);

    EXPECT_TRUE(state.removeCurrent());
    EXPECT_EQ(10, state.currentFrames());

    EXPECT_TRUE(state.removeCurrent());
    EXPECT_TRUE(state.empty());
}

TEST(DspClipStateTest, TrimCurrentFrames_NoOp) {
    DspClipState state;
    state.addClip();
    state.addChunk(20, 10);

    EXPECT_EQ(0, state.trimCurrentFrames(15));  // clip.framesLeft < frames
    EXPECT_EQ(0, state.trimCurrentFrames(10));  // clip.framesLeft == frames
    EXPECT_EQ(10, state.currentFrames());
}

TEST(DspClipStateTest, TrimCurrentFrames_PartialChunk) {
    DspClipState state;
    state.addClip();
    state.addChunk(20, 10);

    // Target 4 frames remaining. framesToTrim = 6 (chunk.frames > framesToTrim)
    EXPECT_EQ(12, state.trimCurrentFrames(4));  // 20 * 6 / 10
    EXPECT_EQ(4, state.currentFrames());
}

TEST(DspClipStateTest, TrimCurrentFrames_MultipleChunksAndZeroFrame) {
    DspClipState state;
    state.addClip();
    state.addChunk(10, 5);
    state.addChunk(15, 0);  // zero frame chunk
    state.addChunk(20, 10);

    // clip.framesLeft = 15. Target 2 frames remaining. framesToTrim = 13.
    // 1st iter: back chunk is (20,10) <= 13. Trim 20 source units, framesToTrim = 3.
    // 2nd iter: back chunk is (15,0) == 0. Trim 15 source units, framesToTrim = 3.
    // 3rd iter: back chunk is (10,5) > 3. Trim 10 * 3 / 5 = 6 source units, framesToTrim = 0.
    // Total source units trimmed: 20 + 15 + 6 = 41
    EXPECT_EQ(41, state.trimCurrentFrames(2));
    EXPECT_EQ(2, state.currentFrames());
}

TEST(DspClipStateTest, LogMultipleClips) {
    DspClipState state;
    state.addClip();
    state.addChunk(10, 5);
    state.addChunk(5, 5);
    state.addClip();
    state.addChunk(20, 10);
    EXPECT_EQ("[10 frames (15 srcCnt), 10 frames (20 srcCnt)]", state.log());
}

TEST(DspClipStateTest, UpdateLastSourceCount) {
    DspClipState state;
    // Failure: Clip exists but no chunks
    state.addClip();
    EXPECT_EQ(DspClipState::kError, state.updateLastSourceCount(10));
    // Update single chunk
    state.addChunk(100, 10);
    EXPECT_EQ(150, state.updateLastSourceCount(50));
    EXPECT_EQ("[10 frames (150 srcCnt)]", state.log());
    // Failure: Negative delta
    EXPECT_EQ(DspClipState::kError, state.updateLastSourceCount(-10));
    // Update the last chunk of the last clip
    state.addClip();
    state.addChunk(20, 5);
    EXPECT_EQ(30, state.updateLastSourceCount(10));
    // Verify first clip remains 150, second clip is now 30
    EXPECT_EQ("[10 frames (150 srcCnt), 5 frames (30 srcCnt)]", state.log());
}
