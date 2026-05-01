# Widevine DRM HAL Performance Benchmarks

This directory contains microbenchmarks for measuring the performance of the Widevine DRM HAL. Details in [wv-drm-hal-bench](http://go/wv-drm-hal-bench).

## Prerequisites

Ensure you have an Android device connected via `adb` and that your build environment is set up (`source build/envsetup.sh && lunch <target>`).

## Running the Benchmarks

You can execute the benchmarks directly using `atest`. The tests are divided into **Warm Path** and **Cold Start**, and compiled separately for **L1** (Hardware) and **L3** (Software) security levels.

### Warm Path Benchmarks
```bash
atest drm_wv_hal_benchmark_l1
atest drm_wv_hal_benchmark_l3
```

### Cold Start Benchmarks

Cold start benchmarks require lazy widevine service installed on device.
```bash
atest drm_wv_hal_cold_start_benchmark_l1
atest drm_wv_hal_cold_start_benchmark_l3
```
