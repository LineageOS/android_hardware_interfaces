#!/bin/bash
# Script to setup dependencies and run benchmark tests on an Android device.

set -e

# Find the Android build top directory
if [ -n "$ANDROID_BUILD_TOP" ]; then
    ANDROID_TOP="$ANDROID_BUILD_TOP"
else
    # Fallback: traverse up from the script location to find the root
    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
    ANDROID_TOP="$(cd "$SCRIPT_DIR/../../../../../../" && pwd)"
fi

if [ ! -d "$ANDROID_TOP/test/vts/libvtswidevine" ]; then
    echo "Error: Cannot locate Android root or test/vts/libvtswidevine directory."
    echo "Please run this script from an initialized Android build environment (after source build/envsetup.sh && lunch)."
    exit 1
fi

# Determine host out binary locations
if [ -z "$ANDROID_PRODUCT_OUT" ]; then
    echo "Error: ANDROID_PRODUCT_OUT is not set. Please run 'lunch' first."
    exit 1
fi

# Detect device architecture (arm64 vs x86_64)
ARCH=$(adb shell getprop ro.product.cpu.abi | tr -d '\r\n')
echo "Detected device ABI: $ARCH"

case "$ARCH" in
    arm64*|aarch64*)
        LIB_DIR_64="arm64"
        LIB_DIR_32="arm"
        ;;
    x86_64*)
        LIB_DIR_64="x86_64"
        LIB_DIR_32="x86"
        ;;
    arm*|armeabi*)
        LIB_DIR_64="arm64"
        LIB_DIR_32="arm"
        ;;
    *)
        echo "Warning: Unsupported or unknown architecture: $ARCH. Defaulting to arm64/arm."
        LIB_DIR_64="arm64"
        LIB_DIR_32="arm"
        ;;
esac

# Parse arguments: CPU affinity, benchmark names, and benchmark flags
CPU_AFFINITY=""
BENCHMARK_NAMES=()
BENCHMARK_ARGS=()

while [[ $# -gt 0 ]]; do
    case "$1" in
        -c|--cpu_affinity|--cpu-affinity)
            CPU_AFFINITY="$2"
            shift 2
            ;;
        -c=*|--cpu_affinity=*|--cpu-affinity=*)
            CPU_AFFINITY="${1#*=}"
            shift 1
            ;;
        -*)
            BENCHMARK_ARGS+=("$1")
            shift 1
            ;;
        *)
            BENCHMARK_NAMES+=("$1")
            shift 1
            ;;
    esac
done

# If cpu affinity was not provided via arguments, prompt user if interactive
if [ -z "$CPU_AFFINITY" ] && [ -t 0 ]; then
    read -r -p "Enter CPU mask for cpu affinity (e.g. 4-6, or press enter to skip): " CPU_AFFINITY
fi

if [ ${#BENCHMARK_NAMES[@]} -eq 0 ]; then
    BENCHMARK_NAMES=(
        "drm_wv_hal_microbenchmark"
        "drm_wv_hal_local_benchmark"
    )
fi

echo "Checking built benchmark binaries..."
BUILT_BINARIES=()
for name in "${BENCHMARK_NAMES[@]}"; do
    FOUND=false
    for DIR in "benchmarktest64" "benchmarktest" "benchmarktest32"; do
        BINARY_PATH="$ANDROID_PRODUCT_OUT/data/$DIR/$name/$name"
        if [ -f "$BINARY_PATH" ]; then
            BUILT_BINARIES+=("$name")
            FOUND=true
            break
        fi
    done
    if [ "$FOUND" = false ]; then
        echo "Warning: $name not found, skipping..."
    fi
done

if [ ${#BUILT_BINARIES[@]} -eq 0 ]; then
    echo "No built benchmark binaries found in $ANDROID_PRODUCT_OUT."
    echo "Please build them first using, for example:"
    echo "  m ${BENCHMARK_NAMES[*]}"
    exit 1
fi

echo "Found built benchmarks: ${BUILT_BINARIES[*]}"

# Root the device
echo "Rooting device..."
adb root
adb wait-for-device

# Save original cpuset for cleanup
ORIG_CPUSET=""
if [ -n "$CPU_AFFINITY" ]; then
    ORIG_CPUSET=$(adb shell cat /dev/cpuset/foreground/cpus 2>/dev/null | tr -d '\r\n')
    echo "Current /dev/cpuset/foreground/cpus: $ORIG_CPUSET"
    echo "Setting /dev/cpuset/foreground/cpus to $CPU_AFFINITY..."
    adb shell "echo '$CPU_AFFINITY' > /dev/cpuset/foreground/cpus"
fi

# Cleanup handler on exit or interruption
cleanup() {
    echo ""
    echo "Restoring device state..."
    if [ -n "$ORIG_CPUSET" ]; then
        echo "Restoring /dev/cpuset/foreground/cpus to $ORIG_CPUSET..."
        adb shell "echo '$ORIG_CPUSET' > /dev/cpuset/foreground/cpus" 2>/dev/null || true
    fi
    adb shell "for cpu in /sys/devices/system/cpu/cpu[0-9]*; do echo schedutil > \$cpu/cpufreq/scaling_governor 2>/dev/null || true; done; if [ -f /vendor/bin/perf_mode.sh ]; then /vendor/bin/perf_mode.sh stop; fi" 2>/dev/null || true
}
trap cleanup EXIT INT TERM

# Push widevine mock libraries
echo "Pushing Widevine VTS libraries..."
adb shell mkdir -p /data/local/tmp/64/lib
adb shell mkdir -p /data/local/tmp/32/lib

if [ -f "$ANDROID_TOP/test/vts/libvtswidevine/$LIB_DIR_64/libvtswidevine64.so" ]; then
    adb push "$ANDROID_TOP/test/vts/libvtswidevine/$LIB_DIR_64/libvtswidevine64.so" /data/local/tmp/64/lib/libvtswidevine.so
fi
if [ -f "$ANDROID_TOP/test/vts/libvtswidevine/$LIB_DIR_32/libvtswidevine32.so" ]; then
    adb push "$ANDROID_TOP/test/vts/libvtswidevine/$LIB_DIR_32/libvtswidevine32.so" /data/local/tmp/32/lib/libvtswidevine.so
fi

# Push built benchmark executables
for name in "${BUILT_BINARIES[@]}"; do
    for DIR in "benchmarktest64" "benchmarktest" "benchmarktest32"; do
        BINARY_PATH="$ANDROID_PRODUCT_OUT/data/$DIR/$name/$name"
        if [ -f "$BINARY_PATH" ]; then
            echo "Pushing $name..."
            adb push "$BINARY_PATH" "/data/local/tmp/$name"
            adb shell chmod 755 "/data/local/tmp/$name"
            break
        fi
    done
done

TASKSET_CMD=""
if [ -n "$CPU_AFFINITY" ]; then
    TASKSET_CMD="taskset -c $CPU_AFFINITY "
fi

echo ""
echo "Setup complete! Running benchmarks..."
for name in "${BUILT_BINARIES[@]}"; do
    echo "=================================================="
    echo "Running $name ${BENCHMARK_ARGS[*]}..."
    echo "=================================================="
    if [ "$name" = "drm_wv_hal_microbenchmark" ]; then
        adb shell "if [ -f /vendor/bin/perf_mode.sh ]; then /vendor/bin/perf_mode.sh start; fi; for cpu in /sys/devices/system/cpu/cpu[0-9]*; do echo performance > \$cpu/cpufreq/scaling_governor 2>/dev/null || true; done"
        adb shell "LD_LIBRARY_PATH=/data/local/tmp/64/lib:/data/local/tmp/32/lib ${TASKSET_CMD}/data/local/tmp/$name ${BENCHMARK_ARGS[*]}"
        adb shell "for cpu in /sys/devices/system/cpu/cpu[0-9]*; do echo schedutil > \$cpu/cpufreq/scaling_governor 2>/dev/null || true; done; if [ -f /vendor/bin/perf_mode.sh ]; then /vendor/bin/perf_mode.sh stop; fi"
    else
        adb shell "LD_LIBRARY_PATH=/data/local/tmp/64/lib:/data/local/tmp/32/lib ${TASKSET_CMD}/data/local/tmp/$name ${BENCHMARK_ARGS[*]}"
    fi
done

