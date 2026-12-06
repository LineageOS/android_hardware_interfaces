/*
 * Copyright (C) 2025 The Android Open Source Project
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

#include <swoff/swoff_a2dp.h>
#include <swoff/swoff_lea.h>

namespace aidl::android::hardware::bluetooth::audio {

class LeAudioSwOffloadCallbacks : public swoff::LeAudioCallbacks {
  public:
    LeAudioSwOffloadCallbacks(swoff::SwoffDirection direction);
    void start() override;
    void stop() override;

  private:
    swoff::SwoffDirection direction_;
};

class LeAudioSwOffloadInstance {
  public:
    static std::shared_ptr<swoff::LeAudioStream> sw_offload_tx_streams_;
    static std::shared_ptr<swoff::LeAudioStream> sw_offload_rx_streams_;
    static std::atomic<bool> is_using_tx_swoffload_;
    static std::atomic<bool> is_using_rx_swoffload_;
    static std::atomic<bool> is_tx_swoff_stream_running_;
    static std::atomic<bool> is_rx_swoff_stream_running_;
    static void releaseSwOffload(SessionType session_type);
};

class A2dpSwOffloadCallbacks : public swoff::a2dp::A2dpAudio::Callbacks {
  public:
    A2dpSwOffloadCallbacks();
    void on_start() override;
    void on_stop() override;
};

class A2dpSwOffloadInstance {
  public:
    static std::shared_ptr<A2dpSwOffloadCallbacks> sw_offload_cbacks_;
    static std::atomic<bool> is_using_swoffload_;
    static std::atomic<bool> is_swoff_stream_running_;
    static void releaseSwOffload();
};

}  // namespace aidl::android::hardware::bluetooth::audio
