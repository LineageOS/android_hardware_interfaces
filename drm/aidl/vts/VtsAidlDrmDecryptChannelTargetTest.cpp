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

#define LOG_TAG "VtsAidlDrmDecryptChannelTargetTest"

#include <aidl/Gtest.h>
#include <aidl/Vintf.h>
#include <aidl/android/hardware/drm/BnDecrypt.h>
#include <aidl/android/hardware/drm/BnDecryptFactory.h>
#include <aidl/android/hardware/drm/DecryptArgs.h>
#include <aidl/android/hardware/drm/DestinationBuffer.h>
#include <aidl/android/hardware/drm/IDecrypt.h>
#include <aidl/android/hardware/drm/IDecryptFactory.h>
#include <aidl/android/hardware/drm/Mode.h>
#include <aidl/android/hardware/drm/OpenDecryptChannelArgs.h>
#include <aidl/android/hardware/drm/SharedBuffer.h>
#include <aidl/android/hardware/drm/Status.h>
#include <aidl/android/hardware/drm/SubSample.h>
#include <android/binder_auto_utils.h>
#include <android/binder_ibinder.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <gtest/gtest.h>
#include <log/log.h>
#include <sys/mman.h>
#include <unistd.h>

// Inline shared memory helper to prevent linking against libandroid.
// Note: Linking libandroid in unfrozen V3 test targets causes Soong multi-version symbol
// collisions because libandroid transitively pulls in android.hardware.drm-V2-ndk via libmediandk.
static inline int ASharedMemory_create(const char* name, size_t size) {
    int fd = memfd_create(name, MFD_CLOEXEC);
    if (fd < 0) return fd;
    if (ftruncate(fd, size) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

#include <memory>
#include <string>
#include <vector>

using aidl::android::hardware::drm::DecryptArgs;
using aidl::android::hardware::drm::DestinationBuffer;
using aidl::android::hardware::drm::IDecrypt;
using aidl::android::hardware::drm::IDecryptFactory;
using aidl::android::hardware::drm::Mode;
using aidl::android::hardware::drm::OpenDecryptChannelArgs;
using aidl::android::hardware::drm::SharedBuffer;
using aidl::android::hardware::drm::Status;
using aidl::android::hardware::drm::SubSample;

class ScopedSession {
 public:
  explicit ScopedSession(std::shared_ptr<IDecryptFactory> factory) : mFactory(factory) {
    if (mFactory && mFactory->initialize().isOk()) {
      if (mFactory->openSession(&mSessionId).isOk()) {
        mValid = true;
      }
    }
  }
  ~ScopedSession() {
    if (mValid && mFactory) {
      mFactory->closeSession(mSessionId);
      mFactory->terminate();
    }
  }
  bool isOk() const { return mValid; }
  const std::vector<uint8_t>& id() const { return mSessionId; }

 private:
  std::shared_ptr<IDecryptFactory> mFactory;
  std::vector<uint8_t> mSessionId;
  bool mValid = false;
};

class DrmDecryptChannelAidlTest : public testing::TestWithParam<std::string> {
 public:
  void SetUp() override {
    const std::string instance = GetParam();
    factory = IDecryptFactory::fromBinder(
        ::ndk::SpAIBinder(AServiceManager_waitForService(instance.c_str())));
    if (factory == nullptr) {
      GTEST_SKIP() << "Service not installed or declared on device under test: "
                   << instance;
    }
  }

  void TearDown() override {}

  std::shared_ptr<IDecryptFactory> factory;
};

TEST_P(DrmDecryptChannelAidlTest, InitializeAndTerminate) {
  ASSERT_TRUE(factory->initialize().isOk());
  ASSERT_TRUE(factory->terminate().isOk());
}

TEST_P(DrmDecryptChannelAidlTest, OpenAndCloseSession) {
  ASSERT_TRUE(factory->initialize().isOk());
  std::vector<uint8_t> session;
  ASSERT_TRUE(factory->openSession(&session).isOk());
  EXPECT_FALSE(session.empty());
  ASSERT_TRUE(factory->closeSession(session).isOk());
  ASSERT_TRUE(factory->terminate().isOk());
}

TEST_P(DrmDecryptChannelAidlTest, OpenMultipleSessions) {
  ASSERT_TRUE(factory->initialize().isOk());
  std::vector<uint8_t> session1, session2;
  ASSERT_TRUE(factory->openSession(&session1).isOk());
  ASSERT_TRUE(factory->openSession(&session2).isOk());
  EXPECT_NE(session1, session2);
  ASSERT_TRUE(factory->closeSession(session1).isOk());
  ASSERT_TRUE(factory->closeSession(session2).isOk());
  ASSERT_TRUE(factory->terminate().isOk());
}

TEST_P(DrmDecryptChannelAidlTest, CloseInvalidSession) {
  ASSERT_TRUE(factory->initialize().isOk());
  std::vector<uint8_t> invalidSession = {0xDE, 0xAD, 0xBE, 0xEF};
  auto status = factory->closeSession(invalidSession);
  EXPECT_FALSE(status.isOk());
  ASSERT_TRUE(factory->terminate().isOk());
}

TEST_P(DrmDecryptChannelAidlTest, GetDecryptChannelValidSession) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ndk::ScopedAStatus status = factory->getDecryptChannel(args, &decryptChannel);
  EXPECT_TRUE(status.isOk())
      << "getDecryptChannel failed: " << status.getDescription();
  EXPECT_NE(nullptr, decryptChannel);
}

TEST_P(DrmDecryptChannelAidlTest, GetDecryptChannelInvalidSession) {
  ASSERT_TRUE(factory->initialize().isOk());
  std::vector<uint8_t> invalidSession = {0xDE, 0xAD, 0xBE, 0xEF};

  OpenDecryptChannelArgs args;
  args.sessionId = invalidSession;
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ndk::ScopedAStatus status = factory->getDecryptChannel(args, &decryptChannel);
  EXPECT_FALSE(status.isOk());
  EXPECT_EQ(static_cast<int32_t>(Status::ERROR_DRM_SESSION_NOT_OPENED),
            status.getServiceSpecificError());

  ASSERT_TRUE(factory->terminate().isOk());
}

TEST_P(DrmDecryptChannelAidlTest, GetDecryptChannelClosedSession) {
  ASSERT_TRUE(factory->initialize().isOk());
  std::vector<uint8_t> session;
  ASSERT_TRUE(factory->openSession(&session).isOk());
  ASSERT_TRUE(factory->closeSession(session).isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session;
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ndk::ScopedAStatus status = factory->getDecryptChannel(args, &decryptChannel);
  EXPECT_FALSE(status.isOk())
      << "getDecryptChannel on closed session should fail";
  EXPECT_EQ(static_cast<int32_t>(Status::ERROR_DRM_SESSION_NOT_OPENED),
            status.getServiceSpecificError());

  ASSERT_TRUE(factory->terminate().isOk());
}

TEST_P(DrmDecryptChannelAidlTest, GetDecryptChannelEmptyKeyId) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {};  // Empty keyId
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ndk::ScopedAStatus status = factory->getDecryptChannel(args, &decryptChannel);
  EXPECT_TRUE(status.isOk()) << "getDecryptChannel failed for empty keyId: "
                             << status.getDescription();
  EXPECT_NE(nullptr, decryptChannel);
}

TEST_P(DrmDecryptChannelAidlTest, GetDecryptChannelEmptySessionId) {
  ASSERT_TRUE(factory->initialize().isOk());
  OpenDecryptChannelArgs args;
  args.sessionId = {};  // Empty sessionId
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ndk::ScopedAStatus status = factory->getDecryptChannel(args, &decryptChannel);
  EXPECT_FALSE(status.isOk());
  EXPECT_EQ(static_cast<int32_t>(Status::ERROR_DRM_SESSION_NOT_OPENED),
            status.getServiceSpecificError());

  ASSERT_TRUE(factory->terminate().isOk());
}

TEST_P(DrmDecryptChannelAidlTest, GetDecryptChannelMultipleChannels) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> ch1, ch2;
  ASSERT_TRUE(factory->getDecryptChannel(args, &ch1).isOk());
  ASSERT_TRUE(factory->getDecryptChannel(args, &ch2).isOk());
  EXPECT_NE(nullptr, ch1);
  EXPECT_NE(nullptr, ch2);
}

TEST_P(DrmDecryptChannelAidlTest, SetSharedBufferBaseValid) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int fd = ASharedMemory_create("vts_buf_1", 4096);
  ASSERT_GE(fd, 0);

  SharedBuffer buf;
  buf.bufferId = 1;
  buf.offset = 0;
  buf.size = 4096;
  buf.handle.fds.push_back(::ndk::ScopedFileDescriptor(fd));

  EXPECT_TRUE(decryptChannel->setSharedBufferBase(buf).isOk());
}

TEST_P(DrmDecryptChannelAidlTest, SetSharedBufferBaseUpdate) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int fd1 = ASharedMemory_create("vts_buf_1", 2048);
  ASSERT_GE(fd1, 0);
  SharedBuffer buf1;
  buf1.bufferId = 1;
  buf1.offset = 0;
  buf1.size = 2048;
  buf1.handle.fds.push_back(::ndk::ScopedFileDescriptor(fd1));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(buf1).isOk());

  int fd2 = ASharedMemory_create("vts_buf_2", 4096);
  ASSERT_GE(fd2, 0);
  SharedBuffer buf2;
  buf2.bufferId = 1;  // Update bufferId 1 with new fd and size
  buf2.offset = 0;
  buf2.size = 4096;
  buf2.handle.fds.push_back(::ndk::ScopedFileDescriptor(fd2));
  EXPECT_TRUE(decryptChannel->setSharedBufferBase(buf2).isOk());
}

TEST_P(DrmDecryptChannelAidlTest, SetSharedBufferBaseMultiple) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int fd1 = ASharedMemory_create("src_buf", 4096);
  int fd2 = ASharedMemory_create("dst_buf", 4096);
  ASSERT_GE(fd1, 0);
  ASSERT_GE(fd2, 0);

  SharedBuffer src, dst;
  src.bufferId = 10;
  src.offset = 0;
  src.size = 4096;
  src.handle.fds.push_back(::ndk::ScopedFileDescriptor(fd1));

  dst.bufferId = 20;
  dst.offset = 0;
  dst.size = 4096;
  dst.handle.fds.push_back(::ndk::ScopedFileDescriptor(fd2));

  EXPECT_TRUE(decryptChannel->setSharedBufferBase(src).isOk());
  EXPECT_TRUE(decryptChannel->setSharedBufferBase(dst).isOk());
}

TEST_P(DrmDecryptChannelAidlTest, DecryptClearLeadCopyBuffer) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int src_fd = ASharedMemory_create("clear_lead_src", 2048);
  int dst_fd = ASharedMemory_create("clear_lead_dst", 2048);
  ASSERT_GE(src_fd, 0);
  ASSERT_GE(dst_fd, 0);

  void* src_addr =
      mmap(nullptr, 2048, PROT_READ | PROT_WRITE, MAP_SHARED, src_fd, 0);
  void* dst_addr =
      mmap(nullptr, 2048, PROT_READ | PROT_WRITE, MAP_SHARED, dst_fd, 0);
  ASSERT_NE(MAP_FAILED, src_addr);
  ASSERT_NE(MAP_FAILED, dst_addr);

  const char* testData = "ClearLeadCopyBufferTestPattern123";
  size_t dataLen = strlen(testData);
  memcpy(src_addr, testData, dataLen);
  memset(dst_addr, 0, 2048);

  SharedBuffer sourceBuf;
  sourceBuf.bufferId = 1;
  sourceBuf.offset = 0;
  sourceBuf.size = 2048;
  sourceBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(src_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(sourceBuf).isOk());

  SharedBuffer destBuf;
  destBuf.bufferId = 2;
  destBuf.offset = 0;
  destBuf.size = 2048;
  destBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(dst_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(destBuf).isOk());

  DecryptArgs decryptArgs;
  decryptArgs.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  decryptArgs.secure = false;
  decryptArgs.source = std::move(sourceBuf);
  decryptArgs.destination.set<DestinationBuffer::Tag::nonsecureMemory>(
      std::move(destBuf));
  SubSample subSample;
  subSample.numBytesOfClearData = static_cast<int64_t>(dataLen);
  subSample.numBytesOfEncryptedData = 0;
  decryptArgs.subSamples.push_back(subSample);

  int32_t bytesWritten = 0;
  ndk::ScopedAStatus status =
      decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_TRUE(status.isOk()) << "Decrypt failed: " << status.getDescription();
  EXPECT_EQ(static_cast<int32_t>(dataLen), bytesWritten);
  EXPECT_EQ(0, memcmp(src_addr, dst_addr, dataLen));

  munmap(src_addr, 2048);
  munmap(dst_addr, 2048);
  close(src_fd);
  close(dst_fd);
}

TEST_P(DrmDecryptChannelAidlTest, LifetimeKeyBindingEnforcement) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  std::vector<uint8_t> boundKeyId = {1, 2,  3,  4,  5,  6,  7,  8,
                                     9, 10, 11, 12, 13, 14, 15, 16};
  args.keyId = boundKeyId;
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int src_fd = ASharedMemory_create("key_bind_src", 2048);
  int dst_fd = ASharedMemory_create("key_bind_dst", 2048);
  ASSERT_GE(src_fd, 0);
  ASSERT_GE(dst_fd, 0);

  SharedBuffer sourceBuf;
  sourceBuf.bufferId = 1;
  sourceBuf.offset = 0;
  sourceBuf.size = 2048;
  sourceBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(src_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(sourceBuf).isOk());

  SharedBuffer destBuf;
  destBuf.bufferId = 2;
  destBuf.offset = 0;
  destBuf.size = 2048;
  destBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(dst_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(destBuf).isOk());

  DecryptArgs decryptArgs;
  decryptArgs.keyId = boundKeyId;
  decryptArgs.secure = false;
  decryptArgs.source = std::move(sourceBuf);
  decryptArgs.destination.set<DestinationBuffer::Tag::nonsecureMemory>(
      std::move(destBuf));
  SubSample subSample;
  subSample.numBytesOfClearData = 16;
  subSample.numBytesOfEncryptedData = 0;
  decryptArgs.subSamples.push_back(subSample);

  int32_t bytesWritten = 0;
  ndk::ScopedAStatus status =
      decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_TRUE(status.isOk());

  std::vector<uint8_t> wrongKeyId = {16, 15, 14, 13, 12, 11, 10, 9,
                                     8,  7,  6,  5,  4,  3,  2,  1};
  decryptArgs.keyId = wrongKeyId;
  status = decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_FALSE(status.isOk());
  EXPECT_EQ(static_cast<int32_t>(Status::ERROR_DRM_CANNOT_HANDLE),
            status.getServiceSpecificError());

  close(src_fd);
  close(dst_fd);
}

TEST_P(DrmDecryptChannelAidlTest, EmptyKeyChannelRejectsNonEmptyKeyId) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {};  // Empty key at birth
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int src_fd = ASharedMemory_create("empty_key_src", 2048);
  int dst_fd = ASharedMemory_create("empty_key_dst", 2048);
  ASSERT_GE(src_fd, 0);
  ASSERT_GE(dst_fd, 0);

  SharedBuffer sourceBuf;
  sourceBuf.bufferId = 1;
  sourceBuf.offset = 0;
  sourceBuf.size = 2048;
  sourceBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(src_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(sourceBuf).isOk());

  SharedBuffer destBuf;
  destBuf.bufferId = 2;
  destBuf.offset = 0;
  destBuf.size = 2048;
  destBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(dst_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(destBuf).isOk());

  std::vector<uint8_t> non_empty_key = {1, 2,  3,  4,  5,  6,  7,  8,
                                        9, 10, 11, 12, 13, 14, 15, 16};
  DecryptArgs decryptArgs;
  decryptArgs.keyId = non_empty_key;
  decryptArgs.secure = false;
  decryptArgs.source = std::move(sourceBuf);
  decryptArgs.destination.set<DestinationBuffer::Tag::nonsecureMemory>(
      std::move(destBuf));
  SubSample subSample;
  subSample.numBytesOfClearData = 16;
  subSample.numBytesOfEncryptedData = 0;
  decryptArgs.subSamples.push_back(subSample);

  int32_t bytesWritten = 0;
  ndk::ScopedAStatus status =
      decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_FALSE(status.isOk());
  EXPECT_EQ(static_cast<int32_t>(Status::ERROR_DRM_CANNOT_HANDLE),
            status.getServiceSpecificError());

  close(src_fd);
  close(dst_fd);
}

TEST_P(DrmDecryptChannelAidlTest, DecryptUnregisteredSourceBufferId) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int dst_fd = ASharedMemory_create("unreg_src_dst", 2048);
  ASSERT_GE(dst_fd, 0);

  SharedBuffer destBuf;
  destBuf.bufferId = 2;
  destBuf.offset = 0;
  destBuf.size = 2048;
  destBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(dst_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(destBuf).isOk());

  SharedBuffer sourceBuf;
  sourceBuf.bufferId = 999;  // Never registered
  sourceBuf.offset = 0;
  sourceBuf.size = 2048;
  sourceBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(dst_fd)));

  DecryptArgs decryptArgs;
  decryptArgs.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  decryptArgs.secure = false;
  decryptArgs.source = std::move(sourceBuf);
  decryptArgs.destination.set<DestinationBuffer::Tag::nonsecureMemory>(
      std::move(destBuf));
  SubSample subSample;
  subSample.numBytesOfClearData = 16;
  subSample.numBytesOfEncryptedData = 0;
  decryptArgs.subSamples.push_back(subSample);

  int32_t bytesWritten = 0;
  ndk::ScopedAStatus status =
      decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_FALSE(status.isOk());
  EXPECT_TRUE(status.getServiceSpecificError() == static_cast<int32_t>(Status::BAD_VALUE) ||
              status.getServiceSpecificError() == static_cast<int32_t>(Status::ERROR_DRM_CANNOT_HANDLE));

  close(dst_fd);
}

TEST_P(DrmDecryptChannelAidlTest, DecryptUnregisteredDestinationBufferId) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int src_fd = ASharedMemory_create("unreg_dst_src", 2048);
  ASSERT_GE(src_fd, 0);

  SharedBuffer sourceBuf;
  sourceBuf.bufferId = 1;
  sourceBuf.offset = 0;
  sourceBuf.size = 2048;
  sourceBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(src_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(sourceBuf).isOk());

  SharedBuffer destBuf;
  destBuf.bufferId = 888;  // Never registered
  destBuf.offset = 0;
  destBuf.size = 2048;
  destBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(src_fd)));

  DecryptArgs decryptArgs;
  decryptArgs.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  decryptArgs.secure = false;
  decryptArgs.source = std::move(sourceBuf);
  decryptArgs.destination.set<DestinationBuffer::Tag::nonsecureMemory>(
      std::move(destBuf));
  SubSample subSample;
  subSample.numBytesOfClearData = 16;
  subSample.numBytesOfEncryptedData = 0;
  decryptArgs.subSamples.push_back(subSample);

  int32_t bytesWritten = 0;
  ndk::ScopedAStatus status =
      decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_FALSE(status.isOk());
  EXPECT_TRUE(status.getServiceSpecificError() == static_cast<int32_t>(Status::BAD_VALUE) ||
              status.getServiceSpecificError() == static_cast<int32_t>(Status::ERROR_DRM_CANNOT_HANDLE));

  close(src_fd);
}

TEST_P(DrmDecryptChannelAidlTest, DecryptOutOfBoundsOffsetAndSize) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int src_fd = ASharedMemory_create("oob_src_buf", 1024);
  int dst_fd = ASharedMemory_create("oob_dst_buf", 1024);
  ASSERT_GE(src_fd, 0);
  ASSERT_GE(dst_fd, 0);

  SharedBuffer sourceBuf;
  sourceBuf.bufferId = 1;
  sourceBuf.offset = 0;
  sourceBuf.size = 1024;
  sourceBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(src_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(sourceBuf).isOk());

  SharedBuffer destBuf;
  destBuf.bufferId = 2;
  destBuf.offset = 0;
  destBuf.size = 1024;
  destBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(dst_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(destBuf).isOk());

  DecryptArgs decryptArgs;
  decryptArgs.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  decryptArgs.secure = false;
  decryptArgs.source = std::move(sourceBuf);
  decryptArgs.source.offset = 1000;  // 1000 + 100 > 1024 (out of bounds)
  decryptArgs.destination.set<DestinationBuffer::Tag::nonsecureMemory>(
      std::move(destBuf));
  SubSample subSample;
  subSample.numBytesOfClearData = 100;
  subSample.numBytesOfEncryptedData = 0;
  decryptArgs.subSamples.push_back(subSample);

  int32_t bytesWritten = 0;
  ndk::ScopedAStatus status =
      decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_FALSE(status.isOk());
  EXPECT_TRUE(status.getServiceSpecificError() == static_cast<int32_t>(Status::BAD_VALUE) ||
              status.getServiceSpecificError() == static_cast<int32_t>(Status::ERROR_DRM_CANNOT_HANDLE));

  close(src_fd);
  close(dst_fd);
}

TEST_P(DrmDecryptChannelAidlTest, DecryptZeroSubSamples) {
  ScopedSession session(factory);
  ASSERT_TRUE(session.isOk());

  OpenDecryptChannelArgs args;
  args.sessionId = session.id();
  args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  args.secure = false;

  std::shared_ptr<IDecrypt> decryptChannel;
  ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());

  int src_fd = ASharedMemory_create("zero_src_buf", 1024);
  int dst_fd = ASharedMemory_create("zero_dst_buf", 1024);
  ASSERT_GE(src_fd, 0);
  ASSERT_GE(dst_fd, 0);

  SharedBuffer sourceBuf;
  sourceBuf.bufferId = 1;
  sourceBuf.offset = 0;
  sourceBuf.size = 1024;
  sourceBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(src_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(sourceBuf).isOk());

  SharedBuffer destBuf;
  destBuf.bufferId = 2;
  destBuf.offset = 0;
  destBuf.size = 1024;
  destBuf.handle.fds.push_back(::ndk::ScopedFileDescriptor(dup(dst_fd)));
  ASSERT_TRUE(decryptChannel->setSharedBufferBase(destBuf).isOk());

  DecryptArgs decryptArgs;
  decryptArgs.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
  decryptArgs.secure = false;
  decryptArgs.source = std::move(sourceBuf);
  decryptArgs.destination.set<DestinationBuffer::Tag::nonsecureMemory>(
      std::move(destBuf));

  int32_t bytesWritten = 0;
  ndk::ScopedAStatus status =
      decryptChannel->decrypt(decryptArgs, &bytesWritten);
  EXPECT_FALSE(status.isOk());
  EXPECT_EQ(static_cast<int32_t>(Status::CANNOT_DECRYPT_ZERO_SUBSAMPLES),
            status.getServiceSpecificError());

  close(src_fd);
  close(dst_fd);
}

TEST_P(DrmDecryptChannelAidlTest, ChannelSurvivesSessionClose) {
  std::shared_ptr<IDecrypt> decryptChannel;
  {
    ScopedSession session(factory);
    ASSERT_TRUE(session.isOk());

    OpenDecryptChannelArgs args;
    args.sessionId = session.id();
    args.keyId = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
    args.secure = false;

    ASSERT_TRUE(factory->getDecryptChannel(args, &decryptChannel).isOk());
    EXPECT_NE(nullptr, decryptChannel);
  }
  decryptChannel.reset();
}

GTEST_ALLOW_UNINSTANTIATED_PARAMETERIZED_TEST(DrmDecryptChannelAidlTest);
INSTANTIATE_TEST_SUITE_P(PerInstance, DrmDecryptChannelAidlTest,
                         testing::ValuesIn(android::getAidlHalInstanceNames(
                             IDecryptFactory::descriptor)),
                         android::PrintInstanceNameToString);

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  ABinderProcess_setThreadPoolMaxThreadCount(1);
  ABinderProcess_startThreadPool();
  return RUN_ALL_TESTS();
}
