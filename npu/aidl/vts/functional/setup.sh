#!/system/bin/sh
# Default stub setup.sh for NPU VTS
rm -rf /data/local/tmp/run-test-inference
if [ -f /apex/com.android.hardware.npu/bin/run-test-inference ]; then
    ln -sf /apex/com.android.hardware.npu/bin/run-test-inference /data/local/tmp/run-test-inference
fi
