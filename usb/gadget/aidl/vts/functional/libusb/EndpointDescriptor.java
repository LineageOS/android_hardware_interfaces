/*
 * Copyright (C) 2026 The Android Open Source Project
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

import com.google.common.collect.ImmutableList;
import com.sun.jna.Pointer;
import com.sun.jna.Structure;
import java.util.List;

public class EndpointDescriptor extends Structure {
    public static class ByReference extends EndpointDescriptor implements Structure.ByReference {}

    public EndpointDescriptor() {}

    public EndpointDescriptor(Pointer p) {
        super(p);
        read();
    }

    public EndpointDescriptor[] toArray(int size) {
        return (EndpointDescriptor[]) super.toArray(size);
    }

    @Override
    protected List<String> getFieldOrder() {
        return ImmutableList.of("bLength", "bDescriptorType", "bEndpointAddress", "bmAttributes",
                "wMaxPacketSize", "bInterval", "bRefresh", "bSynchAddress", "extra",
                "extra_length");
    }

    public byte bLength;
    public byte bDescriptorType;
    public byte bEndpointAddress;
    public byte bmAttributes;
    public short wMaxPacketSize;
    public byte bInterval;
    public byte bRefresh;
    public byte bSynchAddress;
    public Pointer extra;
    public int extra_length;
}
