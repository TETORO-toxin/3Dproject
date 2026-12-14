/// @file DualSenseFeedback.cpp
/// @brief DualSenseのアダプティブトリガーと振動をHID出力レポートで制御する。

#include "DualSenseFeedback.h"

#include <algorithm>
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

void DualSenseFeedback::PulseShoot()
{
    shootPulseSeconds_ = 0.09f;
    rumbleStrength_ = std::max(rumbleStrength_, 90);
    rumbleSeconds_ = std::max(rumbleSeconds_, 0.05f);
    SendIfChanged();
}

void DualSenseFeedback::PulseJust()
{
    rumbleStrength_ = std::max(rumbleStrength_, 170);
    rumbleSeconds_ = std::max(rumbleSeconds_, 0.12f);
    SendIfChanged();
}

void DualSenseFeedback::PulseDamage()
{
    rumbleStrength_ = std::max(rumbleStrength_, 220);
    rumbleSeconds_ = std::max(rumbleSeconds_, 0.18f);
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
    if (rumbleStrength_ > 0) {
        payload[0] |= 0x01 | 0x02; // 互換振動を使う。
    }
    payload[2] = static_cast<std::uint8_t>(rumbleStrength_); // 右モーター。
    payload[3] = static_cast<std::uint8_t>(rumbleStrength_); // 左モーター。

    std::uint8_t* rightTrigger = payload.data() + 10;
    std::uint8_t* leftTrigger = payload.data() + 21;
    if (shootPulseSeconds_ > 0.0f) {
        // 射撃の瞬間は壁を強くしてクリック感を出す。
        // 壁の終わりを発射しきい値（ほぼ全押し）に合わせる。
        WriteWeaponEffect(rightTrigger, 7, 9, 8);
    } else if (isMagazineEmpty_) {
        // 弾切れは早い位置から重くして、撃てないことを指で伝える。
        WriteFeedbackEffect(rightTrigger, 1, 7);
    } else if (isReloading_) {
        WriteFeedbackEffect(rightTrigger, 2, 4);
    } else if (isAiming_) {
        // 構え中は深い位置に引き金の壁を作り、壁を押し切って
        // ほぼ全押しになった瞬間に発射する感触にする。
        WriteWeaponEffect(rightTrigger, 7, 9, 6);
    } else {
        WriteOffEffect(rightTrigger);
    }

    if (isCoinSlowMotion_) {
        // コイン構えのスロー中はL2の抵抗を強める。
        WriteFeedbackEffect(leftTrigger, 1, 6);
    } else if (isAiming_) {
        WriteFeedbackEffect(leftTrigger, 2, 4);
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
