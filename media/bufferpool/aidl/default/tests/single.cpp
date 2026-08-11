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

#define LOG_TAG "buffferpool_unit_test"

#include <gtest/gtest.h>

#include <android-base/logging.h>
#include <binder/ProcessState.h>
#include <bufferpool2/ClientManager.h>
#include <aidl/android/hardware/media/bufferpool2/IAccessor.h>
#include <aidl/android/hardware/media/bufferpool2/IConnection.h>
#include <aidl/android/hardware/media/bufferpool2/BufferStatus.h>
#include <aidl/android/hardware/media/bufferpool2/BufferStatusMessage.h>
#include <unistd.h>
#include <iostream>
#include <memory>
#include <vector>
#include "allocator.h"
#include "../Accessor.h"

using aidl::android::hardware::media::bufferpool2::BufferStatus;
using aidl::android::hardware::media::bufferpool2::BufferStatusMessage;
using aidl::android::hardware::media::bufferpool2::IAccessor;
using aidl::android::hardware::media::bufferpool2::IConnection;
using aidl::android::hardware::media::bufferpool2::implementation::Accessor;
using aidl::android::hardware::media::bufferpool2::implementation::BufferId;
using aidl::android::hardware::media::bufferpool2::implementation::BufferPoolStatus;
using aidl::android::hardware::media::bufferpool2::implementation::BufferStatusQueue;
using aidl::android::hardware::media::bufferpool2::implementation::ClientManager;
using aidl::android::hardware::media::bufferpool2::implementation::ConnectionId;
using aidl::android::hardware::media::bufferpool2::implementation::TransactionId;
using aidl::android::hardware::media::bufferpool2::BufferPoolData;

namespace {

// Number of iteration for buffer allocation test.
constexpr static int kNumAllocationTest = 3;

// Number of iteration for buffer recycling test.
constexpr static int kNumRecycleTest = 3;

// media.bufferpool test setup
class BufferpoolSingleTest : public ::testing::Test {
 public:
  virtual void SetUp() override {
    BufferPoolStatus status;
    mConnectionValid = false;

    mManager = ClientManager::getInstance();
    ASSERT_NE(mManager, nullptr);

    mAllocator = std::make_shared<TestBufferPoolAllocator>();
    ASSERT_TRUE((bool)mAllocator);

    status = mManager->create(mAllocator, &mConnectionId);
    ASSERT_TRUE(status == ResultStatus::OK);

    mConnectionValid = true;

    bool isNew = true;
    status = mManager->registerSender(mManager, mConnectionId, &mReceiverId, &isNew);
    ASSERT_TRUE(status == ResultStatus::OK && isNew == false &&
                mReceiverId == mConnectionId);
  }

  virtual void TearDown() override {
    if (mConnectionValid) {
      mManager->close(mConnectionId);
    }
  }

 protected:
  static void description(const std::string& description) {
    RecordProperty("description", description);
  }

  std::shared_ptr<ClientManager> mManager;
  std::shared_ptr<BufferPoolAllocator> mAllocator;
  bool mConnectionValid;
  ConnectionId mConnectionId;
  ConnectionId mReceiverId;

};

// Buffer allocation test.
// Check whether each buffer allocation is done successfully with
// unique buffer id.
TEST_F(BufferpoolSingleTest, AllocateBuffer) {
  BufferPoolStatus status;
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);

  std::shared_ptr<BufferPoolData> buffer[kNumAllocationTest];
  native_handle_t *allocHandle = nullptr;
  for (int i = 0; i < kNumAllocationTest; ++i) {
    status = mManager->allocate(mConnectionId, vecParams, &allocHandle, &buffer[i]);
    ASSERT_TRUE(status == ResultStatus::OK);
    if (allocHandle) {
      native_handle_close(allocHandle);
      native_handle_delete(allocHandle);
    }
  }
  for (int i = 0; i < kNumAllocationTest; ++i) {
    for (int j = i + 1; j < kNumAllocationTest; ++j) {
      ASSERT_TRUE(buffer[i]->mId != buffer[j]->mId);
    }
  }
  EXPECT_TRUE(kNumAllocationTest > 1);
}

// Buffer recycle test.
// Check whether de-allocated buffers are recycled.
TEST_F(BufferpoolSingleTest, RecycleBuffer) {
  BufferPoolStatus status;
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);

  BufferId bid[kNumRecycleTest];
  for (int i = 0; i < kNumRecycleTest; ++i) {
    std::shared_ptr<BufferPoolData> buffer;
    native_handle_t *allocHandle = nullptr;
    status = mManager->allocate(mConnectionId, vecParams, &allocHandle, &buffer);
    ASSERT_TRUE(status == ResultStatus::OK);
    bid[i] = buffer->mId;
    if (allocHandle) {
      native_handle_close(allocHandle);
      native_handle_delete(allocHandle);
    }
  }
  for (int i = 1; i < kNumRecycleTest; ++i) {
    ASSERT_TRUE(bid[i - 1] == bid[i]);
  }
  EXPECT_TRUE(kNumRecycleTest > 1);
}

// Buffer transfer test.
// Check whether buffer is transferred to another client successfully.
TEST_F(BufferpoolSingleTest, TransferBuffer) {
  BufferPoolStatus status;
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);
  std::shared_ptr<BufferPoolData> sbuffer, rbuffer;
  native_handle_t *allocHandle = nullptr;
  native_handle_t *recvHandle = nullptr;

  TransactionId transactionId;
  int64_t postMs;

  status = mManager->allocate(mConnectionId, vecParams, &allocHandle, &sbuffer);
  ASSERT_TRUE(status == ResultStatus::OK);
  ASSERT_TRUE(TestBufferPoolAllocator::Fill(allocHandle, 0x77));
  status = mManager->postSend(mReceiverId, sbuffer, &transactionId, &postMs);
  ASSERT_TRUE(status == ResultStatus::OK);
  status = mManager->receive(mReceiverId, transactionId, sbuffer->mId, postMs,
                             &recvHandle, &rbuffer);
  EXPECT_TRUE(status == ResultStatus::OK);
  ASSERT_TRUE(TestBufferPoolAllocator::Verify(recvHandle, 0x77));

  if (allocHandle) {
    native_handle_close(allocHandle);
    native_handle_delete(allocHandle);
  }
  if (recvHandle) {
    native_handle_close(recvHandle);
    native_handle_delete(recvHandle);
  }
}

class BufferpoolValidityTest : public ::testing::Test {
 public:
  virtual void SetUp() override {
    mAllocator = std::make_shared<TestBufferPoolAllocator>();
    ASSERT_TRUE((bool)mAllocator);
    mAccessor = ::ndk::SharedRefBase::make<Accessor>(mAllocator);
    ASSERT_NE(mAccessor, nullptr);

    IAccessor::ConnectionInfo conInfo1;
    auto status = mAccessor->connect(nullptr, &conInfo1);
    ASSERT_TRUE(status.isOk());
    mConnection1 = conInfo1.connection;
    mConnectionId1 = conInfo1.connectionId;
    mQueue1 = std::make_unique<BufferStatusQueue>(conInfo1.toFmqDesc);
    ASSERT_TRUE(mQueue1 && mQueue1->isValid());

    IAccessor::ConnectionInfo conInfo2;
    status = mAccessor->connect(nullptr, &conInfo2);
    ASSERT_TRUE(status.isOk());
    mConnection2 = conInfo2.connection;
    mConnectionId2 = conInfo2.connectionId;
    mQueue2 = std::make_unique<BufferStatusQueue>(conInfo2.toFmqDesc);
    ASSERT_TRUE(mQueue2 && mQueue2->isValid());
  }

  virtual void TearDown() override {
    if (mConnection1) {
      mConnection1 = nullptr;
    }
    if (mConnection2) {
      mConnection2 = nullptr;
    }
    if (mAccessor) {
      mAccessor->close(mConnectionId1);
      mAccessor->close(mConnectionId2);
    }
  }

 protected:
  std::shared_ptr<BufferPoolAllocator> mAllocator;
  std::shared_ptr<Accessor> mAccessor;
  std::shared_ptr<IConnection> mConnection1;
  std::shared_ptr<IConnection> mConnection2;
  ConnectionId mConnectionId1;
  ConnectionId mConnectionId2;
  std::unique_ptr<BufferStatusQueue> mQueue1;
  std::unique_ptr<BufferStatusQueue> mQueue2;
};

// Release non-existent bufferId
TEST_F(BufferpoolValidityTest, ReleaseInvalidBufferId) {
  BufferStatusMessage msg;
  msg.transactionId = 0;
  msg.bufferId = 0xdeadbeef;
  msg.status = BufferStatus::NOT_USED;
  msg.connectionId = mConnectionId1;
  msg.targetConnectionId = 0;
  ASSERT_TRUE(mQueue1->write(&msg, 1));
  ASSERT_TRUE(mConnection1->sync().isOk());

  // Verify bufferpool still functions normally
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);
  BufferId bufferId = 0;
  const native_handle_t *handle = nullptr;
  ASSERT_EQ(mAccessor->allocate(mConnectionId1, vecParams, &bufferId, &handle), ResultStatus::OK);
  ASSERT_NE(handle, nullptr);
}

// TransferFrom with unregistered transaction and invalid bufferId
TEST_F(BufferpoolValidityTest, TransferFromInvalidBuffer_Unregistered) {
  BufferStatusMessage msg;
  msg.transactionId = 0x12345678;
  msg.bufferId = 0xdeadbeef;
  msg.status = BufferStatus::TRANSFER_FROM;
  msg.connectionId = mConnectionId1;
  msg.targetConnectionId = 0;
  ASSERT_TRUE(mQueue1->write(&msg, 1));
  ASSERT_TRUE(mConnection1->sync().isOk());
}

// TransferFrom with registered transaction but mismatched bufferId
TEST_F(BufferpoolValidityTest, TransferFromMismatchedBuffer_Registered) {
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);
  BufferId bufferId = 0;
  const native_handle_t *handle = nullptr;
  ASSERT_EQ(mAccessor->allocate(mConnectionId1, vecParams, &bufferId, &handle), ResultStatus::OK);

  // Send TRANSFER_TO for valid buffer from Connection 1 targeting Connection 2
  BufferStatusMessage toMsg;
  toMsg.transactionId = 0x23456789;
  toMsg.bufferId = bufferId;
  toMsg.status = BufferStatus::TRANSFER_TO;
  toMsg.connectionId = mConnectionId1;
  toMsg.targetConnectionId = mConnectionId2;
  ASSERT_TRUE(mQueue1->write(&toMsg, 1));
  ASSERT_TRUE(mConnection1->sync().isOk());

  // Post TRANSFER_FROM with mismatched bufferId from Connection 2
  BufferStatusMessage fromMsg;
  fromMsg.transactionId = 0x23456789;
  fromMsg.bufferId = bufferId + 1;
  fromMsg.status = BufferStatus::TRANSFER_FROM;
  fromMsg.connectionId = mConnectionId2;
  fromMsg.targetConnectionId = 0;
  ASSERT_TRUE(mQueue2->write(&fromMsg, 1));
  ASSERT_TRUE(mConnection2->sync().isOk());
}

// TransferResult with registered transaction but mismatched bufferId
TEST_F(BufferpoolValidityTest, TransferResultMismatchedBuffer) {
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);
  BufferId bufferId = 0;
  const native_handle_t *handle = nullptr;
  ASSERT_EQ(mAccessor->allocate(mConnectionId1, vecParams, &bufferId, &handle), ResultStatus::OK);

  // Send TRANSFER_TO for valid buffer from Connection 1 targeting Connection 2
  BufferStatusMessage toMsg;
  toMsg.transactionId = 0x3456789a;
  toMsg.bufferId = bufferId;
  toMsg.status = BufferStatus::TRANSFER_TO;
  toMsg.connectionId = mConnectionId1;
  toMsg.targetConnectionId = mConnectionId2;
  ASSERT_TRUE(mQueue1->write(&toMsg, 1));
  ASSERT_TRUE(mConnection1->sync().isOk());

  // Post TRANSFER_OK with mismatched bufferId from Connection 2
  BufferStatusMessage okMsg;
  okMsg.transactionId = 0x3456789a;
  okMsg.bufferId = bufferId + 1;
  okMsg.status = BufferStatus::TRANSFER_OK;
  okMsg.connectionId = mConnectionId2;
  okMsg.targetConnectionId = 0;
  ASSERT_TRUE(mQueue2->write(&okMsg, 1));
  ASSERT_TRUE(mConnection2->sync().isOk());
}

// TransferResult with evicted buffer
TEST_F(BufferpoolValidityTest, TransferResultEvictedBuffer) {
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);
  BufferId bufferId = 0;
  const native_handle_t *handle = nullptr;
  ASSERT_EQ(mAccessor->allocate(mConnectionId1, vecParams, &bufferId, &handle), ResultStatus::OK);

  // Send TRANSFER_FROM with valid bufferId to register transaction in mPendingTransactions
  BufferStatusMessage fromMsg;
  fromMsg.transactionId = 0x456789ab;
  fromMsg.bufferId = bufferId;
  fromMsg.status = BufferStatus::TRANSFER_FROM;
  fromMsg.connectionId = mConnectionId1;
  fromMsg.targetConnectionId = 0;
  ASSERT_TRUE(mQueue1->write(&fromMsg, 1));
  ASSERT_TRUE(mConnection1->sync().isOk());

  // Evict/flush buffer so it no longer exists in mBuffers
  mAccessor->flush();

  // Send TRANSFER_OK for the evicted buffer
  BufferStatusMessage okMsg;
  okMsg.transactionId = 0x456789ab;
  okMsg.bufferId = bufferId;
  okMsg.status = BufferStatus::TRANSFER_OK;
  okMsg.connectionId = mConnectionId1;
  okMsg.targetConnectionId = 0;
  ASSERT_TRUE(mQueue1->write(&okMsg, 1));
  ASSERT_TRUE(mConnection1->sync().isOk());
}

// Close with pending transactions
TEST_F(BufferpoolValidityTest, CloseWithUnfinishedTransactions) {
  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);
  BufferId bufferId = 0;
  const native_handle_t *handle = nullptr;
  ASSERT_EQ(mAccessor->allocate(mConnectionId1, vecParams, &bufferId, &handle), ResultStatus::OK);

  BufferStatusMessage toMsg;
  toMsg.transactionId = 0x56789abc;
  toMsg.bufferId = bufferId;
  toMsg.status = BufferStatus::TRANSFER_TO;
  toMsg.connectionId = mConnectionId1;
  toMsg.targetConnectionId = mConnectionId2;
  ASSERT_TRUE(mQueue1->write(&toMsg, 1));
  ASSERT_TRUE(mConnection1->sync().isOk());

  // Close connections with pending transactions and using connections
  ASSERT_EQ(mAccessor->close(mConnectionId1), ResultStatus::OK);
  ASSERT_EQ(mAccessor->close(mConnectionId2), ResultStatus::OK);
}

}  // anonymous namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  int status = RUN_ALL_TESTS();
  LOG(INFO) << "Test result = " << status;
  return status;
}
