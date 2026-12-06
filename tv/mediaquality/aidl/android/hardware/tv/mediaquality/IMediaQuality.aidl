/*
 * Copyright (C) 2024 The Android Open Source Project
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

import android.hardware.tv.mediaquality.AmbientBacklightSettings;
import android.hardware.tv.mediaquality.DisplayPipelineFeature;
import android.hardware.tv.mediaquality.DolbyAudioProcessing;
import android.hardware.tv.mediaquality.DolbyAudioProcessingCapabilities;
import android.hardware.tv.mediaquality.DtsVirtualX;
import android.hardware.tv.mediaquality.DtsVirtualXCapabilities;
import android.hardware.tv.mediaquality.EqualizerCapabilities;
import android.hardware.tv.mediaquality.EqualizerDetail;
import android.hardware.tv.mediaquality.IMediaQualityCallback;
import android.hardware.tv.mediaquality.IPictureProfileAdjustmentListener;
import android.hardware.tv.mediaquality.IPictureProfileChangedListener;
import android.hardware.tv.mediaquality.ISoundProfileAdjustmentListener;
import android.hardware.tv.mediaquality.ISoundProfileChangedListener;
import android.hardware.tv.mediaquality.PanelTechnologyType;
import android.hardware.tv.mediaquality.ParamCapability;
import android.hardware.tv.mediaquality.ParameterName;
import android.hardware.tv.mediaquality.PictureParameters;
import android.hardware.tv.mediaquality.PictureProfile;
import android.hardware.tv.mediaquality.SoundParameters;
import android.hardware.tv.mediaquality.SoundProfile;
import android.hardware.tv.mediaquality.VendorParamCapability;
import android.hardware.tv.mediaquality.VendorParameterIdentifier;

/**
 * Interface for the media quality service
 */
@VintfStability
interface IMediaQuality {
    /**
     * Sets a callback for events.
     *
     * @param callback Callback object to pass events.
     */
    void setAmbientBacklightCallback(in IMediaQualityCallback callback);

    /**
     * Sets the ambient backlight detector settings.
     *
     * @param settings Ambient backlight detector settings.
     */
    void setAmbientBacklightDetector(in AmbientBacklightSettings settings);

    /**
     * Sets the ambient backlight detection enabled or disabled. The ambient backlight is the
     * projection of light against the wall driven by the current content playing. Enable will
     * detects the Ambient backlight metadata and ambient control app can control the related
     * device as configured before.
     *
     * @param enabled True to enable the ambient backlight detection, false to disable.
     *
     * @return Status::ok on success
     *         UNSUPPORTED_OPERATION if this functionality is unsupported.
     */
    void setAmbientBacklightDetectionEnabled(in boolean enabled);

    /**
     * Gets the ambient backlight detection enabled status. The ambient backlight is enabled by
     * calling setAmbientBacklightDetectionEnabled(in boolean enabled). True to enable the
     * ambient light detection and False to disable the ambient backlight detection.
     *
     * @return True if the ambient backlight detection is enabled, false otherwise.
     */
    boolean getAmbientBacklightDetectionEnabled();

    /**
     * Check if auto picture quality feature is supported on the current TV device.
     *
     * @return true when the device supports the auto picture quality, false when the device does
     * not supports the auto picture quality.
     */
    boolean isAutoPqSupported();

    /**
     * Get the current state of auto picture quality.
     *
     * @return true when auto picture quality is enabled, false when auto picture quality is
     * disabled.
     */
    boolean getAutoPqEnabled();

    /**
     * Set the auto picture quality enable/disable. Auto picture quality is to adjust the Picture
     * parameters depends on the current content playing.
     *
     * @param enable True to enable, false to disable.
     *
     * @return Status::ok on success
     *         UNSUPPORTED_OPERATION if this functionality is unsupported.
     */
    void setAutoPqEnabled(boolean enable);

    /**
     * Check if auto super resolution feature is supported on the current TV device.
     *
     * @return true when the device supports the super resolution feature, false when the device
     * does not support super resolution.
     */
    boolean isAutoSrSupported();

    /**
     * Get the current state of auto super resolution.
     *
     * @return true when auto super resolution is enabled, false when auto super resolution is
     * disabled.
     */
    boolean getAutoSrEnabled();

    /**
     * Set the auto super resolution enable/disable. Auto super resolution is to analyze the
     * lower resolution image and invent the missing pixel to make the image looks sharper.
     *
     * @param enable True to enable, false to disable.
     *
     * @return Status::ok on success
     *         UNSUPPORTED_OPERATION if this functionality is unsupported.
     */
    void setAutoSrEnabled(boolean enable);

    /**
     * Check if auto sound/audio quality feature is supported on the current TV device.
     *
     * @return true when the device supports the auto sound/audio quality, false when
     * the device does not supports the auto sound/audio quality.
     */
    boolean isAutoAqSupported();

    /**
     * Get the current state of auto sound/audio quality.
     *
     * @return true when auto sound/audio quality is enabled, false when auto sound/audio
     * quality is disabled.
     */
    boolean getAutoAqEnabled();

    /**
     * Set the auto sound/audio quality enable/disable. Auto sound/audio quality is to
     * adjust the sound parameters depends on the current content playing.
     *
     * @param enable True to enable, false to disable.
     *
     * @return Status::ok on success
     *         UNSUPPORTED_OPERATION if this functionality is unsupported.
     */
    void setAutoAqEnabled(boolean enable);

    /**
     * Get picture profile changed listener.
     *
     * @return the IPictureProfileChangedListener.
     */
    IPictureProfileChangedListener getPictureProfileListener();

    /**
     * Sets the listener for picture adjustment from the HAL.
     *
     * When the same client registers this listener multiple times, only the most recent
     * registration will be active. The previous listener will be overwritten.
     *
     * When different client registers this listener, it will overwrite the previous registered
     * client. Only one listener can be active.
     *
     * @param IPictureProfileAdjustmentListener listener object to pass picture profile, profile
     *        id and hardware capability.
     */
    void setPictureProfileAdjustmentListener(IPictureProfileAdjustmentListener listener);

    /**
     * Send the default picture parameters to the vendor code or HAL to apply the picture
     * parameters.
     *
     * @param pictureParameters PictureParameters with pre-defined parameters and vendor defined
     * parameters.
     */
    void sendDefaultPictureParameters(in PictureParameters pictureParameters);

    /**
     * Get sound profile changed listener.
     *
     * @return the ISoundProfileChangedListener.
     */
    ISoundProfileChangedListener getSoundProfileListener();

    /**
     * Sets the listener for sound adjustment from the HAL.
     *
     * When the same client registers this listener multiple times, only the most recent
     * registration will be active. The previous listener will be overwritten.
     *
     * When different client registers this listener, it will overwrite the previous registered
     * client. Only one listener can be active.
     *
     * @param ISoundProfileAdjustmentListener listener object to pass sound profile, profile id
     *        and hardware capability.
     */
    void setSoundProfileAdjustmentListener(ISoundProfileAdjustmentListener listener);

    /**
     * Send the default sound parameters to the vendor code or HAL to apply the sound parameters.
     *
     * @param soundParameters SoundParameters with pre-defined parameters and vendor defined
     * parameters.
     */
    void sendDefaultSoundParameters(in SoundParameters soundParameters);

    /**
     * Gets capability information of the given parameters.
     */
    void getParamCaps(in ParameterName[] paramNames, out ParamCapability[] caps);

    /**
     * Gets vendor capability information of the given parameters.
     */
    void getVendorParamCaps(in VendorParameterIdentifier[] names, out VendorParamCapability[] caps);

    /**
     * Sets the mute color for the device.
     *
     * @param color The color is specified as a 32-bit ARGB integer.
     *              For example, 0xFFFF0000 for opaque red.
     */
    void setMutedColor(int color);

    /**
     * Enables or disables the color mute feature.
     *
     * @param enable True to enable, false to disable.
     *
     * @return Status::ok on success
     *         Throw UNSUPPORTED_OPERATION if this functionality is unsupport by the hardware.
     */
    void setColorMuteEnabled(boolean enable);

    /**
     * Gets the static equalizer capabilities of this device.
     * The framework should call this once when it start.
     */
    EqualizerCapabilities getEqualizerCapabilities();

    /**
     * Gets the current equalizer settings.
     */
    EqualizerDetail getEqualizerSettings();

    /**
     * Sets the desired equalizer settings.
     * The framework must ensure the bands provided in the `detail` object
     * match the frequencies reported by `getEqualizerCapabilities`. If they do not match, an
     * error will be returned.
     *
     * @return Status::ok on success
     *         BAD_VALUE if the bands in `detail` do not match the capabilities.
     */
    void setEqualizerSettings(in EqualizerDetail detail);

    /**
     * Checks if a specific display panel technology is supported.
     *
     * @param panelTechnology The panel technology type to check.
     * @return true if the technology is supported, false otherwise.
     */
    boolean isDisplayTechnologySupported(in PanelTechnologyType panelTechnology);

    /**
     * Sends the default picture profile and its ID to the HAL.
     *
     * @param pictureProfile The default picture profile settings.
     * @param defaultPictureProfileId The ID for the default picture profile.
     */
    void sendDefaultPictureProfile(in PictureProfile pictureProfile);

    /**
     * Sends the default sound profile and its ID to the HAL.
     *
     * @param soundProfile The default sound profile settings.
     * @param defaultSoundProfileId The ID for the default sound profile.
     */
    void sendDefaultSoundProfile(in SoundProfile soundProfile);

    /**
     * Gets the Dolby Audio Processing capabilities of this device.
     * The framework should call this once when it start.
     */
    DolbyAudioProcessingCapabilities getDolbyAudioProcessingCapabilities();

    /**
     * Gets the current Dolby Audio Processing settings.
     */
    DolbyAudioProcessing getDolbyAudioProcessingSettings();

    /**
     * Sets the desired Dolby Audio Processing settings.
     * The framework must ensure the settings provided in the `settings` object
     * match the capabilities reported by `getDolbyAudioProcessingCapabilities`.
     * @throws EX_UNSUPPORTED_OPERATION if the provided settings are not supported
     *         by the device's capabilities.
     */
    void setDolbyAudioProcessingSettings(in DolbyAudioProcessing settings);

    /**
     * Gets the DTS Virtual:X capabilities of this device.
     * The framework should call this once when it start.
     */
    DtsVirtualXCapabilities getDtsVirtualXCapabilities();

    /**
     * Gets the current DTS Virtual:X settings.
     */
    DtsVirtualX getDtsVirtualXSettings();

    /**
     * Sets the desired DTS Virtual:X settings.
     * The framework must ensure the settings provided in the `settings` object
     * match the capabilities reported by `getDtsVirtualXCapabilities`.
     *
     * @throws EX_UNSUPPORTED_OPERATION if the provided settings are not supported
     *              by the device's capabilities.
     */
    void setDtsVirtualXSettings(in DtsVirtualX settings);

    /**
     * Controls the hardware-level mute state of the entire display panel.
     *
     * <p>When panel mute is enabled, the display output is completely driven to black
     * at the hardware/SoC level.
     *
     * <p>The suppression includes the following layers:
     * <ul>
     *     <li>On-Screen Display (OSD)</li>
     *     <li>System UI and navigation elements</li>
     *     <li>Subtitles and application interfaces</li>
     * </ul>
     *
     * <p><b>Typical Use Cases:</b>
     * <ul>
     *     <li><b>Audio-only playback modes:</b> Used for scenarios such as listening to music
     *     with the screen off to save power.</li>
     *     <li><b>Deep hardware-level transitions:</b> Used during complex display pipeline changes
     *     where the entire UI needs to be suppressed to prevent visual artifacts.</li>
     * </ul>
     *
     * <p><b>Important Operational Behavior:</b>
     * <ul>
     *     <li>This is strictly a visual suppression mechanism and does not affect,
     *     interrupt, or suspend system audio routing or playback.</li>
     *     <li>It is the responsibility of the caller to ensure that {@code setPanelMute(false)}
     *     is called to restore standard display output once the transition is complete.</li>
     * </ul>
     *
     * @param mute {@code true} to force the entire panel and OSD to black,
     * {@code false} to restore standard display output.
     * @return {@code true} if the panel mute state was successfully updated,
     * {@code false} otherwise (e.g. during transitions).
     */
    boolean setPanelMute(boolean mute);

    /**
     * Retrieves the current mute state of the display panel.
     *
     * <p>This indicates whether the physical screen output (including both video
     * and OSD layers) is currently being suppressed at the hardware/SoC level.
     *
     * @return {@code true} if the entire panel is currently blanked,
     *         {@code false} if the display is actively rendering content.
     * @see #setPanelMute(boolean)
     */
    boolean isPanelMuted();

    /**
     * Checks if a specific feature within the display pipeline is supported.
     *
     * @param feature The pipeline feature to check.
     * @return true if the feature is supported by the hardware, false otherwise.
     */
    boolean isDisplayPipelineFeatureSupported(in DisplayPipelineFeature feature);
}
