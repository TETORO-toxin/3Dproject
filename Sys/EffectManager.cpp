/// @file EffectManager.cpp
/// @brief EffekseerForDXLibを使ったイベントエフェクト再生。

#include "EffectManager.h"

#include <cmath>

#include "DebugLog.h"
#include "TuningConfig.h"

#ifdef _WIN32
#include "EffekseerForDXLib.h"
#endif

namespace {

/// @brief イベントに対応する設定を選ぶ。
const EffectTuning& TuningFor(const EffectsTuning& effects, EffectEvent event)
{
    switch (event) {
    case EffectEvent::CoinThrow: return effects.coinThrow;
    case EffectEvent::CoinHit: return effects.coinHit;
    case EffectEvent::Reflect: return effects.reflect;
    case EffectEvent::JustReflect: return effects.justReflect;
    case EffectEvent::EnemyHit: return effects.enemyHit;
    case EffectEvent::EnemyKill: return effects.enemyKill;
    case EffectEvent::PlayerHurt: return effects.playerHurt;
    case EffectEvent::Dodge: return effects.dodge;
    case EffectEvent::Jump: return effects.jump;
    case EffectEvent::Land: return effects.land;
    case EffectEvent::LockOn: return effects.lockOn;
    case EffectEvent::WaveStart: return effects.waveStart;
    case EffectEvent::MissionClear: return effects.missionClear;
    case EffectEvent::GameOver: return effects.gameOver;
    case EffectEvent::EnemyShoot: return effects.enemyShoot;
    case EffectEvent::Muzzle:
    case EffectEvent::Count:
    default: return effects.muzzle;
    }
}

/// @brief 度をラジアンへ変換する。
float DegreesToRadians(float degrees)
{
    return degrees * DX_PI_F / 180.0f;
}

} // namespace

EffectManager::~EffectManager()
{
    Shutdown();
}

void EffectManager::Initialize(const TuningConfig& tuningConfig)
{
    tuningConfig_ = &tuningConfig;
    if (isInitializeAttempted_) {
        return;
    }
    isInitializeAttempted_ = true;
    resourceHandles_.fill(-1);
    // 画面モード変更で読み込み済みリソースをリセットさせない。
    // エフェクト未設定・初期化失敗の機体でも必要なので、
    // Effekseerの成否より前に無条件で設定する。
    SetChangeScreenModeGraphicsSystemResetFlag(FALSE);

    const EffectsTuning& effects = tuningConfig.GetValues().effects;
    bool hasAnyEffectPath = false;
    for (size_t i = 0; i < resourceHandles_.size(); ++i) {
        if (!TuningFor(effects, static_cast<EffectEvent>(i)).path.empty()) {
            hasAnyEffectPath = true;
            break;
        }
    }
    if (!hasAnyEffectPath) {
        // 空設定ではEffekseerへ触れず、従来のコード描画だけで動かす。
        return;
    }

#ifdef _WIN32
    // DirectX11で使う。失敗してもコード描画エフェクトで進行する。
    if (Effkseer_Init(8000) == -1) {
        DebugLog::Write("EffectManager: Effekseer初期化に失敗\n");
        return;
    }
    isInitialized_ = true;
    SetChangeScreenModeGraphicsSystemResetFlag(FALSE);
    Effekseer_SetGraphicsDeviceLostCallbackFunctions();
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    Effekseer_Sync3DSetting();

    for (size_t i = 0; i < resourceHandles_.size(); ++i) {
        const EffectTuning& tuning =
            TuningFor(effects, static_cast<EffectEvent>(i));
        if (tuning.path.empty()) {
            continue;
        }
        // 起動フォルダが配布フォルダと違っても読めるよう、
        // 他の資産と同じ相対パス解決を通す。
        const std::string resolvedPath =
            tuningConfig.ResolveAssetPath(tuning.path);
        resourceHandles_[i] =
            LoadEffekseerEffect(resolvedPath.c_str(), 1.0f);
        if (resourceHandles_[i] == -1) {
            DebugLog::Write("EffectManager: 読み込みに失敗 path=%s\n",
                            tuning.path.c_str());
        }
    }
#else
    DebugLog::Write("EffectManager: この環境ではEffekseerを使わない\n");
#endif
}

void EffectManager::Reload(const TuningConfig& tuningConfig)
{
    Shutdown();
    isInitializeAttempted_ = false;
    Initialize(tuningConfig);
}

bool EffectManager::Play(EffectEvent event, const VECTOR& position,
                         float yawRadians)
{
    if (!isInitialized_ || tuningConfig_ == nullptr ||
        event == EffectEvent::Count) {
        return false;
    }
    const int resourceHandle =
        resourceHandles_[static_cast<size_t>(event)];
    if (resourceHandle == -1) {
        return false;
    }
    const EffectTuning& tuning =
        TuningFor(tuningConfig_->GetValues().effects, event);

#ifdef _WIN32
    const int playingHandle = PlayEffekseer3DEffect(resourceHandle);
    if (playingHandle == -1) {
        return false;
    }
    // タイトル復帰時にまとめて止められるよう、再生ハンドルを追跡する。
    // 終わった分は溜め込みすぎないよう、増えたら掃除する。
    if (playingHandles_.size() >= 256) {
        std::vector<int> alive;
        alive.reserve(playingHandles_.size());
        for (const int handle : playingHandles_) {
            if (IsEffekseer3DEffectPlaying(handle) == 0) {
                alive.push_back(handle);
            }
        }
        playingHandles_.swap(alive);
    }
    playingHandles_.push_back(playingHandle);
    // オフセットは向きに合わせて回す。x=右、y=上、z=前。
    const VECTOR forward = VGet(std::sin(yawRadians), 0.0f,
                                std::cos(yawRadians));
    const VECTOR right = VGet(forward.z, 0.0f, -forward.x);
    VECTOR playPosition = position;
    playPosition = VAdd(playPosition, VScale(right, tuning.offset.x));
    playPosition.y += tuning.offset.y;
    playPosition = VAdd(playPosition, VScale(forward, tuning.offset.z));
    SetPosPlayingEffekseer3DEffect(playingHandle, playPosition.x,
                                   playPosition.y, playPosition.z);
    SetRotationPlayingEffekseer3DEffect(
        playingHandle, DegreesToRadians(tuning.rotationDegrees.x),
        yawRadians + DegreesToRadians(tuning.rotationDegrees.y),
        DegreesToRadians(tuning.rotationDegrees.z));
    SetScalePlayingEffekseer3DEffect(playingHandle, tuning.scale,
                                     tuning.scale, tuning.scale);
    SetSpeedPlayingEffekseer3DEffect(playingHandle, tuning.speed);
    return true;
#else
    (void)position;
    (void)yawRadians;
    (void)tuning;
    return false;
#endif
}

void EffectManager::Update()
{
#ifdef _WIN32
    if (isInitialized_) {
        UpdateEffekseer3D();
    }
#endif
}

void EffectManager::Draw()
{
#ifdef _WIN32
    if (isInitialized_) {
        // カメラや投影が変わるゲームのため、描画直前に3D設定を同期する。
        Effekseer_Sync3DSetting();
        DrawEffekseer3D();
    }
#endif
}

void EffectManager::StopAllEffects()
{
#ifdef _WIN32
    if (isInitialized_) {
        for (const int handle : playingHandles_) {
            if (IsEffekseer3DEffectPlaying(handle) == 0) {
                StopEffekseer3DEffect(handle);
            }
        }
    }
#endif
    playingHandles_.clear();
}

void EffectManager::Shutdown()
{
    StopAllEffects();
#ifdef _WIN32
    if (!isInitialized_) {
        return;
    }
    for (int& handle : resourceHandles_) {
        if (handle != -1) {
            DeleteEffekseerEffect(handle);
            handle = -1;
        }
    }
    Effkseer_End();
    isInitialized_ = false;
#endif
}
