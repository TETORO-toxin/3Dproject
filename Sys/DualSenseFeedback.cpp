/// @file DualSenseFeedback.cpp
/// @brief DualSenseのアダプティブトリガーと振動をHID出力レポートで制御する。

#include "DualSenseFeedback.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <hidsdi.h>
#include <hidpi.h>
#include <setupapi.h>

#pragma comment(lib, "hid.lib")
#pragma comment(lib, "setupapi.lib")

namespace {

/// @brief SonyのベンダーID。
constexpr unsigned short kSonyVendorId = 0x054C;
/// @brief DualSenseのプロダクトID。
constexpr unsigned short kDualSenseProductId = 0x0CE6;
/// @brief DualSense EdgeのプロダクトID。
constexpr unsigned short kDualSenseEdgeProductId = 0x0DF2;

/// @brief トリガー効果のモード。ゾーン方式（10分割）を使う。
constexpr std::uint8_t kTriggerModeOff = 0x00;
constexpr std::uint8_t kTriggerModeFeedback = 0x21; ///< 抵抗。
constexpr std::uint8_t kTriggerModeWeapon = 0x25;   ///< 引き金の壁とクリック感。

/// @brief 抵抗（Feedback）効果を11バイトのブロックへ書く。
/// @param startZone 抵抗が始まる位置。0〜9。
/// @param strength 抵抗の強さ。1〜8。
void WriteFeedbackEffect(std::uint8_t* block, int startZone, int strength)
{
    std::memset(block, 0, 11);
    block[0] = kTriggerModeFeedback;
    const int clampedStart = std::clamp(startZone, 0, 9);
    const int clampedStrength = std::clamp(strength, 1, 8);
    unsigned int zoneMask = 0;
    unsigned int packedStrengths = 0;
    for (int zone = clampedStart; zone < 10; ++zone) {
        zoneMask |= 1u << zone;
        packedStrengths |=
            static_cast<unsigned int>(clampedStrength - 1) << (zone * 3);
    }
    block[1] = static_cast<std::uint8_t>(zoneMask & 0xffu);
    block[2] = static_cast<std::uint8_t>((zoneMask >> 8) & 0xffu);
    block[3] = static_cast<std::uint8_t>(packedStrengths & 0xffu);
    block[4] = static_cast<std::uint8_t>((packedStrengths >> 8) & 0xffu);
    block[5] = static_cast<std::uint8_t>((packedStrengths >> 16) & 0xffu);
    block[6] = static_cast<std::uint8_t>((packedStrengths >> 24) & 0xffu);
}

/// @brief 引き金（Weapon）効果を11バイトのブロックへ書く。
/// @param startZone 壁が始まる位置。0〜8。
/// @param endZone 壁を越える位置。startZoneより後ろ、9以下。
/// @param strength 壁の強さ。1〜8。
void WriteWeaponEffect(std::uint8_t* block, int startZone, int endZone,
                       int strength)
{
    std::memset(block, 0, 11);
    block[0] = kTriggerModeWeapon;
    const int clampedStart = std::clamp(startZone, 0, 8);
    const int clampedEnd = std::clamp(endZone, clampedStart + 1, 9);
    const unsigned int zoneMask =
        (1u << clampedStart) | (1u << clampedEnd);
    block[1] = static_cast<std::uint8_t>(zoneMask & 0xffu);
    block[2] = static_cast<std::uint8_t>((zoneMask >> 8) & 0xffu);
    block[3] = static_cast<std::uint8_t>(std::clamp(strength, 1, 8) - 1);
}

/// @brief 効果なしを11バイトのブロックへ書く。
void WriteOffEffect(std::uint8_t* block)
{
    std::memset(block, 0, 11);
    block[0] = kTriggerModeOff;
}

/// @brief Bluetoothレポート末尾のCRC-32を計算する。
/// @details 先頭に0xA2を付けた列に対する通常のCRC-32（反転あり）。
unsigned int ComputeBluetoothCrc(const std::uint8_t* report, size_t length)
{
    unsigned int crc = 0xffffffffu;
    const auto update = [&crc](std::uint8_t byte) {
        crc ^= byte;
        for (int bit = 0; bit < 8; ++bit) {
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
        }
    };
    update(0xa2);
    for (size_t index = 0; index < length; ++index) {
        update(report[index]);
    }
    return crc ^ 0xffffffffu;
}

} // namespace

DualSenseFeedback::~DualSenseFeedback()
{
    Shutdown();
}

void DualSenseFeedback::Update(float deltaTime, bool isAiming,
                               bool isCoinSlowMotion, bool isReloading,
                               bool isMagazineEmpty)
{
    isAiming_ = isAiming;
    isCoinSlowMotion_ = isCoinSlowMotion;
    isReloading_ = isReloading;
    isMagazineEmpty_ = isMagazineEmpty;

    if (shootPulseSeconds_ > 0.0f) {
        shootPulseSeconds_ = std::max(0.0f, shootPulseSeconds_ - deltaTime);
    }
    if (rumbleSeconds_ > 0.0f) {
        rumbleSeconds_ = std::max(0.0f, rumbleSeconds_ - deltaTime);
        if (rumbleSeconds_ <= 0.0f) {
            rumbleStrength_ = 0;
            rumbleLeftStrength_ = 0;
            rumbleRightStrength_ = 0;
        }
    }
    if (echoTimerSeconds_ > 0.0f) {
        echoTimerSeconds_ -= deltaTime;
        if (echoTimerSeconds_ <= 0.0f &&
            (echoLeftStrength_ > 0 || echoRightStrength_ > 0)) {
            // 反響は元の振動より弱い場合だけ重ねる。
            if (echoLeftStrength_ > rumbleLeftStrength_ ||
                echoRightStrength_ > rumbleRightStrength_) {
                rumbleLeftStrength_ =
                    std::max(rumbleLeftStrength_, echoLeftStrength_);
                rumbleRightStrength_ =
                    std::max(rumbleRightStrength_, echoRightStrength_);
                rumbleStrength_ =
                    std::max(rumbleLeftStrength_, rumbleRightStrength_);
                rumbleSeconds_ = std::max(rumbleSeconds_, echoSeconds_);
            }
            echoLeftStrength_ = 0;
            echoRightStrength_ = 0;
            echoSeconds_ = 0.0f;
        }
    }

    if (footstepWaveform_.isActive) {
        footstepWaveform_.elapsedSeconds += deltaTime;
        if (footstepWaveform_.elapsedSeconds >=
            footstepWaveform_.durationSeconds) {
            StopFootstepWaveform();
        } else {
            ApplyFootstepWaveform();
        }
    }

    if (deviceHandle_ == nullptr) {
        retryTimerSeconds_ -= deltaTime;
        if (retryTimerSeconds_ <= 0.0f) {
            retryTimerSeconds_ = 2.0f;
            TryOpenDevice();
        }
        return;
    }
    SendIfChanged();
}

void DualSenseFeedback::SetSettings(float triggerStiffness,
                                    bool vibrationEnabled,
                                    float vibrationGain)
{
    triggerStiffness_ = std::clamp(triggerStiffness, 0.0f, 3.0f);
    vibrationEnabled_ = vibrationEnabled;
    vibrationGain_ = std::clamp(vibrationGain, 0.0f, 2.0f);
    if (!vibrationEnabled_ || vibrationGain_ <= 0.0f) {
        // オフにした瞬間に残っている振動も止める。
        rumbleSeconds_ = 0.0f;
        rumbleStrength_ = 0;
        rumbleLeftStrength_ = 0;
        rumbleRightStrength_ = 0;
        echoTimerSeconds_ = 0.0f;
        echoLeftStrength_ = 0;
        echoRightStrength_ = 0;
        StopFootstepWaveform();
    }
    SendIfChanged();
}

namespace {
/// @brief 振動の基準強さへ全体ゲインを掛ける。
int ScaleRumble(int strength, bool enabled, float gain)
{
    if (!enabled || gain <= 0.0f) {
        return 0;
    }
    return std::clamp(
        static_cast<int>(std::lround(static_cast<float>(strength) * gain)),
        0, 255);
}
} // namespace

void DualSenseFeedback::PulseShoot()
{
    StopFootstepWaveform();
    shootPulseSeconds_ = 0.09f;
    const int scaled = ScaleRumble(90, vibrationEnabled_, vibrationGain_);
    if (scaled <= 0 && 90 != 90) {
        SendIfChanged();
        return;
    }
    rumbleStrength_ = std::max(rumbleStrength_, scaled);
    rumbleLeftStrength_ = std::max(rumbleLeftStrength_, scaled);
    rumbleRightStrength_ = std::max(rumbleRightStrength_, scaled);
    rumbleSeconds_ = std::max(rumbleSeconds_, 0.05f);
    SendIfChanged();
}

void DualSenseFeedback::PulseJust()
{
    StopFootstepWaveform();
    const int scaled = ScaleRumble(170, vibrationEnabled_, vibrationGain_);
    if (scaled <= 0 && 170 != 90) {
        SendIfChanged();
        return;
    }
    rumbleStrength_ = std::max(rumbleStrength_, scaled);
    rumbleLeftStrength_ = std::max(rumbleLeftStrength_, scaled);
    rumbleRightStrength_ = std::max(rumbleRightStrength_, scaled);
    rumbleSeconds_ = std::max(rumbleSeconds_, 0.12f);
    SendIfChanged();
}

void DualSenseFeedback::PulseDamage()
{
    StopFootstepWaveform();
    const int scaled = ScaleRumble(220, vibrationEnabled_, vibrationGain_);
    if (scaled <= 0 && 220 != 90) {
        SendIfChanged();
        return;
    }
    rumbleStrength_ = std::max(rumbleStrength_, scaled);
    rumbleLeftStrength_ = std::max(rumbleLeftStrength_, scaled);
    rumbleRightStrength_ = std::max(rumbleRightStrength_, scaled);
    rumbleSeconds_ = std::max(rumbleSeconds_, 0.18f);
    SendIfChanged();
}

void DualSenseFeedback::PulseFootstep(FootstepSurface surface,
                                      float intensity, bool isLeftFoot)
{
    const float clampedIntensity =
        vibrationEnabled_
            ? std::clamp(intensity * vibrationGain_, 0.0f, 4.0f)
            : 0.0f;
    if (clampedIntensity <= 0.0f) {
        return;
    }
    // 被弾・ジャスト等の強い振動中は足音を重ねない。
    if (rumbleStrength_ >= 60 && rumbleSeconds_ > 0.02f) {
        return;
    }
    // 材質ごとの波形。回数や間隔ではなく、低周波側（左モーター）と
    // 高周波側（右モーター）の比率・立ち上がり・減衰・質感変調で
    // 材質を描き分ける。ピークは従来の単発パルスの半分以下に抑え、
    // 歩行中はかすかに伝わる程度にする。
    FootstepWaveform waveform{};
    waveform.isActive = true;
    waveform.isLeftFoot = isLeftFoot;
    switch (surface) {
    case FootstepSurface::Concrete:
        // 鈍く短い「ドス」。低周波が支配的で、立ち上がりも緩やか。
        waveform.durationSeconds = 0.085f;
        waveform.attackSeconds = 0.014f;
        waveform.decayExponent = 1.8f;
        waveform.peakLow = 38.0f;
        waveform.peakHigh = 5.0f;
        break;
    case FootstepSurface::MetalPlate:
        // 鋭い「カツン」と金属の余韻。高周波が支配的で、少し遅れて
        // 小さな山（共鳴）がもう一度来る。
        waveform.durationSeconds = 0.16f;
        waveform.attackSeconds = 0.003f;
        waveform.decayExponent = 1.4f;
        waveform.peakLow = 8.0f;
        waveform.peakHigh = 42.0f;
        waveform.resonanceDelaySeconds = 0.065f;
        waveform.resonanceRate = 0.35f;
        break;
    case FootstepSurface::DarkMetal:
        // 重く響く金属。低〜中域で、余韻は金属床より低く長い。
        waveform.durationSeconds = 0.14f;
        waveform.attackSeconds = 0.008f;
        waveform.decayExponent = 1.6f;
        waveform.peakLow = 32.0f;
        waveform.peakHigh = 20.0f;
        waveform.resonanceDelaySeconds = 0.08f;
        waveform.resonanceRate = 0.22f;
        break;
    case FootstepSurface::RustMetal:
        // 中域で少し荒い。2つの速さの変調を重ねて不規則なザラつきにする。
        waveform.durationSeconds = 0.12f;
        waveform.attackSeconds = 0.006f;
        waveform.decayExponent = 1.6f;
        waveform.peakLow = 20.0f;
        waveform.peakHigh = 28.0f;
        // フレーム更新で潰れない速さにし、副変調と重ねて不規則にする。
        waveform.textureRateHz = 13.0f;
        waveform.textureDepth = 0.5f;
        break;
    case FootstepSurface::Grate:
        // 高周波の細かいザラつき。短い山が連続する変調で格子を表す。
        waveform.durationSeconds = 0.13f;
        waveform.attackSeconds = 0.004f;
        waveform.decayExponent = 1.2f;
        waveform.peakLow = 5.0f;
        waveform.peakHigh = 36.0f;
        // フレーム更新でも山と谷が残る速さで細かく刻む。
        waveform.textureRateHz = 21.0f;
        waveform.textureDepth = 0.8f;
        break;
    case FootstepSurface::Slope:
        // 立ち上がりが遅く長引く。時間とともに高周波側へ寄って
        // 滑っていく感じにする。
        waveform.durationSeconds = 0.20f;
        waveform.attackSeconds = 0.04f;
        waveform.decayExponent = 1.3f;
        waveform.peakLow = 30.0f;
        waveform.peakHigh = 15.0f;
        waveform.slideRate = 0.5f;
        break;
    }
    waveform.peakLow *= clampedIntensity;
    waveform.peakHigh *= clampedIntensity;
    footstepWaveform_ = waveform;
    ApplyFootstepWaveform();
    SendIfChanged();
}

void DualSenseFeedback::ApplyFootstepWaveform()
{
    const FootstepWaveform& waveform = footstepWaveform_;
    if (!waveform.isActive) {
        footstepLowStrength_ = 0;
        footstepHighStrength_ = 0;
        return;
    }
    // フレームの合間の山を取りこぼさないよう、半フレーム先を標本にする。
    // これで金属の鋭い立ち上がりとコンクリートの鈍さが初回から分かれる。
    const float time = std::min(waveform.elapsedSeconds + 0.008f,
                                waveform.durationSeconds);
    float envelope = 0.0f;
    if (time < waveform.attackSeconds) {
        envelope = std::pow(time / waveform.attackSeconds, 0.7f);
    } else {
        const float decayTime = std::max(
            waveform.durationSeconds - waveform.attackSeconds, 0.001f);
        const float progress =
            std::clamp((time - waveform.attackSeconds) / decayTime,
                       0.0f, 1.0f);
        envelope = std::pow(1.0f - progress, waveform.decayExponent);
    }
    if (waveform.resonanceDelaySeconds > 0.0f) {
        // 金属の余韻。遅れて来る小さな山をガウス型で重ねる。
        const float offset = time - waveform.resonanceDelaySeconds;
        const float width = 0.018f;
        envelope += waveform.resonanceRate *
                    std::exp(-(offset * offset) / (2.0f * width * width));
    }
    float texture = 1.0f;
    if (waveform.textureRateHz > 0.0f && waveform.textureDepth > 0.0f) {
        // 質感の振幅変調。グレーチングは規則的な細かい山、
        // 錆びた金属は別の速さを重ねて不規則にする。
        constexpr float kTwoPi = 6.2831853f;
        const float mainPulse = 0.5f + 0.5f * std::sin(
            kTwoPi * waveform.textureRateHz * time + 1.5707963f);
        float pulse = mainPulse * mainPulse;
        if (waveform.textureRateHz < 16.0f) {
            const float subPulse = 0.5f + 0.5f * std::sin(
                kTwoPi * waveform.textureRateHz * 1.53f * time + 0.7f);
            pulse = 0.65f * pulse + 0.35f * subPulse;
        }
        texture = (1.0f - waveform.textureDepth) +
                  waveform.textureDepth * pulse;
    }
    const float progress = waveform.durationSeconds > 0.0f
        ? std::clamp(time / waveform.durationSeconds, 0.0f, 1.0f)
        : 1.0f;
    float low = waveform.peakLow * envelope * texture *
                (1.0f - 0.3f * waveform.slideRate * progress);
    float high = waveform.peakHigh * envelope * texture *
                 (1.0f + waveform.slideRate * progress);
    // 左右の足の偏りは控えめに。材質の比率を崩さない範囲に留める。
    if (waveform.isLeftFoot) {
        low *= 1.07f;
        high *= 0.96f;
    } else {
        low *= 0.96f;
        high *= 1.07f;
    }
    footstepLowStrength_ =
        std::clamp(static_cast<int>(std::lround(low)), 0, 255);
    footstepHighStrength_ =
        std::clamp(static_cast<int>(std::lround(high)), 0, 255);
}

void DualSenseFeedback::StopFootstepWaveform()
{
    footstepWaveform_.isActive = false;
    footstepLowStrength_ = 0;
    footstepHighStrength_ = 0;
}

void DualSenseFeedback::PulseCoinThrow(int coinCount, float scale)
{
    const int count = std::clamp(coinCount, 1, 5);
    const float clampedScale =
        vibrationEnabled_
            ? std::clamp(scale * vibrationGain_, 0.0f, 3.0f)
            : 0.0f;
    if (clampedScale <= 0.0f) {
        return;
    }
    // 枚数ごとの段階カーブ。1枚は軽い金属的なチリッ、枚数が増えるほど
    // 強さ・長さ・低さ（左右を均した重い振動と反響）が段々と増す。
    // ジャスト連鎖（強く短い均一振動）とは波形で区別する。
    static constexpr int kStrength[5] = {55, 80, 110, 145, 185};
    static constexpr float kSeconds[5] = {0.035f, 0.05f, 0.07f, 0.095f, 0.13f};
    // 低さの目安。左右モーターの均し具合（反対側の割合）で表す。
    static constexpr int kBalancePercent[5] = {35, 50, 65, 80, 95};
    const int index = count - 1;
    const int strength = std::clamp(
        static_cast<int>(kStrength[index] * clampedScale), 0, 255);
    if (strength <= 0) {
        return;
    }
    // 被弾等の強い振動中はそちらを優先する。
    if (rumbleStrength_ > strength && rumbleSeconds_ > 0.05f) {
        return;
    }
    StopFootstepWaveform();
    const int subSide = strength * kBalancePercent[index] / 100;
    // コインは左手から投げるため左寄りから始め、枚数で均していく。
    rumbleLeftStrength_ = strength;
    rumbleRightStrength_ = subSide;
    rumbleStrength_ = strength;
    rumbleSeconds_ = std::max(rumbleSeconds_, kSeconds[index]);
    if (count >= 2) {
        // 金属の余韻。枚数が多いほど遅く・強く反響させる。
        echoTimerSeconds_ = 0.03f + 0.012f * static_cast<float>(index);
        echoLeftStrength_ = strength * (30 + index * 10) / 100;
        echoRightStrength_ = echoLeftStrength_ * kBalancePercent[index] / 100;
        echoSeconds_ = kSeconds[index] * 0.9f;
    }
    SendIfChanged();
}

void DualSenseFeedback::Shutdown()
{
    if (deviceHandle_ == nullptr) {
        return;
    }
    // 終了時に抵抗と振動が残らないよう、効果なしを送ってから閉じる。
    isAiming_ = false;
    isCoinSlowMotion_ = false;
    isReloading_ = false;
    isMagazineEmpty_ = false;
    shootPulseSeconds_ = 0.0f;
    rumbleSeconds_ = 0.0f;
    rumbleStrength_ = 0;
    rumbleLeftStrength_ = 0;
    rumbleRightStrength_ = 0;
    echoTimerSeconds_ = 0.0f;
    echoLeftStrength_ = 0;
    echoRightStrength_ = 0;
    echoSeconds_ = 0.0f;
    StopFootstepWaveform();
    SendIfChanged(true);
    CloseDevice();
}

void DualSenseFeedback::TryOpenDevice()
{
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO deviceInfoSet = SetupDiGetClassDevsW(
        &hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (deviceInfoSet == INVALID_HANDLE_VALUE) {
        return;
    }

    SP_DEVICE_INTERFACE_DATA interfaceData{};
    interfaceData.cbSize = sizeof(interfaceData);
    for (DWORD index = 0;
         SetupDiEnumDeviceInterfaces(deviceInfoSet, nullptr, &hidGuid, index,
                                     &interfaceData);
         ++index) {
        DWORD requiredSize = 0;
        SetupDiGetDeviceInterfaceDetailW(deviceInfoSet, &interfaceData,
                                         nullptr, 0, &requiredSize, nullptr);
        if (requiredSize == 0) {
            continue;
        }
        std::vector<std::uint8_t> detailBuffer(requiredSize);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(
            detailBuffer.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(deviceInfoSet, &interfaceData,
                                              detail, requiredSize, nullptr,
                                              nullptr)) {
            continue;
        }
        HANDLE handle = CreateFileW(
            detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
            FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
            FILE_FLAG_OVERLAPPED, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            continue;
        }
        HIDD_ATTRIBUTES attributes{};
        attributes.Size = sizeof(attributes);
        const bool isDualSense =
            HidD_GetAttributes(handle, &attributes) &&
            attributes.VendorID == kSonyVendorId &&
            (attributes.ProductID == kDualSenseProductId ||
             attributes.ProductID == kDualSenseEdgeProductId);
        if (!isDualSense) {
            CloseHandle(handle);
            continue;
        }
        // 出力レポート長でUSB（48）とBluetooth（78）を見分ける。
        outputReportLength_ = 48;
        isBluetooth_ = false;
        PHIDP_PREPARSED_DATA preparsedData = nullptr;
        if (HidD_GetPreparsedData(handle, &preparsedData)) {
            HIDP_CAPS caps{};
            if (HidP_GetCaps(preparsedData, &caps) == HIDP_STATUS_SUCCESS &&
                caps.OutputReportByteLength > 0) {
                outputReportLength_ = caps.OutputReportByteLength;
                isBluetooth_ = outputReportLength_ >= 78;
            }
            HidD_FreePreparsedData(preparsedData);
        }
        deviceHandle_ = handle;
        writeEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        hasSentPayload_ = false;
        break;
    }
    SetupDiDestroyDeviceInfoList(deviceInfoSet);
    if (deviceHandle_ != nullptr) {
        SendIfChanged(true);
    }
}

void DualSenseFeedback::SendIfChanged(bool force)
{
    if (deviceHandle_ == nullptr) {
        return;
    }

    // 共通ペイロード47バイト。先頭2バイトが有効化フラグで、
    // ライトバー等には触れないため第2フラグは0のままにする。
    std::array<std::uint8_t, 47> payload{};
    payload[0] = 0x04 | 0x08; // R2／L2トリガー効果を適用。
    // 右モーターは高周波側、左モーターは低周波側。足音波形と
    // 射撃・被弾等の振動はモーターごとに大きい方を採る。
    const int highStrength =
        std::max(rumbleRightStrength_, footstepHighStrength_);
    const int lowStrength =
        std::max(rumbleLeftStrength_, footstepLowStrength_);
    if (highStrength > 0 || lowStrength > 0) {
        payload[0] |= 0x01 | 0x02; // 互換振動を使う。
    }
    payload[2] = static_cast<std::uint8_t>(highStrength); // 右（高周波）。
    payload[3] = static_cast<std::uint8_t>(lowStrength);  // 左（低周波）。

    std::uint8_t* rightTrigger = payload.data() + 10;
    std::uint8_t* leftTrigger = payload.data() + 21;
    const auto scaledStrength = [this](int strength) {
        return std::clamp(static_cast<int>(std::lround(
                              static_cast<float>(strength) *
                              triggerStiffness_)),
                          0, 8);
    };
    // 硬さ1.6が標準。強さは上限8で頭打ちになるため、硬さを上げる分は
    // 抵抗の開始位置を手前へ広げて、重い引きが長く続く感触にする。
    // 壁の終わりは発射しきい値側へ固定する。
    const int rightWallStartZone =
        triggerStiffness_ >= 2.4f
            ? 4
            : (triggerStiffness_ >= 1.9f
                   ? 5
                   : (triggerStiffness_ >= 1.4f ? 6 : 7));
    const int leftAimStartZone = triggerStiffness_ >= 1.5f ? 1 : 2;
    const int leftCoinSlowStartZone = triggerStiffness_ >= 1.5f ? 0 : 1;
    if (triggerStiffness_ <= 0.0f) {
        WriteOffEffect(rightTrigger);
    } else if (isMagazineEmpty_ || isReloading_) {
        // 撃ち終わり・弾切れとリロード中は抵抗を抜いて軽くし、
        // 空撃ちの軽さで撃てない状態を指へ伝える。
        WriteOffEffect(rightTrigger);
    } else if (shootPulseSeconds_ > 0.0f) {
        // 射撃の瞬間は壁を強くしてクリック感を出す。
        // 壁の終わりを発射しきい値（ほぼ全押し）に合わせる。
        WriteWeaponEffect(rightTrigger, rightWallStartZone, 9,
                          scaledStrength(8));
    } else if (isAiming_) {
        // 構え中は深い位置に引き金の壁を作り、壁を押し切って
        // ほぼ全押しになった瞬間に発射する感触にする。
        WriteWeaponEffect(rightTrigger, rightWallStartZone, 9,
                          scaledStrength(7));
    } else {
        WriteOffEffect(rightTrigger);
    }

    if (triggerStiffness_ <= 0.0f) {
        WriteOffEffect(leftTrigger);
    } else if (isCoinSlowMotion_) {
        // コイン構えのスロー中はL2の抵抗を強める。
        WriteFeedbackEffect(leftTrigger, leftCoinSlowStartZone,
                            scaledStrength(6));
    } else if (isAiming_) {
        WriteFeedbackEffect(leftTrigger, leftAimStartZone,
                            scaledStrength(4));
    } else {
        WriteOffEffect(leftTrigger);
    }

    if (!force && hasSentPayload_ && payload == lastSentPayload_) {
        return;
    }

    std::vector<std::uint8_t> report(
        static_cast<size_t>(std::max(outputReportLength_, 48)), 0);
    if (isBluetooth_) {
        report[0] = 0x31;
        report[1] = static_cast<std::uint8_t>((sequence_ & 0x0fu) << 4);
        sequence_ = (sequence_ + 1) & 0x0fu;
        report[2] = 0x10;
        std::memcpy(report.data() + 3, payload.data(), payload.size());
        const unsigned int crc = ComputeBluetoothCrc(report.data(), 74);
        report[74] = static_cast<std::uint8_t>(crc & 0xffu);
        report[75] = static_cast<std::uint8_t>((crc >> 8) & 0xffu);
        report[76] = static_cast<std::uint8_t>((crc >> 16) & 0xffu);
        report[77] = static_cast<std::uint8_t>((crc >> 24) & 0xffu);
    } else {
        report[0] = 0x02;
        std::memcpy(report.data() + 1, payload.data(), payload.size());
    }

    OVERLAPPED overlapped{};
    overlapped.hEvent = static_cast<HANDLE>(writeEvent_);
    if (overlapped.hEvent != nullptr) {
        ResetEvent(overlapped.hEvent);
    }
    DWORD written = 0;
    const BOOL started = WriteFile(static_cast<HANDLE>(deviceHandle_),
                                   report.data(),
                                   static_cast<DWORD>(report.size()),
                                   &written, &overlapped);
    if (!started) {
        if (GetLastError() == ERROR_IO_PENDING &&
            overlapped.hEvent != nullptr) {
            // 送信でゲームを止めない。終わらなければ打ち切る。
            if (WaitForSingleObject(overlapped.hEvent, 20) != WAIT_OBJECT_0) {
                CancelIoEx(static_cast<HANDLE>(deviceHandle_), &overlapped);
                CloseDevice();
                return;
            }
        } else {
            // 切断されたら閉じて、再接続の探索に戻る。
            CloseDevice();
            return;
        }
    }
    lastSentPayload_ = payload;
    hasSentPayload_ = true;
}

void DualSenseFeedback::CloseDevice()
{
    if (writeEvent_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(writeEvent_));
        writeEvent_ = nullptr;
    }
    if (deviceHandle_ != nullptr) {
        CloseHandle(static_cast<HANDLE>(deviceHandle_));
        deviceHandle_ = nullptr;
    }
    hasSentPayload_ = false;
    retryTimerSeconds_ = 2.0f;
}
