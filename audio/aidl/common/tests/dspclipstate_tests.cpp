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
    EXPECT_EQ(DspClipState::kError, state.trimLastFrames(10));
    EXPECT_EQ(DspClipState::kError, state.updateLastSourceCount(10));
    EXPECT_EQ(0, state.erase());
    EXPECT_EQ(0, state.eraseAllNext());
    EXPECT_EQ(0, state.removeCurrent());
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
    EXPECT_EQ(20, state.trimLastFrames(6));  // Trims from back (8 - 6 = 2 frames)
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

    EXPECT_EQ(10, state.removeCurrent());
    EXPECT_EQ(10, state.currentFrames());

    EXPECT_EQ(20, state.removeCurrent());
    EXPECT_TRUE(state.empty());
}

TEST(DspClipStateTest, TrimLastFrames_NoOp) {
    DspClipState state;
    state.addClip();
    state.addChunk(20, 10);

    EXPECT_EQ(0, state.trimLastFrames(15));  // clip.framesLeft < frames
    EXPECT_EQ(0, state.trimLastFrames(10));  // clip.framesLeft == frames
    EXPECT_EQ(10, state.currentFrames());
}

TEST(DspClipStateTest, TrimLastFrames_PartialChunk) {
    DspClipState state;
    state.addClip();
    state.addChunk(20, 10);

    // Target 4 frames remaining. framesToTrim = 6 (chunk.frames > framesToTrim)
    EXPECT_EQ(12, state.trimLastFrames(4));  // 20 * 6 / 10
    EXPECT_EQ(4, state.currentFrames());
}

TEST(DspClipStateTest, TrimLastFrames_MultipleChunksAndZeroFrame) {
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
    EXPECT_EQ(41, state.trimLastFrames(2));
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

TEST(DspClipStateTest, MetadataAndCurrentFrames) {
    DspClipState state;
    EXPECT_EQ(DspClipState::kError, state.currentFrames());

    // Clip 1: 100 frames total, delay 10, padding 20 -> 70 playable frames
    state.addClip();
    state.addChunk(1000, 100);
    state.setLastMetadata(10, 20);
    EXPECT_EQ(70, state.currentFrames());

    // Consume 50 raw frames: 10 frames consume delay, 40 consume playable audio -> 30 playable left
    int64_t toConsume = 50;
    EXPECT_EQ(500, state.consumeCurrent(&toConsume));
    EXPECT_EQ(30, state.currentFrames());

    // Consume remaining 30 playable frames -> 0 playable frames left (clip has 20 padding
    // framesLeft)
    toConsume = 30;
    EXPECT_EQ(300, state.consumeCurrent(&toConsume));
    EXPECT_EQ(0, state.currentFrames());

    // Clip 2: 50 frames total, delay 5, padding 5 -> 40 playable frames
    state.addClip();
    state.addChunk(500, 50);
    state.setLastMetadata(5, 5);

    // Current clip is still Clip 1
    EXPECT_EQ(0, state.currentFrames());

    // Remove Clip 1: unconsumed source units = 200 (for remaining 20 padding frames)
    EXPECT_EQ(200, state.removeCurrent());

    // Now current clip is Clip 2 with 40 playable frames
    EXPECT_EQ(40, state.currentFrames());

    // Idempotent metadata updates
    state.setLastMetadata(5, 5);
    EXPECT_EQ(40, state.currentFrames());

    // Metadata updates with new padding
    state.setLastMetadata(5, 15);
    EXPECT_EQ(30, state.currentFrames());

    // Trimming current frames trims 20 frames from the back: 15 padding + 5 audio frames.
    // Raw frames 50 -> 30, padding 15 -> 0, delay 5 -> playable = 30 - 5 - 0 = 25
    EXPECT_EQ(200, state.trimCurrentFrames(30));
    EXPECT_EQ(25, state.currentFrames());
}

TEST(DspClipStateTest, MultiClipGaplessTransition) {
    DspClipState state;
    // Clip 1: 1000 frames total, delay 50, padding 50 -> 900 playable frames
    state.addClip();
    state.addChunk(10000, 1000);
    state.setLastMetadata(50, 50);
    EXPECT_EQ(900, state.currentFrames());
    EXPECT_FALSE(state.hasNext());

    // Consume 50 delay frames -> 900 playable frames still remain
    int64_t toConsume = 50;
    EXPECT_EQ(500, state.consumeCurrent(&toConsume));
    EXPECT_EQ(900, state.currentFrames());

    // Consume 450 playable frames -> 450 playable frames remain
    toConsume = 450;
    EXPECT_EQ(4500, state.consumeCurrent(&toConsume));
    EXPECT_EQ(450, state.currentFrames());

    // Clip 2 queued: 2000 frames total, delay 100, padding 100 -> 1800 playable frames
    EXPECT_TRUE(state.addClip());
    state.addChunk(20000, 2000);
    state.setLastMetadata(100, 100);
    EXPECT_TRUE(state.hasNext());

    // Current clip is still Clip 1 with 450 playable frames left
    EXPECT_EQ(450, state.currentFrames());

    // Consume remaining 450 playable frames in Clip 1 -> 0 playable frames left
    toConsume = 450;
    EXPECT_EQ(4500, state.consumeCurrent(&toConsume));
    EXPECT_EQ(0, state.currentFrames());

    // Remove Clip 1 at end of presentation: 50 padding frames (500 source units) discarded
    EXPECT_EQ(500, state.removeCurrent());
    EXPECT_FALSE(state.hasNext());

    // Now Clip 2 is active at the front with 1800 playable frames
    EXPECT_EQ(1800, state.currentFrames());

    // Consuming 100 delay frames on Clip 2 leaves 1800 playable frames
    toConsume = 100;
    EXPECT_EQ(1000, state.consumeCurrent(&toConsume));
    EXPECT_EQ(1800, state.currentFrames());

    // Consuming 800 playable frames leaves 1000 playable frames
    toConsume = 800;
    EXPECT_EQ(8000, state.consumeCurrent(&toConsume));
    EXPECT_EQ(1000, state.currentFrames());
}

TEST(DspClipStateTest, TrimWithPadding) {
    DspClipState state;
    state.addClip();
    state.addChunk(1000, 100);
    state.setLastMetadata(10, 20);
    // 100 raw frames, 10 delay, 20 padding -> 70 playable frames
    EXPECT_EQ(70, state.currentFrames());

    // Trim 10 frames from back: removes 10 padding frames.
    // Raw frames 100 -> 90, padding 20 -> 10, delay 10 -> playable = 90 - 10 - 10 = 70 playable
    // frames!
    EXPECT_EQ(100, state.trimCurrentFrames(90));
    EXPECT_EQ(70, state.currentFrames());

    // Trim another 20 frames from back: removes remaining 10 padding frames + 10 audio frames.
    // Raw frames 90 -> 70, padding 10 -> 0, delay 10 -> playable = 70 - 10 - 0 = 60 playable
    // frames!
    EXPECT_EQ(200, state.trimCurrentFrames(70));
    EXPECT_EQ(60, state.currentFrames());
}

TEST(DspClipStateTest, DynamicMetadataUpdateAfterPartialDelay) {
    DspClipState state;
    state.addClip();
    state.addChunk(1000, 100);
    state.setLastMetadata(30, 20);
    // 100 raw frames, 30 delay, 20 padding -> 50 playable frames
    EXPECT_EQ(50, state.currentFrames());

    // Consume 10 delay frames -> 50 playable frames still remain, delayFramesLeft = 20
    int64_t toConsume = 10;
    EXPECT_EQ(100, state.consumeCurrent(&toConsume));
    EXPECT_EQ(50, state.currentFrames());
    EXPECT_EQ(20, state.currentDelayFramesLeft());

    // Dynamic metadata update pushing the same delay=30, padding=20 -> should NOT reset
    // delayFramesLeft to 30
    state.setLastMetadata(30, 20);
    EXPECT_EQ(50, state.currentFrames());
    EXPECT_EQ(20, state.currentDelayFramesLeft());

    // Dynamic metadata update increasing total delay to 40 -> delayFramesLeft = 40 - 10 = 30
    // Playable frames = 90 (rawLeft) - 30 (delayLeft) - 20 (padding) = 40
    state.setLastMetadata(40, 20);
    EXPECT_EQ(40, state.currentFrames());
    EXPECT_EQ(30, state.currentDelayFramesLeft());
}

TEST(DspClipStateTest, MultiClipTrimming) {
    DspClipState state;
    // Clip 1: 100 frames
    state.addClip();
    state.addChunk(1000, 100);

    // Clip 2: 50 frames
    state.addClip();
    state.addChunk(500, 50);

    EXPECT_EQ("[100 frames (1000 srcCnt), 50 frames (500 srcCnt)]", state.log());

    // trimCurrentFrames(80) trims Clip 1 from 100 -> 80 frames
    EXPECT_EQ(200, state.trimCurrentFrames(80));
    EXPECT_EQ("[80 frames (800 srcCnt), 50 frames (500 srcCnt)]", state.log());

    // trimLastFrames(30) trims Clip 2 from 50 -> 30 frames
    EXPECT_EQ(200, state.trimLastFrames(30));
    EXPECT_EQ("[80 frames (800 srcCnt), 30 frames (300 srcCnt)]", state.log());
}

TEST(DspClipStateTest, TrimBelowRemainingDelay) {
    DspClipState state;
    state.addClip();
    state.addChunk(1000, 100);
    state.setLastMetadata(30, 20);
    // 100 raw frames, delayLeft=30, padding=20 -> 50 playable frames
    EXPECT_EQ(50, state.currentFrames());
    EXPECT_EQ(30, state.currentDelayFramesLeft());

    // Trim aggressively to 10 raw frames remaining (targetRemainingFrames < delayLeft)
    // Raw frames become 10, padding becomes 0, delayLeft clamped from 30 down to 10.
    EXPECT_EQ(900, state.trimCurrentFrames(10));
    EXPECT_EQ(0, state.currentFrames());
    EXPECT_EQ(10, state.currentDelayFramesLeft());
}

TEST(DspClipStateTest, ConsumeBelowRemainingPadding) {
    DspClipState state;
    state.addClip();
    state.addChunk(1000, 100);
    state.setLastMetadata(30, 20);
    // 100 raw frames, delayLeft=30, padding=20 -> 50 playable frames
    EXPECT_EQ(50, state.currentFrames());
    EXPECT_EQ(30, state.currentDelayFramesLeft());

    // Consume 90 raw frames (30 delay + 50 playable + 10 padding)
    // 10 raw frames remaining, which is less than initial padding 20.
    // paddingFrames should be clamped from 20 down to 10.
    int64_t toConsume = 90;
    EXPECT_EQ(900, state.consumeCurrent(&toConsume));
    EXPECT_EQ(0, state.currentFrames());
    EXPECT_EQ(0, state.currentDelayFramesLeft());
}
