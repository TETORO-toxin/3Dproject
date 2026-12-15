/// @file EffectManager.h
/// @brief Effekseerエフェクトの読み込みと再生を管理する。

#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include "DxLib.h"

class TuningConfig;

/// @brief エフェクトを再生するイベント。
enum class EffectEvent {
    Muzzle,
    CoinThrow,
    CoinHit,
    Reflect,
    JustReflect,
    EnemyHit,
    EnemyKill,
    PlayerHurt,
    Dodge,
    Jump,
    Land,
    LockOn,
    WaveStart,
    MissionClear,
    GameOver,
    EnemyShoot,
    Count,
};

/// @brief EffekseerForDXLibの初期化・再生・描画・終了をまとめる。
/// @details 設定にエフェクトファイルが1つも無い場合は初期化せず、
///          従来のコード描画エフェクトだけで進行する。初期化や読み込みに
///          失敗したイベントも、コード描画へ戻してゲームを落とさない。
class EffectManager {
public:
    EffectManager() = default;
    ~EffectManager();

    EffectManager(const EffectManager&) = delete;
    EffectManager& operator=(const EffectManager&) = delete;

    /// @brief 設定されたエフェクトを読み込む。二度目以降は何もしない。
    /// @param tuningConfig 外部設定。所有者はSceneManager。
    void Initialize(const TuningConfig& tuningConfig);

    /// @brief エフェクトファイルを読み直す。プレビューの再読み込みで使う。
    void Reload(const TuningConfig& tuningConfig);

    /// @brief イベントに対応するエフェクトを再生する。
    /// @param event イベント種別。
    /// @param position 再生位置。
    /// @param yawRadians 向き（ラジアン）。オフセットと回転の基準になる。
    /// @return Effekseerで再生できた場合はtrue。
    bool Play(EffectEvent event, const VECTOR& position,
              float yawRadians = 0.0f);

    /// @brief 再生中エフェクトを進める。
    void Update();

    /// @brief 再生中エフェクトを描画する。3D描画の後、HUDの前に呼ぶ。
    void Draw();

    /// @brief 再生中のエフェクトを全て止める。タイトル復帰時に使う。
    void StopAllEffects();

    /// @brief Effekseerを終了する。DxLib終了前に呼ぶ。
    void Shutdown();

    /// @brief Effekseerが使える状態か。
    bool IsAvailable() const { return isInitialized_; }

private:
    const TuningConfig* tuningConfig_ = nullptr; ///< 借用。所有者はSceneManager。
    std::array<int, static_cast<std::size_t>(EffectEvent::Count)>
        resourceHandles_{};
    std::vector<int> playingHandles_; ///< 再生中ハンドル。全停止用に追跡する。
    bool isInitialized_ = false;
    bool isInitializeAttempted_ = false;
};
