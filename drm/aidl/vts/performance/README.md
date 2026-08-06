# Widevine DRM HAL Performance Benchmarks

This directory contains performance benchmark test tiers for measuring the performance of the Widevine DRM HAL. Details in [wv-drm-hal-bench](http://go/wv-drm-hal-bench).

## Benchmark Test Tiers

1. **Tier 1 (`drm_wv_hal_microbenchmark`)**: Pure microbenchmarks measuring warm path HAL API performance (Open/Close session, GetKeyRequest, ProvideKeyResponse, Decrypt). Requires locking CPU scaling governor to performance mode and locking CPU affinity (`taskset`).
2. **Tier 2 (`drm_wv_hal_local_benchmark`)**: End-to-end local benchmarks measuring cold start performance and real-world delayed video streaming playback simulation (30fps / 60fps across 480p SD, 720p HD, 1080p FHD, 4K UHD resolutions).

## Running the Benchmarks

### 1. Running via `atest` (Standard)

**Tier 1 Warm Path Microbenchmarks:**
```bash
atest drm_wv_hal_microbenchmark
```

**Tier 2 Cold Start & Delayed Streaming Local Benchmarks:**
```bash
atest drm_wv_hal_local_benchmark
```

#### Custom Google Benchmark Options
```bash
atest drm_wv_hal_local_benchmark -- --test-arg com.android.tradefed.testtype.GoogleBenchmarkTest:ld-library-path:"/data/local/tmp/64/lib BENCHMARK_REPETITIONS=10"
```

---

### 2. Running via Helper Script on Device

Use `run_benchmark.sh` to push prebuilt dependencies, configure Tier 1 CPU scaling/affinity (`/dev/cpuset/foreground/cpus`), and execute on device.

1. Build the benchmark targets:
   ```bash
   m drm_wv_hal_microbenchmark drm_wv_hal_local_benchmark
   ```
2. Execute the script:
   ```bash
   # Run all built benchmark tiers with CPU affinity for Tier 1 (e.g. Mid cores 4-7)
   ./run_benchmark.sh -c 4-7

   # Run only Tier 1 pinned to Little cores (0-3)
   ./run_benchmark.sh -c 0-3 drm_wv_hal_microbenchmark

   # Run Tier 2 benchmarks (affinity not required)
   ./run_benchmark.sh drm_wv_hal_local_benchmark
   ```

#### Script Options:
- `-c, --cpu_affinity, --cpu-affinity <cpulist>`: CPU core list (e.g. `4-7`, `0-3`, `0-5`). Sets `/dev/cpuset/foreground/cpus` and runs the benchmark process under `taskset -c <cpulist>`. Required for Tier 1.
- Pass-through Google Benchmark arguments (e.g. `--benchmark_filter=...`, `--benchmark_repetitions=...`).
- Automatic cleanup: Restores `/dev/cpuset/foreground/cpus` and CPU scaling governors (`schedutil`) upon script exit or interruption.

## Metrics & Statistics Reporting

- **Tier 1 (`drm_wv_hal_microbenchmark`)**: Warm path execution time per operation (ms) and total iterations.
- **Tier 2 (`drm_wv_hal_local_benchmark`)**: Reports per-repetition execution time (ms) and computed latency distribution counters:
  - `P50_us` (50th percentile / median latency in μs)
  - `P75_us` (75th percentile latency in μs)
  - `P95_us` (95th percentile latency in μs)
  - `P99_us` (99th percentile latency in μs)
  - `Min_us` & `Max_us` (Minimum and maximum latency in μs)
  - `Mean_us` (Mean latency in μs)
  - `Total_Iterations` (Total executed iterations)


