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

package android.hardware.tv.mediaquality;

/**
 * Defines the specific capabilities supported by the system's display pipeline,
 * encompassing both SoC-level processing and physical panel features.
 */
@VintfStability
@Backing(type="int")
enum DisplayPipelineFeature {
    /**
     * Physical display panel periodically and subtly shifts the entire image
     * output by a few pixels to prevent image retention. Typically used on OLED
     * panels to mitigate screen burn-in for static UI elements.
     */
    PIXEL_SHIFT,

    /**
     * Physical display panel interleaves its drive lines to double the refresh
     * rate (e.g. 60Hz to 120Hz) for smoother motion during gaming or media playback,
     * typically at the cost of halving the vertical resolution.
     */
    DUAL_LINE_GATE,

    /**
     * Physical display panel compensates for off-axis viewing angles by correcting
     * color shift and contrast degradation when viewed from the side.
     */
    VIEWING_ANGLE_COMPENSATION,

    /**
     * System-on-Chip (SoC) bypasses post-processing pipelines (such as noise reduction,
     * MEMC, and scaling) to feed frames directly to the display controller to minimize
     * input latency. Typically used in gaming modes.
     */
    DIRECT_DRIVE_MODE,

    /**
     * System-on-Chip (SoC) utilizes motion estimation and motion compensation (MEMC)
     * or other frame interpolation technologies to synthesize additional frames, boosting
     * the frame rate of incoming media for smoother rendering.
     */
    SUPER_FRAME,
}
