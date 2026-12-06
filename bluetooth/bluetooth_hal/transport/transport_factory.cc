/*
 * Copyright 2024 The Android Open Source Project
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

#define LOG_TAG "bluetooth_hal.transport_factory"

#include "bluetooth_hal/transport/transport_factory.h"

#include <algorithm>
#include <memory>
#include <mutex>
#include <utility>
#include <vector>

#include "android-base/logging.h"
#include "bluetooth_hal/config/hal_config_loader.h"
#include "bluetooth_hal/hal_types.h"
#include "bluetooth_hal/transport/transport_instance.h"
#include "bluetooth_hal/transport/uart_h4/transport_uart_h4.h"
#include "bluetooth_hal/util/flags.h"

namespace bluetooth_hal::transport {

using ::bluetooth_hal::HalState;
using ::bluetooth_hal::config::HalConfigLoader;

std::unique_ptr<TransportInstance> TransportFactory::main_transport_ = nullptr;

TransportInstance& TransportFactory::GetMainTransport() {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);

    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        if (transports_.count(main_transport_type_) > 0) {
            return *transports_[main_transport_type_];
        }
    } else {
        if (main_transport_) {
            return *main_transport_;
        }
    }

    // TODO: b/442448282 - It is not safe to do auto initialize here, need to
    // separate the logic from GetTransport().
    const std::vector<TransportType>& main_transport_type_priorities =
            HalConfigLoader::GetLoader().GetTransportTypePriority();

    for (auto type : main_transport_type_priorities) {
        if (UpdateMainTransport(type)) {
            if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
                return *transports_[main_transport_type_];
            } else {
                return *main_transport_;
            }
        }
    }

    LOG(WARNING) << __func__
                 << ": No transport from priority list initialized. Falling back "
                    "to UartH4.";
    UpdateMainTransport(TransportType::kUartH4);

    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        return *transports_[main_transport_type_];
    } else {
        return *main_transport_;
    }
}

TransportInstance& TransportFactory::GetTransport(TransportType type) {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);

    if (!IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        return GetMainTransport();
    }

    if (transports_.count(type) == 0) {
        auto [new_transport, new_transport_type] = CreateOrAcquireTransport(type);
        if (new_transport) {
            transports_[new_transport_type] = std::move(new_transport);
        } else {
            LOG(FATAL) << __func__ << ": Cannot create transport for type "
                       << static_cast<int>(type);
        }
    }
    return *transports_[type];
}

std::pair<std::unique_ptr<TransportInstance>, TransportType>
TransportFactory::CreateOrAcquireTransport(TransportType requested_type) {
    std::unique_ptr<TransportInstance> new_transport;
    TransportType new_transport_type = requested_type;

    switch (requested_type) {
        case TransportType::kVendorStart... TransportType::kVendorEnd: {
            new_transport = VendorFactory::Create(requested_type);
            if (!new_transport) {
                LOG(ERROR) << __func__ << ": Vendor factory for type "
                           << static_cast<int>(requested_type) << " not found or returned null.";
                return {nullptr, requested_type};
            }
            if (new_transport->GetInstanceTransportType() != requested_type) {
                LOG(ERROR) << __func__ << ": Vendor factory for type "
                           << static_cast<int>(requested_type)
                           << " returned mismatched transport type: "
                           << static_cast<int>(new_transport->GetInstanceTransportType());
                return {nullptr, requested_type};
            }
            break;
        }
        case TransportType::kUartH4: {
            new_transport = std::make_unique<TransportUartH4>();
            break;
        }
        case TransportType::kUnknown:
        default:
            LOG(WARNING) << __func__ << ": Requested unhandled or kUnknown type: "
                         << static_cast<int>(requested_type) << ".  Defaulting to kUartH4.";
            new_transport_type = TransportType::kUartH4;
            new_transport = std::make_unique<TransportUartH4>();
            break;
    }

    return {std::move(new_transport), new_transport_type};
}

bool TransportFactory::UpdateMainTransport(TransportType requested_type) {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);

    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        if (main_transport_type_ == requested_type && transports_.count(requested_type) > 0) {
            return true;
        }
        if (transports_.count(requested_type) > 0) {
            main_transport_type_ = requested_type;
            return true;
        }
    } else {
        if (main_transport_type_ == requested_type && main_transport_) {
            return true;
        }
    }

    auto [new_transport, new_transport_type] = CreateOrAcquireTransport(requested_type);

    // If the new transport instance could not be created or acquired.
    if (!new_transport) {
        LOG(ERROR) << __func__ << ": Failed to create or acquire new transport for type: "
                   << static_cast<int>(requested_type);
        return false;
    }

    // Activate the new transport.
    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        transports_[new_transport_type] = std::move(new_transport);
        main_transport_type_ = new_transport_type;
    } else {
        CleanupTransports();
        main_transport_ = std::move(new_transport);
        main_transport_type_ = new_transport_type;
    }

    LOG(INFO) << __func__ << ": Successfully initialized transport for priority type: "
              << static_cast<int>(main_transport_type_);

    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        return true;
    } else {
        return main_transport_ != nullptr;
    }
}

void TransportFactory::CleanupTransports() {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);
    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        for (auto& [type, transport] : transports_) {
            if (transport) {
                transport->Cleanup();
            }
        }
        transports_.clear();
        main_transport_type_ = TransportType::kUnknown;
    } else {
        if (main_transport_) {
            main_transport_->Cleanup();
            main_transport_.reset();
            main_transport_type_ = TransportType::kUnknown;
        }
    }
}

bool TransportFactory::RegisterVendorTransport(TransportType type, FactoryFn factory) {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);

    if (!factory) {
        LOG(ERROR) << __func__ << ": Cannot register null factory.";
        return false;
    }

    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        if (transports_.count(type) > 0) {
            LOG(WARNING) << __func__ << ": Vendor transport is already alive for type "
                         << static_cast<int>(type) << ", close it first.";
            return false;
        }
    } else {
        if (main_transport_ && main_transport_type_ == type) {
            LOG(WARNING) << __func__ << ": Main vendor transport is active for type "
                         << static_cast<int>(type) << ", close it first.";
            return false;
        }
    }

    if (type < TransportType::kVendorStart || type > TransportType::kVendorEnd) {
        LOG(ERROR) << __func__ << ": Invalid vendor transport type: " << static_cast<int>(type);
        return false;
    }

    if (VendorFactory::IsRegistered(type)) {
        LOG(WARNING) << __func__ << ": Vendor transport factory already registered for type: "
                     << static_cast<int>(type) << ". Overwriting.";
    }
    VendorFactory::RegisterProviderFactory(type, std::move(factory));

    return true;
}

bool TransportFactory::UnregisterVendorTransport(TransportType type) {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);

    if (type < TransportType::kVendorStart || type > TransportType::kVendorEnd) {
        LOG(ERROR) << __func__
                   << ": Invalid transport type for unregistration (not a vendor "
                      "type): "
                   << static_cast<int>(type);
        return false;
    }

    if (IS_FLAG_ENABLED(bluetooth_hal_multi_transport)) {
        if (transports_.count(type) > 0) {
            LOG(WARNING) << __func__ << ": Cannot unregister currently alive "
                         << "vendor transport type: " << static_cast<int>(type);
            return false;
        }
    } else {
        if (main_transport_ && main_transport_type_ == type) {
            LOG(WARNING) << __func__ << ": Cannot unregister currently active "
                         << "vendor transport type: " << static_cast<int>(type);
            return false;
        }
    }

    if (!VendorFactory::IsRegistered(type)) {
        LOG(WARNING) << __func__
                     << ": Vendor transport factory not found for type: " << static_cast<int>(type);
        return false;
    }

    VendorFactory::UnregisterProviderFactory(type);
    LOG(INFO) << __func__ << ": Successfully unregistered vendor transport factory for type: "
              << static_cast<int>(type);
    return true;
}

TransportType TransportFactory::GetMainTransportType() {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);
    return main_transport_type_;
}

void TransportFactory::NotifyHalStateChange(HalState hal_state) {
    if (hal_state_ == hal_state) {
        return;
    }

    hal_state_ = hal_state;

    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);
    for (const std::reference_wrapper<Subscriber>& subscriber : subscribers_) {
        subscriber.get().NotifyHalStateChange(hal_state);
    }
}

void TransportFactory::Subscribe(Subscriber& subscriber) {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);
    const auto it = std::find_if(subscribers_.begin(), subscribers_.end(),
                                 [&](const std::reference_wrapper<Subscriber>& member_wrapper) {
                                     return subscriber == member_wrapper.get();
                                 });
    if (it == subscribers_.end()) {
        subscribers_.push_back(std::ref(subscriber));
    }
}

void TransportFactory::Unsubscribe(Subscriber& subscriber) {
    std::lock_guard<std::recursive_mutex> lock(transport_mutex_);
    const auto it = std::find_if(subscribers_.begin(), subscribers_.end(),
                                 [&](const std::reference_wrapper<Subscriber>& member_wrapper) {
                                     return subscriber == member_wrapper.get();
                                 });
    if (it != subscribers_.end()) {
        subscribers_.erase(it);
    }
}

}  // namespace bluetooth_hal::transport
