#include "InferenceRunner.h"

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <vector>

#include <android-base/logging.h>

namespace aidl::android::hardware::npu {

const std::filesystem::path kInferenceToolPaths[] = {
        "/data/local/tmp/run-test-inference",
        "/apex/com.android.hardware.npu/bin/run-test-inference"  // cuttlefish
};

InferenceRunner::InferenceRunner() {
    toolPath_ = std::string();
    for (auto path : kInferenceToolPaths) {
        if (std::filesystem::exists(path)) {
            toolPath_ = path;
            break;
        }
    }
}

bool InferenceRunner::runInference(const InferenceOptions& options) {
    if (!checkToolExists()) {
        return false;
    }

    std::vector<std::string> args = {toolPath_, "--job-priority", std::to_string(options.priority)};
    if (options.originalUid.has_value()) {
        args.push_back("--original-uid");
        args.push_back(std::to_string(options.originalUid.value()));
    }

    std::vector<char*> argv;
    for (auto& arg : args) {
        argv.push_back(const_cast<char*>(arg.c_str()));
    }
    argv.push_back(nullptr);

    pid_t pid = fork();
    if (pid < 0) {
        PLOG(ERROR) << "fork failed";
        return false;
    }

    if (pid == 0) {
        if (options.uid.has_value()) {
            if (seteuid(options.uid.value()) != 0) {
                PLOG(ERROR) << "seteuid failed to " << options.uid.value();
                _exit(127);
            }
        }
        execv(argv[0], argv.data());
        PLOG(ERROR) << "execv failed for " << argv[0];
        _exit(127);
    }

    int status;
    if (waitpid(pid, &status, 0) == -1) {
        PLOG(ERROR) << "waitpid failed";
        return false;
    }

    return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

std::future<bool> InferenceRunner::runInferenceAsync(const InferenceOptions& options) {
    return std::async(std::launch::async, [this, options] { return runInference(options); });
}

bool InferenceRunner::checkToolExists() {
    if (toolPath_.empty()) {
        return false;
    }
    return std::filesystem::exists(toolPath_);
}

}  // namespace aidl::android::hardware::npu