/// @file AssetManager.h
/// @brief MV1モデルの読み込み・キャッシュと所有権を管理する。

#pragma once

#include <initializer_list>
#include <string>
#include <unordered_map>
#include <vector>

/// @brief モデルハンドルのキャッシュ所有者。
/// @details キャッシュされたハンドルは本クラスが所有し、利用側は
///          MV1DeleteModel してはならない。複製が必要な場合は
///          CreateModelInstance で所有権のあるハンドルを受け取る。
///          グローバルな単一インスタンスは持たず、シーンが1つ所有して
///          プレイヤーと敵で共有する。
class AssetManager {
public:
    AssetManager() = default;
    ~AssetManager();

    AssetManager(const AssetManager&) = delete;
    AssetManager& operator=(const AssetManager&) = delete;

    /// @brief パスからモデルを読み込む。同じパスはキャッシュを返す。
    /// @param path モデルファイルのパス。
    /// @return キャッシュ所有のモデルハンドル。失敗時は-1。
    int LoadModel(const std::string& path);

    /// @brief 候補パスを順に試し、最初に読み込めたモデルを返す。
    /// @param candidatePaths 優先順の候補パス。
    /// @return キャッシュ所有のモデルハンドル。全て失敗した場合は-1。
    int LoadFirstAvailableModel(std::initializer_list<const char*> candidatePaths);

    /// @brief 候補パスを順に試し、最初に読み込めたモデルを返す。
    /// @param candidatePaths 設定ファイル由来を含む候補パス。
    /// @return キャッシュ所有のモデルハンドル。全て失敗した場合は-1。
    int LoadFirstAvailableModel(const std::vector<std::string>& candidatePaths);

    /// @brief キャッシュ済みモデルを複製する。
    /// @param cachedModelHandle LoadModel が返したハンドル。
    /// @return 呼び出し側が所有する複製ハンドル。失敗時は-1。
    /// @note 返されたハンドルは呼び出し側が MV1DeleteModel で解放する。
    int CreateModelInstance(int cachedModelHandle) const;

    /// @brief パスから画像を読み込む。同じパスはキャッシュを返す。
    /// @details 敵の後入れテクスチャのように出現のたびに同じ画像を
    ///          読み直すと、ディスクI/OとGPU転送で出現時に固まるため、
    ///          モデルと同じくパスでキャッシュする。失敗も記録する。
    /// @param path 画像ファイルのパス。
    /// @return キャッシュ所有の画像ハンドル。失敗時は-1。解放しないこと。
    int LoadGraphCached(const std::string& path);

private:
    std::unordered_map<std::string, int> modelCache_;
    std::unordered_map<std::string, int> graphCache_;
};
