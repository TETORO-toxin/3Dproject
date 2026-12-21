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

    /// @brief エディタのコントローラー設定を反映する。
    /// @param triggerStiffness トリガーの硬さ。0〜3、0で抵抗なし、1.6が標準、3が最大。
    /// @param vibrationEnabled 振動全体のオン／オフ。
    /// @param vibrationGain 振動全体のゲイン。個別倍率に掛かる。
    void SetSettings(float triggerStiffness, bool vibrationEnabled,
                     float vibrationGain);

    /// @brief 射撃の瞬間のクリック感と軽い振動を出す。
    void PulseShoot();
    /// @brief ジャスト成功時の強い振動を出す。
    void PulseJust();
    /// @brief 被弾時の振動を出す。
    void PulseDamage();
    /// @brief 足元の材質。足音振動の波形（モーター比率・立ち上がり・
    ///        減衰・質感）を切り替えるために使う。
    enum class FootstepSurface {
        Concrete,   ///< コンクリート。低周波寄りで鈍く短い。
        MetalPlate, ///< 金属床。高周波寄りで鋭く、余韻が残る。
        DarkMetal,  ///< 暗い金属。低〜中域で重く響く。
        RustMetal,  ///< 錆びた金属。中域で少し荒い質感。
        Grate,      ///< グレーチング。高周波の細かいザラつき。
        Slope,      ///< スロープ。立ち上がりが遅く滑るように長引く。
    };

    /// @brief 材質ごとの波形で足音の微振動を再生する。
    /// @details 単発パルスではなく、Updateのたびに経過時間から
    ///          低周波側（左モーター）と高周波側（右モーター）の
    ///          強さを計算して送るため、材質の質感が指に伝わる。
    /// @param surface 足元の材質。
    /// @param intensity 強さ倍率。歩行は1前後、着地は大きめ。
    ///                  エディタ設定の倍率もここへ含める。
    /// @param isLeftFoot 左足か。偏りは控えめに付ける。
    void PulseFootstep(FootstepSurface surface, float intensity,
                       bool isLeftFoot);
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
    /// @brief 足音波形の現在のモーター強さを経過時間から計算する。
    void ApplyFootstepWaveform();
    /// @brief 足音波形の再生を止める（強い振動に上書きされるとき等）。
    void StopFootstepWaveform();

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

    float triggerStiffness_ = 1.6f;
    bool vibrationEnabled_ = true;
    float vibrationGain_ = 1.0f;
    bool isAiming_ = false;
    bool isCoinSlowMotion_ = false;
    bool isReloading_ = false;
    bool isMagazineEmpty_ = false;
    float shootPulseSeconds_ = 0.0f;
    float rumbleSeconds_ = 0.0f;
    int rumbleStrength_ = 0;      ///< 0〜255。左右共通の基準。
    int rumbleLeftStrength_ = 0;  ///< 左モーター。0〜255。
    int rumbleRightStrength_ = 0; ///< 右モーター。0〜255。
    // コインの反響（短い二度打ち）。タイマーが切れたら出す。
    float echoTimerSeconds_ = 0.0f;
    int echoLeftStrength_ = 0;
    int echoRightStrength_ = 0;
    float echoSeconds_ = 0.0f;

    // 足音波形の再生状態。材質ごとの波形パラメータと経過時間を持つ。
    struct FootstepWaveform {
        bool isActive = false;
        float elapsedSeconds = 0.0f;
        float durationSeconds = 0.0f;
        float attackSeconds = 0.01f;   ///< ピークまでの立ち上がり。
        float decayExponent = 2.0f;    ///< 減衰の鋭さ。大きいほど速く消える。
        float peakLow = 0.0f;          ///< 低周波側（左）のピーク。0〜255。
        float peakHigh = 0.0f;         ///< 高周波側（右）のピーク。0〜255。
        float textureRateHz = 0.0f;    ///< 質感の細かい振幅変調の速さ。0で無し。
        float textureDepth = 0.0f;     ///< 質感変調の深さ。0〜1。
        float resonanceDelaySeconds = 0.0f; ///< 余韻の山が来る時刻。0で無し。
        float resonanceRate = 0.0f;    ///< 余韻の山の高さ（ピーク比）。
        float slideRate = 0.0f;        ///< 時間とともに高周波側へ寄る割合。
        bool isLeftFoot = true;
    };
    FootstepWaveform footstepWaveform_{};
    int footstepLowStrength_ = 0;  ///< 波形から計算した現在の低周波側。
    int footstepHighStrength_ = 0; ///< 波形から計算した現在の高周波側。

    std::array<std::uint8_t, 47> lastSentPayload_{};
    bool hasSentPayload_ = false;
};
