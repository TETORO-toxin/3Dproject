/// @file AssetManager.cpp
/// @brief モデルキャッシュの実装。

#include "AssetManager.h"


#include <filesystem>
#include <system_error>

#include "DebugLog.h"
#include "DxLib.h"

AssetManager::~AssetManager()
{
    for (const auto& entry : modelCache_) {
        if (entry.second != -1) {
            MV1DeleteModel(entry.second);
        }
    }
    for (const auto& entry : graphCache_) {
        if (entry.second != -1) {
            DeleteGraph(entry.second);
        }
    }
}

int AssetManager::LoadModel(const std::string& path)
{
    const auto cached = modelCache_.find(path);
    if (cached != modelCache_.end()) {
        return cached->second;
    }

    // MV1が参照するテクスチャは、モデルと同じフォルダか
    // カレントディレクトリ基準で探されることがある。実行フォルダが
    // 違っても読めるよう、絶対パス化し、読み込み中だけ
    // モデルのフォルダへ移動する（ビューアでは見えるのに
    // ゲームでは白くなる問題への対策）。
    std::string loadPath = path;
    std::filesystem::path previousDirectory;
    bool directoryChanged = false;
    try {
        const std::filesystem::path modelPath =
            std::filesystem::absolute(std::filesystem::u8path(path));
        if (std::filesystem::is_regular_file(modelPath)) {
            loadPath = modelPath.string();
            std::error_code error;
            previousDirectory = std::filesystem::current_path(error);
            if (!error && modelPath.has_parent_path()) {
                std::filesystem::current_path(modelPath.parent_path(),
                                              error);
                directoryChanged = !error;
            }
        }
    } catch (...) {
        // 変換できないパスでも終了させず、元のパスで試す。
        loadPath = path;
    }
    const int handle = MV1LoadModel(loadPath.c_str());
    if (directoryChanged) {
        std::error_code error;
        std::filesystem::current_path(previousDirectory, error);
    }
    if (handle != -1) {
        DebugLog::Write(
            "AssetManager: モデル読み込み path=%s materials=%d "
            "textures=%d\n",
            loadPath.c_str(), MV1GetMaterialNum(handle),
            MV1GetTextureNum(handle));
    }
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

int AssetManager::LoadGraphCached(const std::string& path)
{
    const auto cached = graphCache_.find(path);
    if (cached != graphCache_.end()) {
        return cached->second;
    }
    const int handle = LoadGraph(path.c_str());
    if (handle == -1) {
        // 失敗もキャッシュし、出現のたびに読み直さない。
        DebugLog::Write("AssetManager: 画像の読み込みに失敗 path=%s\n",
                        path.c_str());
    }
    graphCache_.emplace(path, handle);
    return handle;
}
