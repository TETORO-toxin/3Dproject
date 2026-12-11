/// @file AssetManager.cpp
/// @brief モデルキャッシュの実装。

#include "AssetManager.h"


#include "DebugLog.h"
#include "DxLib.h"

AssetManager::~AssetManager()
{
    for (const auto& entry : modelCache_) {
        if (entry.second != -1) {
            MV1DeleteModel(entry.second);
        }
    }
}

int AssetManager::LoadModel(const std::string& path)
{
    const auto cached = modelCache_.find(path);
    if (cached != modelCache_.end()) {
        return cached->second;
    }

    const int handle = MV1LoadModel(path.c_str());
    if (handle == -1) {
        // 失敗もキャッシュする。候補パスを毎回読み直して
        // ディスクI/Oとログを繰り返さないためである。
        DebugLog::Write("AssetManager: モデルの読み込みに失敗 path=%s\n", path.c_str());
    }
    modelCache_.emplace(path, handle);
    return handle;
}

int AssetManager::LoadFirstAvailableModel(std::initializer_list<const char*> candidatePaths)
{
    for (const char* path : candidatePaths) {
        const int handle = LoadModel(path);
        if (handle != -1) {
            return handle;
        }
    }
    return -1;
}

int AssetManager::LoadFirstAvailableModel(
    const std::vector<std::string>& candidatePaths)
{
    for (const std::string& path : candidatePaths) {
        if (path.empty()) {
            continue;
        }
        const int handle = LoadModel(path);
        if (handle != -1) {
            return handle;
        }
    }
    return -1;
}

int AssetManager::CreateModelInstance(int cachedModelHandle) const
{
    if (cachedModelHandle == -1) {
        return -1;
    }
    const int instance = MV1DuplicateModel(cachedModelHandle);
    if (instance == -1) {
        DebugLog::Write("AssetManager: モデルの複製に失敗 base=%d\n", cachedModelHandle);
    }
    return instance;
}
