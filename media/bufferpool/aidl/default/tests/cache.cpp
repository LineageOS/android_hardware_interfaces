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

#define LOG_TAG "bufferpool_unit_test"

#include <gtest/gtest.h>

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <android/binder_stability.h>
#include <android-base/logging.h>
#include <bufferpool2/ClientManager.h>

#include <signal.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include <iostream>
#include <memory>
#include <vector>

#include "allocator.h"

using aidl::android::hardware::media::bufferpool2::IClientManager;
using aidl::android::hardware::media::bufferpool2::ResultStatus;
using aidl::android::hardware::media::bufferpool2::implementation::BufferId;
using aidl::android::hardware::media::bufferpool2::implementation::ClientManager;
using aidl::android::hardware::media::bufferpool2::implementation::ConnectionId;
using aidl::android::hardware::media::bufferpool2::implementation::TransactionId;
using aidl::android::hardware::media::bufferpool2::BufferPoolData;
using aidl::android::hardware::media::bufferpool2::BufferPoolCachedItem;
using aidl::android::hardware::media::bufferpool2::BufferPoolCacheKey;
using aidl::android::hardware::media::bufferpool2::implementation::BufferPoolStatus;

namespace {

const std::string testInstance  = std::string() + ClientManager::descriptor + "/cachetest";

// communication message types between processes.
enum PipeCommand : int32_t {
    INIT_OK = 0,
    INIT_ERROR,
    SEND,
    RECEIVE_OK,
    RECEIVE_ERROR,
};

// communication message between processes.
union PipeMessage {
    struct  {
        int32_t command;
        BufferId bufferId;
        ConnectionId connectionId;
        TransactionId transactionId;
        int64_t  timestampUs;
    } data;
    char array[0];
};

struct TestCachedItem : public BufferPoolCachedItem {
    std::string value;
    TestCachedItem(const std::string& v) : value(v) {}
    std::string getType() override { return "TestCachedItem"; }
};

// media.bufferpool test setup
class BufferpoolCacheTest : public ::testing::Test {
 public:
  virtual void SetUp() override {
    BufferPoolStatus status;
    mReceiverPid = -1;
    mConnectionValid = false;
    mCommandPipeFds[0] = -1;
    mCommandPipeFds[1] = -1;
    mResultPipeFds[0] = -1;
    mResultPipeFds[1] = -1;

    ASSERT_TRUE(pipe(mCommandPipeFds) == 0);
    ASSERT_TRUE(pipe(mResultPipeFds) == 0);

    mReceiverPid = fork();
    ASSERT_TRUE(mReceiverPid >= 0);

    if (mReceiverPid == 0) {
      doReceiver();
      // In order to ignore gtest behaviour, wait for being killed from
      // tearDown
      pause();
    }
    mManager = ClientManager::getInstance();
    ASSERT_NE(mManager, nullptr);

    mAllocator = std::make_shared<TestBufferPoolAllocator>();
    ASSERT_TRUE((bool)mAllocator);

    status = mManager->create(mAllocator, &mConnectionId);
    ASSERT_TRUE(status == ResultStatus::OK);
    mConnectionValid = true;
  }

  virtual void TearDown() override {
    if (mReceiverPid > 0) {
      kill(mReceiverPid, SIGKILL);
      int wstatus;
      wait(&wstatus);
    }

    if (mConnectionValid) {
      mManager->close(mConnectionId);
    }

    if (mCommandPipeFds[0] >= 0) {
        close(mCommandPipeFds[0]);
    }
    if (mCommandPipeFds[1] >= 0) {
        close(mCommandPipeFds[1]);
    }
    if (mResultPipeFds[0] >= 0) {
        close(mResultPipeFds[0]);
    }
    if (mResultPipeFds[1] >= 0) {
        close(mResultPipeFds[1]);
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
  pid_t mReceiverPid;
  int mCommandPipeFds[2];
  int mResultPipeFds[2];

  bool sendMessage(int *pipes, const PipeMessage &message) {
    int ret = write(pipes[1], message.array, sizeof(PipeMessage));
    return ret == sizeof(PipeMessage);
  }

  bool receiveMessage(int *pipes, PipeMessage *message) {
    int ret = read(pipes[0], message->array, sizeof(PipeMessage));
    return ret == sizeof(PipeMessage);
  }

  void doReceiver() {
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    ABinderProcess_startThreadPool();
    PipeMessage message;
    mManager = ClientManager::getInstance();
    if (!mManager) {
      message.data.command = PipeCommand::INIT_ERROR;
      sendMessage(mResultPipeFds, message);
      return;
    }
    auto binder = mManager->asBinder();
    AIBinder_forceDowngradeToSystemStability(binder.get());
    binder_status_t status =
        AServiceManager_addService(binder.get(), testInstance.c_str());
    CHECK_EQ(status, STATUS_OK);
    if (status != android::OK) {
      message.data.command = PipeCommand::INIT_ERROR;
      sendMessage(mResultPipeFds, message);
      return;
    }
    message.data.command = PipeCommand::INIT_OK;
    sendMessage(mResultPipeFds, message);

    std::shared_ptr<BufferPoolCacheKey> cacheKey;
    bool cacheEnabled = false;

    // Loop for 3 buffers
    for (int i = 0; i < 3; ++i) {
      receiveMessage(mCommandPipeFds, &message);
      if (message.data.command != PipeCommand::SEND) {
        message.data.command = PipeCommand::RECEIVE_ERROR;
        sendMessage(mResultPipeFds, message);
        return;
      }

      native_handle_t *rhandle = nullptr;
      std::shared_ptr<BufferPoolData> rbuffer;
      BufferPoolStatus status = mManager->receive(
          message.data.connectionId, message.data.transactionId,
          message.data.bufferId, message.data.timestampUs, &rhandle, &rbuffer);

      if (status != ResultStatus::OK) {
        message.data.command = PipeCommand::RECEIVE_ERROR;
        sendMessage(mResultPipeFds, message);
        return;
      }

      if (!cacheEnabled) {
        status = mManager->enableCaching(message.data.connectionId, "TestCache", &cacheKey);
        if (status != ResultStatus::OK) {
          message.data.command = PipeCommand::RECEIVE_ERROR;
          sendMessage(mResultPipeFds, message);
          return;
        }
        cacheEnabled = true;
      }

      std::shared_ptr<BufferPoolCachedItem> cachedItem;
      if (i == 0) {
        // Step 1: Cache data
        status = mManager->updateCache(rbuffer, cacheKey, std::make_shared<TestCachedItem>("ChildValue"));
        if (status != ResultStatus::OK) {
          message.data.command = PipeCommand::RECEIVE_ERROR;
          sendMessage(mResultPipeFds, message);
          return;
        }
      } else if (i == 1) {
        // Step 2: Verify cache exists, then invalidate
        status = mManager->getCache(rbuffer, cacheKey, &cachedItem);
        if (status != ResultStatus::OK || !cachedItem) {
          message.data.command = PipeCommand::RECEIVE_ERROR;
          sendMessage(mResultPipeFds, message);
          return;
        }
        auto testItem = std::static_pointer_cast<TestCachedItem>(cachedItem);
        if (testItem->value != "ChildValue") {
          message.data.command = PipeCommand::RECEIVE_ERROR;
          sendMessage(mResultPipeFds, message);
          return;
        }
        // Invalidate
        status = mManager->updateCache(rbuffer, cacheKey, nullptr);
        if (status != ResultStatus::OK) {
          message.data.command = PipeCommand::RECEIVE_ERROR;
          sendMessage(mResultPipeFds, message);
          return;
        }
      } else if (i == 2) {
        // Step 3: Verify cache no longer exists
        status = mManager->getCache(rbuffer, cacheKey, &cachedItem);
        if (status == ResultStatus::OK && cachedItem) {
          message.data.command = PipeCommand::RECEIVE_ERROR;
          sendMessage(mResultPipeFds, message);
          return;
        }
      }

      if (rhandle) {
        native_handle_close(rhandle);
        native_handle_delete(rhandle);
      }
      // Deallocate buffer (let rbuffer go out of scope)
      rbuffer.reset();
    }

    mManager->close(message.data.connectionId);
    message.data.command = PipeCommand::RECEIVE_OK;
    sendMessage(mResultPipeFds, message);
  }
};

// Buffer transfer test with caching between processes.
TEST_F(BufferpoolCacheTest, TransferBufferWithCache) {
  BufferPoolStatus status;
  PipeMessage message;

  ASSERT_TRUE(receiveMessage(mResultPipeFds, &message));
  ABinderProcess_setThreadPoolMaxThreadCount(1);
  ABinderProcess_startThreadPool();

  std::shared_ptr<IClientManager> receiver = IClientManager::fromBinder(ndk::SpAIBinder(
      AServiceManager_waitForService(testInstance.c_str())));
  ASSERT_NE(receiver, nullptr);
  ConnectionId receiverId;

  bool isNew = true;
  status = mManager->registerSender(receiver, mConnectionId, &receiverId, &isNew);
  ASSERT_TRUE(status == ResultStatus::OK);

  std::shared_ptr<BufferPoolCacheKey> cacheKey;
  status = mManager->enableCaching(mConnectionId, "TestCache", &cacheKey);
  ASSERT_TRUE(status == ResultStatus::OK);

  std::vector<uint8_t> vecParams;
  getTestAllocatorParams(&vecParams);

  BufferId firstBufferId = 0;

  // Step 1: Allocate, Cache, Send, Deallocate
  {
    native_handle_t *shandle = nullptr;
    std::shared_ptr<BufferPoolData> sbuffer;
    TransactionId transactionId;
    int64_t postUs;

    status = mManager->allocate(mConnectionId, vecParams, &shandle, &sbuffer);
    ASSERT_TRUE(status == ResultStatus::OK);
    firstBufferId = sbuffer->mId;

    status = mManager->updateCache(sbuffer, cacheKey, std::make_shared<TestCachedItem>("ParentValue"));
    ASSERT_TRUE(status == ResultStatus::OK);

    std::shared_ptr<BufferPoolCachedItem> cachedItem;
    status = mManager->getCache(sbuffer, cacheKey, &cachedItem);
    ASSERT_TRUE(status == ResultStatus::OK && cachedItem);
    auto testItem = std::static_pointer_cast<TestCachedItem>(cachedItem);
    EXPECT_EQ(testItem->value, "ParentValue");

    status = mManager->postSend(receiverId, sbuffer, &transactionId, &postUs);
    ASSERT_TRUE(status == ResultStatus::OK);

    message.data.command = PipeCommand::SEND;
    message.data.bufferId = sbuffer->mId;
    message.data.connectionId = receiverId;
    message.data.transactionId = transactionId;
    message.data.timestampUs = postUs;
    sendMessage(mCommandPipeFds, message);

    if (shandle) {
        native_handle_close(shandle);
        native_handle_delete(shandle);
    }
    // Deallocate
  }

  // Step 2: Allocate (expect recycle), Verify Cache, Send, Invalidate, Deallocate
  {
    native_handle_t *shandle = nullptr;
    std::shared_ptr<BufferPoolData> sbuffer;
    TransactionId transactionId;
    int64_t postUs;

    usleep(100000); // 100ms

    status = mManager->allocate(mConnectionId, vecParams, &shandle, &sbuffer);
    ASSERT_TRUE(status == ResultStatus::OK);
    EXPECT_EQ(sbuffer->mId, firstBufferId); // Verify recycling

    std::shared_ptr<BufferPoolCachedItem> cachedItem;
    status = mManager->getCache(sbuffer, cacheKey, &cachedItem);
    ASSERT_TRUE(status == ResultStatus::OK && cachedItem);
    auto testItem = std::static_pointer_cast<TestCachedItem>(cachedItem);
    EXPECT_EQ(testItem->value, "ParentValue");

    status = mManager->postSend(receiverId, sbuffer, &transactionId, &postUs);
    ASSERT_TRUE(status == ResultStatus::OK);

    message.data.command = PipeCommand::SEND;
    message.data.bufferId = sbuffer->mId;
    message.data.connectionId = receiverId;
    message.data.transactionId = transactionId;
    message.data.timestampUs = postUs;
    sendMessage(mCommandPipeFds, message);

    // Invalidate
    status = mManager->updateCache(sbuffer, cacheKey, nullptr);
    ASSERT_TRUE(status == ResultStatus::OK);

    if (shandle) {
        native_handle_close(shandle);
        native_handle_delete(shandle);
    }
  }

  // Step 3: Allocate (expect recycle), Verify Cache Empty, Send, Deallocate
  {
    native_handle_t *shandle = nullptr;
    std::shared_ptr<BufferPoolData> sbuffer;
    TransactionId transactionId;
    int64_t postUs;

    usleep(100000); // 100ms

    status = mManager->allocate(mConnectionId, vecParams, &shandle, &sbuffer);
    ASSERT_TRUE(status == ResultStatus::OK);
    EXPECT_EQ(sbuffer->mId, firstBufferId); // Verify recycling

    std::shared_ptr<BufferPoolCachedItem> cachedItem;
    status = mManager->getCache(sbuffer, cacheKey, &cachedItem);
    ASSERT_TRUE(status == ResultStatus::NOT_FOUND || !cachedItem);

    status = mManager->postSend(receiverId, sbuffer, &transactionId, &postUs);
    ASSERT_TRUE(status == ResultStatus::OK);

    message.data.command = PipeCommand::SEND;
    message.data.bufferId = sbuffer->mId;
    message.data.connectionId = receiverId;
    message.data.transactionId = transactionId;
    message.data.timestampUs = postUs;
    sendMessage(mCommandPipeFds, message);

    if (shandle) {
        native_handle_close(shandle);
        native_handle_delete(shandle);
    }
  }

  EXPECT_TRUE(receiveMessage(mResultPipeFds, &message));
  EXPECT_TRUE(message.data.command == PipeCommand::RECEIVE_OK);
}

}  // anonymous namespace

int main(int argc, char** argv) {
  ::testing::InitGoogleTest(&argc, argv);
  int status = RUN_ALL_TESTS();
  LOG(INFO) << "Test result = " << status;
  return status;
}
