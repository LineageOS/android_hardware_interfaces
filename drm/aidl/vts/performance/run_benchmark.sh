#!/bin/bash
# Script to setup dependencies and run benchmark tests on an Android device.

set -e

# Find the Android build top directory
if [ -n "$ANDROID_BUILD_TOP" ]; then
    ANDROID_TOP="$ANDROID_BUILD_TOP"
else
    # Fallback: traverse up from the script location to find the root
    SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
    # The script is in hardware/interfaces/drm/aidl/vts/performance
    # Go up 6 directories to reach android root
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
    arm64-v8a)
        LIB_DIR_64="arm64"
        LIB_DIR_32="arm"
        ;;
    x86_64)
        LIB_DIR_64="x86_64"
        LIB_DIR_32="x86"
        ;;
    *)
        echo "Warning: Unsupported or unknown architecture: $ARCH. Defaulting to arm64/arm."
        LIB_DIR_64="arm64"
        LIB_DIR_32="arm"
        ;;
esac

# Parse arguments: separate benchmark names from benchmark flags (e.g. --benchmark_repetitions=10)
BENCHMARK_NAMES=()
BENCHMARK_ARGS=()
for arg in "$@"; do
    if [[ "$arg" == -* ]]; then
        BENCHMARK_ARGS+=("$arg")
    else
        BENCHMARK_NAMES+=("$arg")
    fi
done

if [ ${#BENCHMARK_NAMES[@]} -eq 0 ]; then
    BENCHMARK_NAMES=(
        "drm_wv_hal_benchmark"
        "drm_wv_hal_cold_benchmark"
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

# Push widevine mock libraries
echo "Pushing Widevine VTS libraries..."
adb shell mkdir -p /data/local/tmp/64/lib
adb shell mkdir -p /data/local/tmp/32/lib

adb push "$ANDROID_TOP/test/vts/libvtswidevine/$LIB_DIR_64/libvtswidevine64.so" /data/local/tmp/64/lib/libvtswidevine.so
adb push "$ANDROID_TOP/test/vts/libvtswidevine/$LIB_DIR_32/libvtswidevine32.so" /data/local/tmp/32/lib/libvtswidevine.so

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

echo ""
echo "Setup complete! Running benchmarks..."
for name in "${BUILT_BINARIES[@]}"; do
    echo "=================================================="
    echo "Running $name ${BENCHMARK_ARGS[*]}..."
    echo "=================================================="
    adb shell "LD_LIBRARY_PATH=/data/local/tmp/64/lib:/data/local/tmp/32/lib /data/local/tmp/$name ${BENCHMARK_ARGS[*]}"
done

