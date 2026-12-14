/// @file DualSenseFeedback.h
/// @brief DualSenseのアダプティブトリガーと振動をHID出力レポートで制御する。
/// @details DxLib標準ではアダプティブトリガーを操作できないため、
///          Windows標準のHID APIでDualSenseへ直接出力レポートを送る。
///          接続できない・送信に失敗した場合は何もせず、ゲームは通常通り動く。

#pragma once

#include <array>
#include <cstdint>

/// @brief DualSenseへのフィードバック送信を管理する。
/// @details USB（レポート0x02）を優先し、Bluetooth（レポート0x31＋CRC）にも
///          対応する。状態が変わったときだけ送信し、終了時に効果を解除する。
class DualSenseFeedback {
public:
    DualSenseFeedback() = default;
    ~DualSenseFeedback();

    DualSenseFeedback(const DualSenseFeedback&) = delete;
    DualSenseFeedback& operator=(const DualSenseFeedback&) = delete;

    /// @brief 戦闘状態に合わせてトリガー抵抗を更新する。
    /// @param deltaTime 前フレームからの秒数。
    /// @param isAiming 構え中か（R2に引き金の抵抗、L2に構えの抵抗）。
    /// @param isCoinSlowMotion コイン構えのスローモーション中か（L2を強める）。
    /// @param isReloading リロード中か（R2の抵抗を抜いて軽くする）。
    /// @param isMagazineEmpty 弾切れか（R2の抵抗を抜いて空撃ちの軽さにする）。
    void Update(float deltaTime, bool isAiming, bool isCoinSlowMotion,
                bool isReloading, bool isMagazineEmpty);

    /// @brief 射撃の瞬間のクリック感と軽い振動を出す。
    void PulseShoot();
    /// @brief ジャスト成功時の強い振動を出す。
    void PulseJust();
    /// @brief 被弾時の振動を出す。
    void PulseDamage();
    /// @brief 足音の微振動を出す。左右の足でモーターの偏りを変える。
    /// @param strength 強さ。0〜255。
    /// @param seconds 長さ（秒）。
    /// @param isLeftFoot 左足か。左足は左モーター寄り、右足は右寄り。
    /// @param isDoublePulse 格子などでの二度打ち（短い反響）を付けるか。
    void PulseFootstep(int strength, float seconds, bool isLeftFoot,
                       bool isDoublePulse);
    /// @brief コイン投げの振動を出す。枚数が増えるほど段階的に
    ///        強く・長く・低く（左右モーターを均して重く）なる。
    /// @param coinCount 投げた枚数。1〜5。
    /// @param scale 強さ倍率。0で無効。
    void PulseCoinThrow(int coinCount, float scale);

    /// @brief トリガー効果と振動を解除してデバイスを閉じる。
    void Shutdown();

    /// @brief DualSenseへ接続できているか。
    bool IsConnected() const { return deviceHandle_ != nullptr; }

private:
    /// @brief DualSenseを探して開く。見つからなければ何もしない。
    void TryOpenDevice();
    /// @brief 現在の希望状態を出力レポートとして送る。変化が無ければ送らない。
    void SendIfChanged(bool force = false);
    /// @brief デバイスを閉じる。
    void CloseDevice();

    void* deviceHandle_ = nullptr; ///< HIDデバイスのハンドル（HANDLE）。
    void* writeEvent_ = nullptr;   ///< 非同期書き込み完了イベント。
    int outputReportLength_ = 48;  ///< USBは48、Bluetoothは78。
    bool isBluetooth_ = false;
    unsigned int sequence_ = 0;    ///< Bluetoothレポートの連番。
    float retryTimerSeconds_ = 0.0f;

    bool isAiming_ = false;
    bool isCoinSlowMotion_ = false;
    bool isReloading_ = false;
    bool isMagazineEmpty_ = false;
    float shootPulseSeconds_ = 0.0f;
    float rumbleSeconds_ = 0.0f;
    int rumbleStrength_ = 0;      ///< 0〜255。左右共通の基準。
    int rumbleLeftStrength_ = 0;  ///< 左モーター。0〜255。
    int rumbleRightStrength_ = 0; ///< 右モーター。0〜255。
    // 足音・コインの反響（短い二度打ち）。タイマーが切れたら出す。
    float echoTimerSeconds_ = 0.0f;
    int echoLeftStrength_ = 0;
    int echoRightStrength_ = 0;
    float echoSeconds_ = 0.0f;

    std::array<std::uint8_t, 47> lastSentPayload_{};
    bool hasSentPayload_ = false;
};
