# Bluetooth Channel Sounding Ranging Algorithm

This directory contains a standalone static library (`libbluetooth_ranging_algorithm`) providing Channel Sounding (CS) distance estimation and signal processing algorithms for Bluetooth 6.0.

## Key Features
* **Distance Estimation Algorithms**:
  * High-resolution **MUSIC** (Multiple Signal Classification) with spatial smoothing and forward-backward averaging.
  * **Zero-Padded IFFT (ZP-IFFT)** channel impulse response estimation.
* **Doppler Compensation**: Single-subevent and fragmented multi-subevent Doppler shift estimation and phase correction.
* **Multi-Antenna Paths**: Supports BT 6.0 tone antenna path permutations (1 to 4 antenna paths).
* **AIDL Support**: Compatible with both AIDL V1 (`ChannelSoudingRawData`) and AIDL V2 (`ChannelSoundingProcedureData`) formats.
* **Dynamic Tuning**: Runtime algorithm selection and threshold configuration via Android system properties (`persist.bluetooth.cs.*`).

## Authors & Credits
* **Original Algorithm & Implementation**: Chin-Wei Hsu (<chinweihsu@google.com>)
