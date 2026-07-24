# Widevine DRM HAL Performance Benchmarks

This directory contains microbenchmarks for measuring the performance of the Widevine DRM HAL. Details in [wv-drm-hal-bench](http://go/wv-drm-hal-bench).

## Prerequisites

Ensure you have an Android device connected via `adb` and that your build environment is set up (`source build/envsetup.sh && lunch <target>`).

## Running the Benchmarks

You can execute the benchmarks using `atest` or directly on the device using ADB for more advanced testing configurations.

### 1. Running via `atest` (Standard)

The tests are divided into **Warm Path** and **Cold Start**, and compiled separately for **L1** (Hardware) and **L3** (Software) security levels.

**Warm Path Benchmarks:**
```bash
atest drm_wv_hal_benchmark_l1
atest drm_wv_hal_benchmark_l3
```

**Cold Start Benchmarks:**
(Requires the lazy widevine service installed on the device)
```bash
atest drm_wv_hal_cold_start_benchmark_l1
atest drm_wv_hal_cold_start_benchmark_l3
```

#### Running with Custom Settings (e.g., Repetitions)
You can configure Google Benchmark parameters (like `--benchmark_repetitions`) by passing environment variables (e.g. `BENCHMARK_REPETITIONS=10`) through the `ld-library-path` option:
```bash
atest drm_wv_hal_cold_start_benchmark_l3 -- --test-arg com.android.tradefed.testtype.GoogleBenchmarkTest:ld-library-path:"/data/local/tmp/64/lib BENCHMARK_REPETITIONS=10"
```

---

### 2. Running Directly on the Device

For custom setup or direct device testing, you can use `run_benchmark.sh` to push dependencies and execute the benchmark binaries on the device.

1. Build the benchmark you want:
   ```bash
   m drm_wv_hal_cold_start_benchmark_l3
   ```
2. Run the script to push dependencies and execute on the device:
   ```bash
   # Run a specific benchmark
   ./run_benchmark.sh drm_wv_hal_cold_start_benchmark_l3

   # Or run all built benchmarks
   ./run_benchmark.sh
   ```

