/*
 * Copyright 2026 The Android Open Source Project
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

#include <android/trace.h>
#include <android_native_app_glue.h>
#include <unistd.h>

#include <chrono>
#include <cmath>

#include "vulkan_renderer.h"

struct AppState {
    VulkanRenderer renderer;
    bool canRender = false;
};

enum class Mode {
    CPU_HIGH_USAGE_MAIN_THREAD,
    GPU_HIGH_USAGE,
    IDLE,
    N_MODES,
};

constexpr Mode& operator++(Mode& s) {
    s = static_cast<Mode>(static_cast<int>(s) + 1);
    if (s == Mode::N_MODES) {
        s = Mode::CPU_HIGH_USAGE_MAIN_THREAD;
    }
    return s;
}

// A function designed to waste CPU cycles without being optimized away.
void burnCpu(int iterations, const char* name) {
    int32_t cookie =
            std::chrono::high_resolution_clock::now().time_since_epoch().count() % 1000000000;
    ATrace_beginAsyncSection(name, cookie);
    volatile double result = 0.0;  // 'volatile' prevents the compiler from skipping this.
    for (int i = 0; i < iterations; ++i) {
        // Heavy floating point math (expensive).
        result += std::sin(i) * std::cos(i) + std::sqrt(i + 1.0);
    }
    ATrace_endAsyncSection(name, cookie);
}

static void onAppCmd(struct android_app* app, int32_t cmd) {
    auto* appState = (AppState*)app->userData;
    switch (cmd) {
        case APP_CMD_START:
            [[fallthrough]];
        case APP_CMD_INIT_WINDOW:
            if (app->window != nullptr) {
                appState->renderer.reset(app->window, app->activity->assetManager);
                if (!appState->renderer.initialized) {
                    appState->renderer.init();
                }
                appState->canRender = true;
            }
            break;
        case APP_CMD_TERM_WINDOW:
            appState->canRender = false;
            break;
        case APP_CMD_DESTROY:
            appState->renderer.cleanup();
            break;
        default:
            break;
    }
}

void android_main(struct android_app* app) {
    AppState appState{};

    app->userData = &appState;
    app->onAppCmd = onAppCmd;

    Mode mode = Mode::CPU_HIGH_USAGE_MAIN_THREAD;
    int32_t topLevelAtraceId = 0;
    int framesPerMode = 5;

    int ident;
    int events;
    android_poll_source* source;
    while ((ident = ALooper_pollOnce(appState.canRender ? 0 : -1, nullptr, &events,
                                     (void**)&source)) >= 0) {
        if (source != nullptr) {
            source->process(app, source);
        }
    }

    // Calibration.
    ATrace_beginAsyncSection("CALIBRATION", topLevelAtraceId);

    int cpuWorkItemSize = 1;
    int trianglesCount = 1;
    // Warm up the CPU.
    cpuWorkItemSize = 1;
    while (true) {
        auto start = std::chrono::high_resolution_clock::now();
        burnCpu(cpuWorkItemSize, "CPU_work_item_calibration");
        auto end = std::chrono::high_resolution_clock::now();
        if (end - start >= std::chrono::seconds(2)) {
            break;
        }
        cpuWorkItemSize *= 2;
    }
    // Calibrate work item size.
    cpuWorkItemSize = 1;
    while (true) {
        auto start = std::chrono::high_resolution_clock::now();
        burnCpu(cpuWorkItemSize, "CPU_work_item_calibration");
        auto end = std::chrono::high_resolution_clock::now();
        if (end - start >= std::chrono::milliseconds(16)) {
            break;
        }
        cpuWorkItemSize *= 2;
    }

    // Warm up the GPU.
    trianglesCount = 1;
    while (true) {
        auto start = std::chrono::high_resolution_clock::now();
        appState.renderer.render(trianglesCount);
        auto end = std::chrono::high_resolution_clock::now();
        if (end - start >= std::chrono::seconds(2)) {
            break;
        }
        trianglesCount *= 2;
    }
    // Calibrate triangle count.
    trianglesCount = 1;
    while (true) {
        auto start = std::chrono::high_resolution_clock::now();
        appState.renderer.render(trianglesCount);
        auto end = std::chrono::high_resolution_clock::now();
        if (end - start >= std::chrono::milliseconds(16)) {
            break;
        }
        trianglesCount *= 2;
    }
    ATrace_endAsyncSection("CALIBRATION", topLevelAtraceId);

    // Main loop.
    int currentFrame = 0;

    while (true) {
        while ((ident = ALooper_pollOnce(appState.canRender ? 0 : -1, nullptr, &events,
                                         (void**)&source)) >= 0) {
            if (source != nullptr) {
                source->process(app, source);
            }
        }

        if (currentFrame == 0 && static_cast<int>(mode) == 0) {
            ATrace_beginAsyncSection("PERFORMANCE_SCENARIO_RUN", topLevelAtraceId);
        }

        switch (mode) {
            case Mode::CPU_HIGH_USAGE_MAIN_THREAD:
                burnCpu(cpuWorkItemSize, "CPU_work_item_MT");
                break;
            case Mode::GPU_HIGH_USAGE:
                appState.renderer.render(trianglesCount);
                break;
            case Mode::IDLE:
                usleep(20000);  // 20ms
                break;
            case Mode::N_MODES:
                break;  // Shouldn't happen
        }

        if (currentFrame == framesPerMode - 1 &&
            static_cast<int>(mode) == static_cast<int>(Mode::N_MODES) - 1) {
            ATrace_endAsyncSection("PERFORMANCE_SCENARIO_RUN", topLevelAtraceId);
            topLevelAtraceId++;
        }
        currentFrame++;
        if (currentFrame == framesPerMode) {
            ++mode;
            currentFrame = 0;
        }
    }
}