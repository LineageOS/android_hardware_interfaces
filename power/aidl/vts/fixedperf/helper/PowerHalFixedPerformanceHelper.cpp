#include <aidl/android/hardware/power/BnPower.h>
#include <aidl/android/hardware/power/Mode.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <iostream>
#include <string>

using aidl::android::hardware::power::IPower;
using aidl::android::hardware::power::Mode;

int main(int argc, char** argv) {
    if (argc < 2) {
        std::cerr << "Usage: " << argv[0] << " <true|false>" << std::endl;
        return 1;
    }

    std::string arg = argv[1];
    bool enable = (arg == "true" || arg == "1");

    ABinderProcess_startThreadPool();

    std::string instance = std::string(IPower::descriptor) + "/default";
    AIBinder* binder = AServiceManager_waitForService(instance.c_str());
    if (!binder) {
        std::cerr << "Failed to get Power HAL service" << std::endl;
        return 1;
    }

    std::shared_ptr<IPower> power = IPower::fromBinder(ndk::SpAIBinder(binder));
    if (!power) {
        std::cerr << "Failed to create IPower proxy" << std::endl;
        return 1;
    }

    auto status = power->setMode(Mode::FIXED_PERFORMANCE, enable);
    if (!status.isOk()) {
        std::cerr << "Failed to setMode: " << status.getMessage() << std::endl;
        return 1;
    }

    std::cout << "Successfully set FIXED_PERFORMANCE to " << (enable ? "true" : "false")
              << std::endl;
    return 0;
}
