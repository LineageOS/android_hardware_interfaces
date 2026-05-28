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

#include <android-base/strings.h>
#include <dirent.h>
#include <dlfcn.h>
#include <media/cas/CasAPI.h>
#include <utils/KeyedVector.h>
#include <utils/Mutex.h>
#include "SharedLibrary.h"

using namespace std;

namespace aidl {
namespace android {
namespace hardware {
namespace cas {

using namespace ::android;

template <class T>
class FactoryLoader {
  public:
    FactoryLoader(const char* name) : mCreateFactoryFuncName(name) {}

    virtual ~FactoryLoader() {
        for (size_t i = 0; i < mLibraryPathToFactoryMap.size(); i++) {
            delete mLibraryPathToFactoryMap.valueAt(i).factory;
        }
        mLibraryPathToFactoryMap.clear();
    }

    bool findFactoryForScheme(int32_t CA_system_id, shared_ptr<SharedLibrary>* library = NULL,
                              T** factory = NULL);

    bool enumeratePlugins(vector<AidlCasPluginDescriptor>* results);

  private:
    typedef T* (*CreateFactoryFunc)();

    struct FactoryInfo {
        shared_ptr<SharedLibrary> library;
        T* factory = nullptr;
    };

    Mutex mMapLock;
    const char* mCreateFactoryFuncName;
    KeyedVector<int32_t, String8> mCASystemIdToLibraryPathMap;
    KeyedVector<String8, FactoryInfo> mLibraryPathToFactoryMap;

    bool getFactoryInfo(const String8& path, FactoryInfo* info);

    bool loadFactoryForSchemeFromPath(const String8& path, int32_t CA_system_id,
                                      shared_ptr<SharedLibrary>* library, T** factory);

    bool queryPluginsFromPath(const String8& path, vector<AidlCasPluginDescriptor>* results);
};

template <class T>
bool FactoryLoader<T>::findFactoryForScheme(int32_t CA_system_id,
                                            shared_ptr<SharedLibrary>* library, T** factory) {
    if (library != NULL) {
        library->reset();
    }
    if (factory != NULL) {
        *factory = NULL;
    }

    Mutex::Autolock autoLock(mMapLock);

    // first check cache
    ssize_t index = mCASystemIdToLibraryPathMap.indexOfKey(CA_system_id);
    if (index >= 0) {
        return loadFactoryForSchemeFromPath(mCASystemIdToLibraryPathMap[index], CA_system_id,
                                            library, factory);
    }

    // no luck, have to search
#ifdef __LP64__
    String8 dirPath("/vendor/lib64/mediacas");
#else
    String8 dirPath("/vendor/lib/mediacas");
#endif
    DIR* pDir = opendir(dirPath.c_str());

    if (pDir == NULL) {
        ALOGE("Failed to open plugin directory %s", dirPath.c_str());
        return false;
    }

    struct dirent* pEntry;
    while ((pEntry = readdir(pDir))) {
        String8 pluginPath = dirPath + "/" + pEntry->d_name;
        if (base::EndsWith(pluginPath.c_str(), ".so")) {
            if (loadFactoryForSchemeFromPath(pluginPath, CA_system_id, library, factory)) {
                mCASystemIdToLibraryPathMap.add(CA_system_id, pluginPath);
                closedir(pDir);

                return true;
            }
        }
    }

    closedir(pDir);

    ALOGE("Failed to find plugin");
    return false;
}

template <class T>
bool FactoryLoader<T>::enumeratePlugins(vector<AidlCasPluginDescriptor>* results) {
    ALOGI("enumeratePlugins");

    results->clear();

#ifdef __LP64__
    String8 dirPath("/vendor/lib64/mediacas");
#else
    String8 dirPath("/vendor/lib/mediacas");
#endif
    DIR* pDir = opendir(dirPath.c_str());

    if (pDir == NULL) {
        ALOGE("Failed to open plugin directory %s", dirPath.c_str());
        return false;
    }

    Mutex::Autolock autoLock(mMapLock);

    struct dirent* pEntry;
    while ((pEntry = readdir(pDir))) {
        String8 pluginPath = dirPath + "/" + pEntry->d_name;
        if (base::EndsWith(pluginPath.c_str(), ".so")) {
            queryPluginsFromPath(pluginPath, results);
        }
    }
    closedir(pDir);
    return true;
}

template <class T>
bool FactoryLoader<T>::getFactoryInfo(const String8& path, FactoryInfo* info) {
    ssize_t index = mLibraryPathToFactoryMap.indexOfKey(path);
    if (index >= 0) {
        *info = mLibraryPathToFactoryMap[index];
        return true;
    }

    shared_ptr<SharedLibrary> library = ::ndk::SharedRefBase::make<SharedLibrary>(path);
    if (!library || !*library) {
        return false;
    }

    CreateFactoryFunc createFactory = (CreateFactoryFunc)library->lookup(mCreateFactoryFuncName);
    if (createFactory == NULL) {
        return false;
    }

    T* factory = createFactory();
    if (factory == NULL) {
        return false;
    }

    FactoryInfo newInfo;
    newInfo.library = library;
    newInfo.factory = factory;
    mLibraryPathToFactoryMap.add(path, newInfo);
    *info = newInfo;
    return true;
}

template <class T>
bool FactoryLoader<T>::loadFactoryForSchemeFromPath(const String8& path, int32_t CA_system_id,
                                                    shared_ptr<SharedLibrary>* library,
                                                    T** factory) {
    FactoryInfo info;
    if (!getFactoryInfo(path, &info) || !info.factory->isSystemIdSupported(CA_system_id)) {
        return false;
    }

    if (library != NULL) {
        *library = info.library;
    }
    if (factory != NULL) {
        *factory = info.factory;
    }
    return true;
}

template <class T>
bool FactoryLoader<T>::queryPluginsFromPath(const String8& path,
                                            vector<AidlCasPluginDescriptor>* results) {
    FactoryInfo info;
    vector<CasPluginDescriptor> descriptors;
    if (!getFactoryInfo(path, &info) || info.factory->queryPlugins(&descriptors) != OK) {
        return false;
    }

    for (auto it = descriptors.begin(); it != descriptors.end(); it++) {
        results->push_back(
                AidlCasPluginDescriptor{.caSystemId = it->CA_system_id, .name = it->name.c_str()});
    }
    return true;
}

}  // namespace cas
}  // namespace hardware
}  // namespace android
}  // namespace aidl
