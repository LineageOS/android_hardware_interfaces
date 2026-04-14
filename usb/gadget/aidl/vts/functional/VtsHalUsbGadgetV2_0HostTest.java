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

package com.android.tests.usbgadget;

import android.hardware.usb.flags.Flags;
import android.platform.test.annotations.RequiresDevice;
import android.platform.test.annotations.RequiresFlagsEnabled;
import android.platform.test.flag.junit.CheckFlagsRule;
import android.platform.test.flag.junit.host.HostFlagsValueProvider;
import com.android.compatibility.common.util.VsrTest;
import com.android.tests.usbgadget.v2.libusb.ConfigDescriptor;
import com.android.tests.usbgadget.v2.libusb.DeviceDescriptor;
import com.android.tests.usbgadget.v2.libusb.EndpointDescriptor;
import com.android.tests.usbgadget.v2.libusb.IUsbNative;
import com.android.tests.usbgadget.v2.libusb.Interface;
import com.android.tests.usbgadget.v2.libusb.InterfaceDescriptor;
import com.android.tradefed.device.DeviceNotAvailableException;
import com.android.tradefed.device.ITestDevice;
import com.android.tradefed.invoker.TestInformation;
import com.android.tradefed.log.LogUtil.CLog;
import com.android.tradefed.testtype.DeviceJUnit4ClassRunner;
import com.android.tradefed.testtype.junit4.AfterClassWithInfo;
import com.android.tradefed.testtype.junit4.BaseHostJUnit4Test;
import com.android.tradefed.testtype.junit4.BeforeClassWithInfo;
import com.android.tradefed.util.RunInterruptedException;
import com.android.tradefed.util.RunUtil;
import com.google.common.base.Strings;
import com.sun.jna.Native;
import com.sun.jna.Pointer;
import com.sun.jna.ptr.PointerByReference;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.List;
import org.junit.After;
import org.junit.Assert;
import org.junit.Assume;
import org.junit.Before;
import org.junit.Rule;
import org.junit.Test;
import org.junit.runner.RunWith;

/** A host-side test for USB Gadget HAL */
@RunWith(DeviceJUnit4ClassRunner.class)
public final class VtsHalUsbGadgetV2_0HostTest extends BaseHostJUnit4Test {

    @Rule
    public final CheckFlagsRule mCheckFlagsRule =
            HostFlagsValueProvider.createCheckFlagsRule(this::getDevice);

    public static final String TAG = VtsHalUsbGadgetV2_0HostTest.class.getSimpleName();
    private static final String HAL_SERVICE = "android.hardware.usb.gadget.IUsbGadget/default";
    private static final String FEATURE_AUTOMOTIVE = "android.hardware.type.automotive";
    private static final String FEATURE_WATCH = "android.hardware.type.watch";
    private static final String FEATURE_USB_ACCESSORY = "android.hardware.usb.accessory";
    private static final String FEATURE_LEANBACK = "android.software.leanback";
    private static final long CONN_TIMEOUT = 10000;
    private static final int UNKNOWN_SPEED = -1;
    // Vendor-specific class (0xFF), subclass (0xFF), and protocol (0x00)
    private static final int CTRL_INTERFACE_CLASS = 0xFF;
    private static final int CTRL_INTERFACE_SUBCLASS = 0xFF;
    private static final int CTRL_INTERFACE_PROTOCOL = 0xFF;
    private static final String DEVICE_UAOA_ENABLED_PROPERTY = "ro.usb.userspace.aoa.enabled";

    private static boolean mHasService;
    private IUsbNative mUsb;
    private Pointer mContext;

    private ITestDevice mDevice;
    private boolean mReconnected = false;

    @Before
    public void setUp() throws Exception {
        mDevice = getDevice();
        if (mHasService) {
            mUsb = (IUsbNative) Native.loadLibrary("usb-1.0", IUsbNative.class);
            PointerByReference context = new PointerByReference();
            int res = mUsb.libusb_init(context);
            Assert.assertEquals("libusb_init failed", 0, res);
            mContext = context.getValue();
        }
    }

    @BeforeClassWithInfo
    public static void beforeClassWithDevice(TestInformation testInfo) throws Exception {
        String serviceFound =
                testInfo.getDevice()
                        .executeShellCommand(String.format("dumpsys -l | grep \"%s\"", HAL_SERVICE))
                        .trim();
        mHasService = !Strings.isNullOrEmpty(serviceFound) && serviceFound.contains(HAL_SERVICE);
    }

    @AfterClassWithInfo
    public static void afterClassWithDevice(TestInformation testInfo) throws Exception {
        if (mHasService && testInfo.getDevice() != null) {
            Thread waiter = new Thread(() -> {
                try {
                    testInfo.getDevice().waitForDeviceNotAvailable(CONN_TIMEOUT);
                    RunUtil.getDefault().sleep(300);
                    testInfo.getDevice().waitForDeviceAvailable(CONN_TIMEOUT);
                } catch (Exception e) {
                    CLog.w("Waiter thread encountered an exception: " + e.getMessage());
                }
            });
            waiter.start();

            RunUtil.getDefault().sleep(100);
            // Reset the USB gadget to default state; leaving it in MTP mode causes the
            // device to brick when TradeFed stops the framework for the next test module.
            testInfo.getDevice().executeShellCommand("svc usb resetUsbGadget");

            waiter.join(CONN_TIMEOUT);
            testInfo.getDevice().waitForDeviceAvailable(CONN_TIMEOUT);
            CLog.i("USB gadget teardown complete. Device is ready for the next test module.");
        }
    }

    @After
    public void tearDown() {
        if (mContext != null) {
            mUsb.libusb_exit(mContext);
            mContext = null;
        }
    }

    private void assumeGadgetModeSupported() throws Exception {
        Assume.assumeTrue(
                String.format("The device doesn't have service %s", HAL_SERVICE), mHasService);
    }

    private void assumeNotFormFactor(String feature, String formFactorName) throws Exception {
        Assume.assumeFalse("Skip test: support is not required for " + formFactorName,
                mDevice.hasFeature(feature));
    }

    private void assumeNotWatch() throws Exception {
        assumeNotFormFactor(FEATURE_WATCH, "watches");
    }

    private void assumeNotAutomotive() throws Exception {
        assumeNotFormFactor(FEATURE_AUTOMOTIVE, "automotive");
    }

    private void assumeNotTv() throws Exception {
        assumeNotFormFactor(FEATURE_LEANBACK, "tv");
    }

    private void assumeVendorApiLevelAtLeast(long vsrLevel) throws Exception {
        long vendorApiLevel = mDevice.getIntProperty("ro.vendor.api_level", 0);

        Assume.assumeTrue("Skip on devices with vendor API level " + vendorApiLevel + " less than "
                        + vsrLevel,
                vendorApiLevel >= vsrLevel);
    }

    private boolean checkProtocol(int usbClass, int usbSubClass, int usbProtocol) {
        PointerByReference list = new PointerByReference();
        int count = mUsb.libusb_get_device_list(mContext, list);
        if (count < 0) {
            return false;
        }
        Pointer[] devices = list.getValue().getPointerArray(0, count);
        try {
            for (Pointer device : devices) {
                DeviceDescriptor[] devDescriptors = new DeviceDescriptor[1];
                mUsb.libusb_get_device_descriptor(device, devDescriptors);
                for (int j = 0; j < devDescriptors[0].bNumConfigurations; j++) {
                    PointerByReference configRef = new PointerByReference();
                    int success = mUsb.libusb_get_config_descriptor(device, j, configRef);
                    if (success != 0) {
                        continue;
                    }
                    Pointer configPtr = configRef.getValue();
                    try {
                        ConfigDescriptor config = new ConfigDescriptor(configPtr);
                        List<Interface> interfaces =
                                Arrays.asList(config.interfaces.toArray(config.bNumInterfaces));
                        for (Interface interface_ : interfaces) {
                            List<InterfaceDescriptor> descriptors = Arrays.asList(
                                    interface_.altsetting.toArray(interface_.num_altsetting));
                            for (InterfaceDescriptor d : descriptors) {
                                if (Byte.toUnsignedInt(d.bInterfaceClass) == usbClass
                                        && Byte.toUnsignedInt(d.bInterfaceSubClass) == usbSubClass
                                        && Byte.toUnsignedInt(d.bInterfaceProtocol)
                                                == usbProtocol) {
                                    return true;
                                }
                            }
                        }
                    } finally {
                        mUsb.libusb_free_config_descriptor(configPtr);
                    }
                }
            }
        } finally {
            mUsb.libusb_free_device_list(list.getValue(), 1);
        }
        return false;
    }

    /** Check for ADB */
    @RequiresDevice
    @Test
    @VsrTest(requirements = {"VSR-5.4-033"})
    public void testAndroidUSB() throws Exception {
        assumeGadgetModeSupported();
        Assert.assertTrue("ADB not present", checkProtocol(255, 66, 1));
    }

    /**
     * Check for MTP.
     *
     * <p>Enables mtp and checks the host to see if mtp interface is present. MTP:
     * https://en.wikipedia.org/wiki/Media_Transfer_Protocol.
     */
    @RequiresDevice
    @Test
    public void testMtp() throws Exception {
        assumeGadgetModeSupported();
        assumeNotWatch();
        assumeNotTv();
        getDevice().executeShellCommand("svc usb setFunctions mtp true");
        RunUtil.getDefault().sleep(CONN_TIMEOUT);
        Assert.assertTrue("MTP not present",
                checkProtocol(USB_CLASS_PTP, USB_SUBCLASS_MTP, USB_PROTOCOL_MTP));
    }

    private static final int MTP_CONTAINER_COMMAND = 1;
    private static final int MTP_CONTAINER_DATA = 2;
    private static final int MTP_CONTAINER_RESPONSE = 3;
    private static final int MTP_OPERATION_GET_DEVICE_INFO = 0x1001;
    private static final int MTP_OPERATION_OPEN_SESSION = 0x1002;
    private static final int MTP_OPERATION_GET_STORAGE_IDS = 0x1004;
    private static final int MTP_RESPONSE_OK = 0x2001;
    private static final int MTP_HEADER_SIZE = 12;
    private static final int MTP_BUFFER_SIZE = 1024;
    private static final int MTP_TRANSFER_TIMEOUT_MS = 1000;
    private static final int MTP_MAX_CONTAINER_SIZE = 1024 * 1024;
    private static final int MTP_TRANSACTION_ID = 1;
    private static final int MTP_PARAMETER_SIZE = 4;

    // USB Constants
    private static final int USB_ENDPOINT_DIR_MASK = 0x80;
    private static final int USB_ENDPOINT_XFERTYPE_MASK = 0x03;
    private static final int USB_ENDPOINT_XFER_BULK = 2;
    private static final int USB_CLASS_PTP = 6;
    private static final int USB_SUBCLASS_MTP = 1;
    private static final int USB_PROTOCOL_MTP = 1;
    private static final int USB_CLASS_VENDOR_SPEC = 255;
    private static final int USB_SUBCLASS_VENDOR_SPEC = 255;
    private static final int USB_PROTOCOL_VENDOR_SPEC = 0;

    private void sendMtpCommand(Pointer handle, byte endpoint, short operation, int transactionId) {
        sendMtpCommand(handle, endpoint, operation, transactionId, new int[0]);
    }

    private void sendMtpCommand(
            Pointer handle, byte endpoint, short operation, int transactionId, int... parameters) {
        int packetSize = MTP_HEADER_SIZE + (parameters.length * MTP_PARAMETER_SIZE);

        ByteBuffer request = ByteBuffer.allocateDirect(packetSize);
        request.order(ByteOrder.LITTLE_ENDIAN);
        request.putInt(packetSize);
        request.putShort((short) MTP_CONTAINER_COMMAND);
        request.putShort(operation);
        request.putInt(transactionId);

        for (int param : parameters) {
            request.putInt(param);
        }
        request.rewind();

        int[] actualLength = new int[1];
        int res = mUsb.libusb_bulk_transfer(
                handle, endpoint, request, packetSize, actualLength, MTP_TRANSFER_TIMEOUT_MS);
        Assert.assertEquals("Bulk transfer (out) failed", 0, res);
        Assert.assertEquals("Incomplete bulk transfer (out)", packetSize, actualLength[0]);
    }

    private static class MtpResponse {
        short type;
        short code;
        byte[] payload;
        ByteBuffer leftover;
    }

    private MtpResponse readMtpContainer(Pointer handle, byte endpoint, ByteBuffer remainingData) {
        ByteBuffer buffer;
        if (remainingData != null && remainingData.remaining() >= MTP_HEADER_SIZE) {
            buffer = remainingData;
        } else {
            ByteBuffer responseBuf = ByteBuffer.allocateDirect(MTP_BUFFER_SIZE);
            responseBuf.order(ByteOrder.LITTLE_ENDIAN);
            if (remainingData != null) {
                responseBuf.put(remainingData);
            }

            int[] actualLength = new int[1];
            int res = mUsb.libusb_bulk_transfer(handle, endpoint, responseBuf.slice(),
                    responseBuf.remaining(), actualLength, MTP_TRANSFER_TIMEOUT_MS);
            Assert.assertEquals("Bulk transfer (in) failed", 0, res);
            responseBuf.limit(responseBuf.position() + actualLength[0]);
            responseBuf.rewind();

            Assert.assertTrue("MTP response too short", responseBuf.remaining() >= MTP_HEADER_SIZE);
            buffer = responseBuf;
        }

        int length = buffer.getInt();
        short type = buffer.getShort();
        short code = buffer.getShort();
        buffer.getInt(); // Skip transaction ID

        Assert.assertTrue("Invalid MTP container length: " + length,
                length >= MTP_HEADER_SIZE && length <= MTP_MAX_CONTAINER_SIZE);

        MtpResponse response = new MtpResponse();
        response.type = type;
        response.code = code;

        int payloadLength = length - MTP_HEADER_SIZE;
        response.payload = new byte[payloadLength];

        int bytesToCopy = Math.min(payloadLength, buffer.remaining());
        buffer.get(response.payload, 0, bytesToCopy);

        int totalPayloadRead = bytesToCopy;
        while (totalPayloadRead < payloadLength) {
            int remaining = payloadLength - totalPayloadRead;
            ByteBuffer tempBuf = ByteBuffer.allocateDirect(Math.min(remaining, MTP_BUFFER_SIZE));
            int[] actualLength = new int[1];
            int res = mUsb.libusb_bulk_transfer(handle, endpoint, tempBuf, tempBuf.remaining(),
                    actualLength, MTP_TRANSFER_TIMEOUT_MS);
            Assert.assertEquals("Bulk transfer (in) data phase failed", 0, res);
            Assert.assertTrue("Bulk transfer (in) data phase read 0 bytes", actualLength[0] > 0);
            tempBuf.get(response.payload, totalPayloadRead, actualLength[0]);
            totalPayloadRead += actualLength[0];
        }

        if (buffer.hasRemaining()) {
            response.leftover = buffer.slice();
            response.leftover.order(ByteOrder.LITTLE_ENDIAN);
        }

        return response;
    }

    private static class MtpDeviceInfo {
        Pointer device;
        byte bulkInAddr;
        byte bulkOutAddr;
        int interfaceNum;
    }

    private MtpDeviceInfo findMtpDevice() {
        PointerByReference list = new PointerByReference();
        int count = mUsb.libusb_get_device_list(mContext, list);
        if (count < 0) {
            return null;
        }
        Pointer[] devices = list.getValue().getPointerArray(0, count);
        try {
            for (Pointer device : devices) {
                DeviceDescriptor[] devDescriptors = new DeviceDescriptor[1];
                mUsb.libusb_get_device_descriptor(device, devDescriptors);
                for (int j = 0; j < devDescriptors[0].bNumConfigurations; j++) {
                    PointerByReference configRef = new PointerByReference();
                    int resConfig = mUsb.libusb_get_config_descriptor(device, j, configRef);
                    if (resConfig != 0) {
                        continue;
                    }
                    Pointer configPtr = configRef.getValue();
                    try {
                        ConfigDescriptor config = new ConfigDescriptor(configPtr);
                        List<Interface> interfaces =
                                Arrays.asList(config.interfaces.toArray(config.bNumInterfaces));
                        for (Interface interface_ : interfaces) {
                            List<InterfaceDescriptor> descriptors = Arrays.asList(
                                    interface_.altsetting.toArray(interface_.num_altsetting));
                            for (InterfaceDescriptor d : descriptors) {
                                if ((Byte.toUnsignedInt(d.bInterfaceClass) == USB_CLASS_PTP
                                            && Byte.toUnsignedInt(d.bInterfaceSubClass)
                                                    == USB_SUBCLASS_MTP
                                            && Byte.toUnsignedInt(d.bInterfaceProtocol)
                                                    == USB_PROTOCOL_MTP)
                                        || (Byte.toUnsignedInt(d.bInterfaceClass)
                                                        == USB_CLASS_VENDOR_SPEC
                                                && Byte.toUnsignedInt(d.bInterfaceSubClass)
                                                        == USB_SUBCLASS_VENDOR_SPEC
                                                && Byte.toUnsignedInt(d.bInterfaceProtocol)
                                                        == USB_PROTOCOL_VENDOR_SPEC)) {
                                    MtpDeviceInfo info = new MtpDeviceInfo();
                                    info.device = device;
                                    info.interfaceNum = Byte.toUnsignedInt(d.bInterfaceNumber);
                                    EndpointDescriptor[] endpoints =
                                            new EndpointDescriptor(d.endpoint)
                                                    .toArray(Byte.toUnsignedInt(d.bNumEndpoints));
                                    for (EndpointDescriptor ep : endpoints) {
                                        if ((ep.bmAttributes & USB_ENDPOINT_XFERTYPE_MASK)
                                                == USB_ENDPOINT_XFER_BULK) {
                                            if ((ep.bEndpointAddress & USB_ENDPOINT_DIR_MASK)
                                                    != 0) {
                                                info.bulkInAddr = ep.bEndpointAddress;
                                            } else {
                                                info.bulkOutAddr = ep.bEndpointAddress;
                                            }
                                        }
                                    }
                                    if (info.bulkInAddr != 0 && info.bulkOutAddr != 0) {
                                        mUsb.libusb_ref_device(device);
                                        return info;
                                    }
                                }
                            }
                        }
                    } finally {
                        mUsb.libusb_free_config_descriptor(configPtr);
                    }
                }
            }
        } finally {
            mUsb.libusb_free_device_list(list.getValue(), 1);
        }
        return null;
    }

    /**
     * Check for MTP functional connectivity.
     *
     * <p>Enables mtp and sends a GetDeviceInfo request to verify protocol parsing.
     */
    @RequiresDevice
    @Test
    public void testMtpFunctional() throws Exception {
        assumeGadgetModeSupported();
        assumeNotWatch();
        assumeNotTv();
        getDevice().executeShellCommand("svc usb setFunctions mtp true");
        RunUtil.getDefault().sleep(CONN_TIMEOUT);

        MtpDeviceInfo info = findMtpDevice();
        Assert.assertNotNull("MTP device not found", info);

        try {
            PointerByReference handleRef = new PointerByReference();
            int res = mUsb.libusb_open(info.device, handleRef);
            Assert.assertEquals("Failed to open libusb device", 0, res);

            Pointer handle = handleRef.getValue();
            try {
                boolean interfaceClaimed = false;
                try {
                    res = mUsb.libusb_claim_interface(handle, info.interfaceNum);
                    Assert.assertEquals("Failed to claim MTP interface", 0, res);
                    interfaceClaimed = true;

                    int transactionId = MTP_TRANSACTION_ID;
                    // MTP GetDeviceInfo Request
                    sendMtpCommand(handle, info.bulkOutAddr, (short) MTP_OPERATION_GET_DEVICE_INFO,
                            transactionId);

                    // MTP Response (Data phase follows for GetDeviceInfo)
                    MtpResponse dataResponse = readMtpContainer(handle, info.bulkInAddr, null);
                    if (dataResponse.type == MTP_CONTAINER_DATA) {
                        Assert.assertEquals("Unexpected MTP data code",
                                (short) MTP_OPERATION_GET_DEVICE_INFO, dataResponse.code);

                        MtpResponse finalResponse =
                                readMtpContainer(handle, info.bulkInAddr, dataResponse.leftover);
                        Assert.assertEquals("Unexpected MTP container type",
                                (short) MTP_CONTAINER_RESPONSE, finalResponse.type);
                        Assert.assertEquals(
                                "MTP response not OK", (short) MTP_RESPONSE_OK, finalResponse.code);
                    } else {
                        Assert.assertEquals("Unexpected MTP container type",
                                (short) MTP_CONTAINER_RESPONSE, dataResponse.type);
                        Assert.assertEquals(
                                "MTP response not OK", (short) MTP_RESPONSE_OK, dataResponse.code);
                    }

                    // MTP OpenSession Request
                    sendMtpCommand(handle, info.bulkOutAddr, (short) MTP_OPERATION_OPEN_SESSION,
                            ++transactionId, 1 /* session id */);
                    MtpResponse openSessionResponse =
                            readMtpContainer(handle, info.bulkInAddr, null);
                    Assert.assertEquals("MTP OpenSession response not OK", (short) MTP_RESPONSE_OK,
                            openSessionResponse.code);

                    // MTP GetStorageIDs Request
                    sendMtpCommand(handle, info.bulkOutAddr, (short) MTP_OPERATION_GET_STORAGE_IDS,
                            ++transactionId);

                    MtpResponse storageIdsData = readMtpContainer(handle, info.bulkInAddr, null);
                    Assert.assertEquals("Expected DATA phase for GetStorageIDs",
                            (short) MTP_CONTAINER_DATA, storageIdsData.type);
                    Assert.assertEquals("Unexpected MTP data code for GetStorageIDs",
                            (short) MTP_OPERATION_GET_STORAGE_IDS, storageIdsData.code);

                    // Verify that the payload contains at least 1 storage ID
                    // The payload starts at byte 12 (MTP header size).
                    // The first 4 bytes of payload are the number of array elements (uint32).
                    Assert.assertNotNull(
                            "GetStorageIDs data payload is null", storageIdsData.payload);
                    Assert.assertTrue("GetStorageIDs data payload too small",
                            storageIdsData.payload.length >= 4);
                    int numStorages = ByteBuffer.wrap(storageIdsData.payload)
                                              .order(ByteOrder.LITTLE_ENDIAN)
                                              .getInt();
                    Assert.assertTrue("No MTP storages found on device. count=" + numStorages,
                            numStorages > 0);

                    MtpResponse storageIdsResponse =
                            readMtpContainer(handle, info.bulkInAddr, storageIdsData.leftover);
                    Assert.assertEquals("Unexpected MTP container type",
                            (short) MTP_CONTAINER_RESPONSE, storageIdsResponse.type);
                    Assert.assertEquals("MTP response not OK", (short) MTP_RESPONSE_OK,
                            storageIdsResponse.code);
                } finally {
                    if (interfaceClaimed) {
                        mUsb.libusb_release_interface(handle, info.interfaceNum);
                    }
                }
            } finally {
                mUsb.libusb_close(handle);
            }
        } finally {
            mUsb.libusb_unref_device(info.device);
        }
    }

    /**
     * Check for PTP.
     *
     * <p>Enables ptp and checks the host to see if ptp interface is present. PTP:
     * https://en.wikipedia.org/wiki/Picture_Transfer_Protocol.
     */
    @RequiresDevice
    @Test
    public void testPtp() throws Exception {
        assumeGadgetModeSupported();
        assumeNotWatch();
        assumeNotTv();
        getDevice().executeShellCommand("svc usb setFunctions ptp true");
        RunUtil.getDefault().sleep(CONN_TIMEOUT);
        Assert.assertTrue("PTP not present", checkProtocol(6, 1, 1));
    }

    /**
     * Check for MIDI.
     *
     * <p>Enables midi and checks the host to see if midi interface is present. MIDI:
     * https://en.wikipedia.org/wiki/MIDI.
     */
    @RequiresDevice
    @Test
    public void testMIDI() throws Exception {
        assumeGadgetModeSupported();
        assumeNotWatch();
        assumeNotAutomotive();
        assumeNotTv();
        getDevice().executeShellCommand("svc usb setFunctions midi true");
        RunUtil.getDefault().sleep(CONN_TIMEOUT);
        Assert.assertTrue("MIDI not present", checkProtocol(1, 3, 0));
    }

    /**
     * Check for NCM.
     *
     * <p>Enable ncm and check the host to see if ncm interface is present.
     * For NCM interface definition, you can find more information on
     * https://www.usb.org/.
     */
    @RequiresDevice
    @Test
    @VsrTest(requirements = {"VSR-5.4-032"})
    public void testAndroidNcm() throws Exception {
        assumeGadgetModeSupported();
        assumeNotWatch();
        assumeNotTv();
        Assert.assertNotNull("Target device does not exist", mDevice);

        String deviceSerialNumber = mDevice.getSerialNumber();

        CLog.i("testAndroidNcm on device [%s]", deviceSerialNumber);

        mDevice.executeShellCommand("svc usb setFunctions ncm");
        RunUtil.getDefault().sleep(CONN_TIMEOUT);
        Assert.assertTrue("NCM not present", checkProtocol(2, 13, 0));
    }

    /**
     * Check for Accessory.
     */
    @RequiresDevice
    @Test
    @VsrTest(requirements = {"VSR-5.4-031"})
    public void testAccessory() throws Exception {
        assumeGadgetModeSupported();
        // This requirement is only mandatory for devices launching with VSR level 202604 or higher.
        // Older devices are checked and a warning logged if failing, but the test is then skipped.
        try {
            Assert.assertTrue("VSR-5.4-031: Devices with a UDC must support FEATURE_USB_ACCESSORY",
                    mDevice.hasFeature(FEATURE_USB_ACCESSORY));
        } catch (AssertionError e) {
            CLog.w("Assertion failed for VSR-5.4-031. This requirement is mandatory from vendor "
                    + "API level 202604.");
            assumeVendorApiLevelAtLeast(202604);
            throw e;
        }
    }

    /**
     * Check for USB connection speed.
     *
     * <p>Gets the command result from USB Gadget Hal v1.2. If success,
     * it will get the USB speed except unknown.
     */
    @RequiresDevice
    @Test
    public void testGetUsbSpeed() throws Exception {
        assumeGadgetModeSupported();

        Assert.assertNotNull("Target device does not exist", mDevice);

        String deviceSerialNumber = mDevice.getSerialNumber();

        CLog.i("testGetUsbSpeed on device [%s]", deviceSerialNumber);

        String output = mDevice.executeShellCommand("svc usb getUsbSpeed");
        int unused = Integer.parseInt(output.trim());
    }

    /**
     * Check for USB resetUsbGadget function.
     *
     * <p>This command will reset USB Gadget.
     */
    @RequiresDevice
    @Test
    public void testResetUsbGadget() throws Exception {
        assumeGadgetModeSupported();

        Assert.assertNotNull("Target device does not exist", mDevice);

        String deviceSerialNumber = mDevice.getSerialNumber();

        CLog.i("testResetUsbGadget on device [%s]", deviceSerialNumber);

        new Thread(new Runnable() {
            public void run() {
                try {
                    mDevice.waitForDeviceNotAvailable(CONN_TIMEOUT);
                    RunUtil.getDefault().sleep(300);
                    mDevice.waitForDeviceAvailable(CONN_TIMEOUT);
                    mReconnected = true;
                } catch (DeviceNotAvailableException dnae) {
                    CLog.e("Device is not available");
                } catch (RunInterruptedException ie) {
                    CLog.w("Thread.sleep interrupted");
                }
            }
        }).start();

        RunUtil.getDefault().sleep(100);
        String cmd = "svc usb resetUsbGadget";
        CLog.i("Invoke shell command [" + cmd + "]");
        long startTime = System.currentTimeMillis();
        mDevice.executeShellCommand("svc usb resetUsbGadget");
        while (!mReconnected && System.currentTimeMillis() - startTime < CONN_TIMEOUT) {
            RunUtil.getDefault().sleep(100);
        }

        Assert.assertTrue("usb not reconnect", mReconnected);
    }

    /**
     * Check for USB UDC state update via SysFS.
     */
    @RequiresDevice
    @Test
    @VsrTest(requirements = {"VSR-5.4-028"})
    public void testUdcStateSysfs() throws Exception {
        assumeGadgetModeSupported();
        // This requirement is only mandatory for devices launching with VSR level 202604 or higher.
        // Older devices are checked and a warning logged if failing, but the test is then skipped.
        try {
            String controller = mDevice.getProperty("sys.usb.controller");
            String statePath = "/sys/class/udc/" + controller + "/state";
            Assert.assertTrue(
                    "VSR-5.4-028: " + statePath + " must exist", mDevice.doesFileExist(statePath));

            String lsZ = mDevice.executeShellCommand("ls -Z " + statePath).trim();
            Assert.assertTrue(
                    "VSR-5.4-028: " + statePath + " must have sysfs_udc label, got: " + lsZ,
                    lsZ.contains("u:object_r:sysfs_udc:s0"));
        } catch (AssertionError e) {
            CLog.w("Assertion failed for VSR-5.4-028. This requirement is mandatory from vendor "
                    + "API level 202604.");
            assumeVendorApiLevelAtLeast(202604);
            throw e;
        }
    }

    /**
    * Check for CTRL interface.
    *
    * <p>Checks the host to see if the CTRL interface is present.
    * It is assumed that the CTRL function is enabled when userspace AOA is enabled.
    * The class, subclass, and protocol values used here are typical for vendor-specific
    * functions.
    */
    @RequiresDevice
    @Test
    @RequiresFlagsEnabled(Flags.FLAG_ENABLE_AOA_USERSPACE_IMPLEMENTATION)
    public void testCtrlInterface() throws Exception {
        assumeGadgetModeSupported();
        Assume.assumeTrue("Userspace AOA not enabled on device",
                mDevice.getBooleanProperty(DEVICE_UAOA_ENABLED_PROPERTY, false));

       Assert.assertTrue(
               "CTRL interface not present",
               checkProtocol(CTRL_INTERFACE_CLASS, CTRL_INTERFACE_SUBCLASS,
                       CTRL_INTERFACE_PROTOCOL));
   }
}
