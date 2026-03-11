/*
 * Copyright (C) 2022 The Android Open Source Project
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
package com.android.tests.usbgadget.v2.libusb;

import com.sun.jna.Library;
import com.sun.jna.Pointer;
import com.sun.jna.ptr.PointerByReference;

/** JNA adapter for <a href="https://libusb.info">libusb</a>. */
public interface IUsbNative extends Library {
    /**
     * Initialize libusb, must be called before calling any other function.
     *
     * @param context output location for context pointer
     * @return 0 on success, or an error code
     */
    int libusb_init(PointerByReference context);

    /**
     * Deinitialize libusb.
     *
     * @param ctx context to deinitialize
     */
    void libusb_exit(Pointer ctx);

    /**
     * Increment the reference count of a device.
     *
     * @param dev device
     * @return the same device
     */
    Pointer libusb_ref_device(Pointer dev);

    /**
     * Decrement the reference count of a device.
     *
     * @param dev device
     */
    void libusb_unref_device(Pointer dev);

    /**
     * Returns a list of USB devices currently attached to the system.
     *
     * @param ctx context to operate on
     * @param list output location for a list of devices
     * @return number of devices, or an error code
     */
    int libusb_get_device_list(Pointer ctx, PointerByReference list);

    /**
     * Get the USB device descriptor for a given device.
     *
     * @param dev device
     * @param desc output location for the descriptor data
     * @return 0 on success, or an error code
     */
    int libusb_get_device_descriptor(Pointer dev, DeviceDescriptor[] desc);

    /**
     * Get a USB configuration descriptor based on its index.
     *
     * @param dev device
     * @param config_index config index
     * @param config a USB configuration descriptor pointer
     * @return 0 on success, or an error code
     */
    int libusb_get_config_descriptor(Pointer dev, int config_index, PointerByReference config);

    /**
     * Free a configuration descriptor obtained from `libusb_get_config_descriptor`.
     *
     * @param config the configuration descriptor to free
     */
    void libusb_free_config_descriptor(Pointer config);

    /**
     * Free a list of devices previously discovered by libusb_get_device_list().
     *
     * @param list the list to free
     * @param unref_devices 1 to unref the devices in the list, 0 to not unref them
     */
    void libusb_free_device_list(Pointer list, int unref_devices);

    /**
     * Open a device and obtain a device handle.
     *
     * @param dev device
     * @param handle output location for the device handle pointer
     * @return 0 on success, or an error code
     */
    int libusb_open(Pointer dev, PointerByReference handle);

    /**
     * Close a device handle.
     *
     * @param handle device handle to close
     */
    void libusb_close(Pointer handle);

    /**
     * Claim an interface on a given device handle.
     *
     * @param handle device handle
     * @param interface_number interface number to claim
     * @return 0 on success, or an error code
     */
    int libusb_claim_interface(Pointer handle, int interface_number);

    /**
     * Release an interface previously claimed with libusb_claim_interface().
     *
     * @param handle device handle
     * @param interface_number interface number to release
     * @return 0 on success, or an error code
     */
    int libusb_release_interface(Pointer handle, int interface_number);

    /**
     * Perform a USB bulk transfer.
     *
     * @param handle device handle
     * @param endpoint endpoint address
     * @param data data buffer (ByteBuffer)
     * @param length length of data
     * @param actual_length output location for the number of bytes actually transferred
     * @param timeout timeout in milliseconds
     * @return 0 on success, or an error code
     */
    int libusb_bulk_transfer(Pointer handle, byte endpoint, java.nio.ByteBuffer data, int length,
            int[] actual_length, int timeout);
}
