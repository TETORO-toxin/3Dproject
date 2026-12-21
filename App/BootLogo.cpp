/// @file BootLogo.cpp
/// @brief 起動ロゴアニメーションの実装。

#include "BootLogo.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <vector>

#include "../Sys/AudioManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/TuningConfig.h"
#include "DxLib.h"
#include "TitleLogoImage.h"

namespace {

/// @brief Base64文字列をバイト列へ戻す。失敗時は空を返す。
std::vector<std::uint8_t> DecodeBase64(const char* text)
{
    std::vector<std::uint8_t> bytes;
    if (text == nullptr) {
        return bytes;
    }
    int accumulator = 0;
    int bitCount = 0;
    for (const char* cursor = text; *cursor != '\0'; ++cursor) {
        const char character = *cursor;
        int value = -1;
        if (character >= 'A' && character <= 'Z') {
            value = character - 'A';
        } else if (character >= 'a' && character <= 'z') {
            value = character - 'a' + 26;
        } else if (character >= '0' && character <= '9') {
            value = character - '0' + 52;
        } else if (character == '+') {
            value = 62;
        } else if (character == '/') {
            value = 63;
        } else if (character == '=') {
            break;
        } else {
            return {};
        }
        accumulator = (accumulator << 6) | value;
        bitCount += 6;
        if (bitCount >= 8) {
            bitCount -= 8;
            bytes.push_back(static_cast<std::uint8_t>(
                (accumulator >> bitCount) & 0xFF));
        }
    }
    return bytes;
}

/// @brief ゲーム本体へ埋め込んだロゴ画像を読み込む。失敗時は-1。
int LoadEmbeddedLogoGraph()
{
    const std::vector<std::uint8_t> png =
        DecodeBase64(TitleLogoImage::kPngBase64);
    if (png.empty() ||
        static_cast<int>(png.size()) != TitleLogoImage::kPngByteCount) {
        return -1;
    }
    return CreateGraphFromMem(png.data(), static_cast<int>(png.size()));
}

/// @brief 0.0〜1.0へ収める。
float ClampRate(float rate)
{
    return std::clamp(rate, 0.0f, 1.0f);
}

/// @brief なめらかに立ち上がる補間率。
float SmoothRate(float rate)
{
    const float clamped = ClampRate(rate);
    return clamped * clamped * (3.0f - 2.0f * clamped);
}

/// @brief コインが跳ねる節目（ロゴ矩形に対する相対位置）。
/// @details 左下から入り、ロゴの上辺と右辺をなぞって中央へ戻る。
///          x/yはロゴ中心からの相対値で、幅・高さの半分を1.0とする。
struct CoinWaypoint {
    float x;
    float y;
    float timeRate; ///< アニメーション全体に対する到達時刻の割合。
};

constexpr std::array<CoinWaypoint, 7> kCoinWaypoints = {{
    {-1.35f, 0.85f, 0.00f},
    {-0.95f, -0.55f, 0.16f},
    {-0.35f, -0.85f, 0.30f},
    {0.30f, -0.80f, 0.44f},
    {0.95f, -0.45f, 0.57f},
    {1.10f, 0.55f, 0.68f},
    {0.00f, 0.00f, 0.80f},
}};

/// @brief 時刻の割合からコイン位置（相対値）を求める。
/// @details 節目間は放物線でつなぎ、跳ねる動きにする。
void CoinPositionAt(float timeRate, float& outX, float& outY)
{
    if (timeRate <= kCoinWaypoints.front().timeRate) {
        outX = kCoinWaypoints.front().x;
        outY = kCoinWaypoints.front().y;
        return;
    }
    for (size_t i = 1; i < kCoinWaypoints.size(); ++i) {
        const CoinWaypoint& from = kCoinWaypoints[i - 1];
        const CoinWaypoint& to = kCoinWaypoints[i];
        if (timeRate > to.timeRate) {
            continue;
        }
        const float span = std::max(0.0001f, to.timeRate - from.timeRate);
        const float rate = ClampRate((timeRate - from.timeRate) / span);
        outX = from.x + (to.x - from.x) * rate;
        // 跳ね上がりは放物線で足す。最後の中央への戻りだけは
        // ロゴへ吸い込まれるように跳ねを弱める。
        const float hopHeight = (i + 1 == kCoinWaypoints.size()) ? 0.12f
                                                                  : 0.20f;
        outY = from.y + (to.y - from.y) * rate -
               hopHeight * 4.0f * rate * (1.0f - rate);
        return;
    }
    outX = kCoinWaypoints.back().x;
    outY = kCoinWaypoints.back().y;
}

/// @brief 節目音1件分。
struct SoundCue {
    float timeRate;
    SoundEffect effect;
    float volumeScale;
    float pitchScale;
};

constexpr std::array<SoundCue, 6> kSoundCues = {{
    {0.02f, SoundEffect::CoinThrow, 0.55f, 1.0f},
    {0.16f, SoundEffect::CoinHit, 0.50f, 1.00f},
    {0.30f, SoundEffect::CoinHit, 0.50f, 1.12f},
    {0.44f, SoundEffect::CoinHit, 0.50f, 1.25f},
    {0.57f, SoundEffect::CoinHit, 0.55f, 1.40f},
    {0.80f, SoundEffect::TitleLogoLand, 0.75f, 1.0f},
}};

} // namespace

BootLogo::~BootLogo()
{
    Release();
}

void BootLogo::Release()
{
    if (logoGraphHandle_ != -1) {
        DeleteGraph(logoGraphHandle_);
        logoGraphHandle_ = -1;
    }
}

void BootLogo::Initialize(const TuningConfig& tuningConfig,
                          AudioManager& audioManager)
{
    tuningConfig_ = &tuningConfig;
    audioManager_ = &audioManager;
    durationSeconds_ =
        std::clamp(tuningConfig.GetValues().title.bootLogoSeconds, 0.5f,
                   6.0f);
    elapsedSeconds_ = 0.0f;
    nextSoundIndex_ = 0;

    // タイトルと同じく、指定されたロゴ画像を優先し、読めなければ
    // 埋め込みロゴを使う。どちらも失敗したら文字で代替する。
    const std::string& logoPath = tuningConfig.GetValues().title.logoPath;
    logoGraphHandle_ = -1;
    if (!logoPath.empty()) {
        logoGraphHandle_ =
            LoadGraph(tuningConfig.ResolveAssetPath(logoPath).c_str());
        if (logoGraphHandle_ == -1) {
            DebugLog::Write("BootLogo: ロゴ画像を読めないため埋め込み"
                            "ロゴを使う path=%s\n",
                            logoPath.c_str());
        }
    }
    if (logoGraphHandle_ == -1) {
        logoGraphHandle_ = LoadEmbeddedLogoGraph();
        if (logoGraphHandle_ == -1) {
            DebugLog::Write("BootLogo: 埋め込みロゴも読めないため文字"
                            "タイトルを使う\n");
        }
    }
    if (logoGraphHandle_ != -1) {
        GetGraphSize(logoGraphHandle_, &logoWidth_, &logoHeight_);
    }
}

void BootLogo::Update(float deltaTime)
{
    elapsedSeconds_ += std::max(0.0f, deltaTime);
    const float timeRate = elapsedSeconds_ / durationSeconds_;
    // 節目を過ぎたら音を鳴らす。フレームが飛んでも取りこぼさないよう、
    // 過ぎた分は全て処理する。音量はAudioManager側の設定に追従する。
    while (nextSoundIndex_ < static_cast<int>(kSoundCues.size()) &&
           timeRate >= kSoundCues[static_cast<size_t>(nextSoundIndex_)]
                           .timeRate) {
        const SoundCue& cue =
            kSoundCues[static_cast<size_t>(nextSoundIndex_)];
        if (audioManager_ != nullptr) {
            audioManager_->Play(cue.effect, cue.volumeScale,
                                cue.pitchScale);
        }
        ++nextSoundIndex_;
    }
}

void BootLogo::Draw(float loadProgress, bool isLoading) const
{
    int screenWidth = 1280;
    int screenHeight = 720;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    if (screenWidth <= 0 || screenHeight <= 0) {
        return;
    }
    const float timeRate = ClampRate(elapsedSeconds_ / durationSeconds_);
    const int centerX = screenWidth / 2;
    const int centerY = screenHeight / 2;

    // 暗い背景。上から下へわずかに明るくして、平坦にならないようにする。
    for (int band = 0; band < 16; ++band) {
        const int top = screenHeight * band / 16;
        const int bottom = screenHeight * (band + 1) / 16;
        const int brightness = 4 + band;
        DrawBox(0, top, screenWidth, bottom,
                GetColor(brightness, brightness + 2, brightness + 8), TRUE);
    }

    // ロゴの表示矩形。画面幅の6割を上限に、縦にも収める。
    float logoDrawWidth = static_cast<float>(screenWidth) * 0.60f;
    float logoDrawHeight = logoDrawWidth * 0.52f;
    if (logoWidth_ > 0 && logoHeight_ > 0) {
        logoDrawHeight = logoDrawWidth * static_cast<float>(logoHeight_) /
                         static_cast<float>(logoWidth_);
    }
    const float maxHeight = static_cast<float>(screenHeight) * 0.55f;
    if (logoDrawHeight > maxHeight) {
        logoDrawWidth *= maxHeight / logoDrawHeight;
        logoDrawHeight = maxHeight;
    }
    const float halfWidth = logoDrawWidth * 0.5f;
    const float halfHeight = logoDrawHeight * 0.5f;

    // ロゴは軌跡が進むにつれて浮かび上がり、最後に一度光る。
    const float logoAlphaRate = SmoothRate((timeRate - 0.10f) / 0.60f);
    const float flashRate =
        timeRate < 0.80f
            ? 0.0f
            : std::max(0.0f, 1.0f - (timeRate - 0.80f) / 0.20f);
    const int logoAlpha = static_cast<int>(255.0f * logoAlphaRate);
    if (logoGraphHandle_ != -1 && logoAlpha > 0) {
        const float extRate = logoDrawWidth /
                              static_cast<float>(std::max(1, logoWidth_));
        // 背後の金の発光。最後の閃光で強くなる。
        SetDrawBlendMode(DX_BLENDMODE_ADD,
                         static_cast<int>(logoAlpha *
                                          (0.10f + 0.35f * flashRate)));
        SetDrawBright(255, 190, 70);
        DrawRotaGraph(centerX, centerY, extRate * 1.03f, 0.0,
                      logoGraphHandle_, TRUE);
        SetDrawBright(255, 255, 255);
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, logoAlpha);
        DrawRotaGraph(centerX, centerY, extRate, 0.0, logoGraphHandle_,
                      TRUE);
        if (flashRate > 0.0f) {
            SetDrawBlendMode(DX_BLENDMODE_ADD,
                             static_cast<int>(160.0f * flashRate));
            SetDrawBright(255, 244, 205);
            DrawRotaGraph(centerX, centerY, extRate, 0.0, logoGraphHandle_,
                          TRUE);
            SetDrawBright(255, 255, 255);
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    } else if (logoAlpha > 0) {
        // ロゴ画像が無い場合の文字代替。
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, logoAlpha);
        DrawString(centerX - 90, centerY - 12, "THROALL`IN",
                   GetColor(235, 45, 45));
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    // コインの軌跡。過ぎた経路を金の線で残し、古い部分ほど薄くする。
    if (timeRate < 0.86f) {
        constexpr int kTrailSteps = 48;
        SetDrawBlendMode(DX_BLENDMODE_ADD, 200);
        float previousX = 0.0f;
        float previousY = 0.0f;
        bool hasPrevious = false;
        for (int step = 0; step <= kTrailSteps; ++step) {
            const float trailRate =
                timeRate * static_cast<float>(step) /
                static_cast<float>(kTrailSteps);
            float relativeX = 0.0f;
            float relativeY = 0.0f;
            CoinPositionAt(trailRate, relativeX, relativeY);
            const float x = centerX + relativeX * halfWidth;
            const float y = centerY + relativeY * halfHeight;
            if (hasPrevious) {
                const float fade =
                    static_cast<float>(step) /
                    static_cast<float>(kTrailSteps);
                const int thickness =
                    std::max(2, static_cast<int>(5.0f * fade *
                                                 screenHeight / 720.0f));
                DrawLine(static_cast<int>(previousX),
                         static_cast<int>(previousY), static_cast<int>(x),
                         static_cast<int>(y),
                         GetColor(static_cast<int>(120.0f + 135.0f * fade),
                                  static_cast<int>(80.0f + 110.0f * fade),
                                  static_cast<int>(20.0f + 40.0f * fade)),
                         thickness);
            }
            previousX = x;
            previousY = y;
            hasPrevious = true;
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);

        // コイン本体。中央へ戻るにつれて小さくなり、ロゴへ吸い込まれる。
        float coinRelativeX = 0.0f;
        float coinRelativeY = 0.0f;
        CoinPositionAt(timeRate, coinRelativeX, coinRelativeY);
        const int coinX =
            centerX + static_cast<int>(coinRelativeX * halfWidth);
        const int coinY =
            centerY + static_cast<int>(coinRelativeY * halfHeight);
        const float shrink = 1.0f - SmoothRate((timeRate - 0.68f) / 0.14f);
        const int coinRadius = std::max(
            2, static_cast<int>(screenHeight * 0.028f * shrink));
        SetDrawBlendMode(DX_BLENDMODE_ADD, 220);
        DrawCircle(coinX, coinY, coinRadius * 2, GetColor(90, 60, 10),
                   TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        DrawCircle(coinX, coinY, coinRadius, GetColor(255, 205, 70), TRUE);
        DrawCircle(coinX, coinY, std::max(1, coinRadius * 2 / 3),
                   GetColor(255, 235, 160), TRUE);
        DrawCircle(coinX, coinY, coinRadius, GetColor(160, 105, 20),
                   FALSE);
    }

    // ロード進捗はロゴ下の細い金線で示す。アニメーションが終わっても
    // ロードが続く場合は、線が満ちるまでロゴを表示したまま待つ。
    const float progress = ClampRate(loadProgress);
    const int barWidth = static_cast<int>(logoDrawWidth * 0.55f);
    const int barX = centerX - barWidth / 2;
    const int barY = centerY + static_cast<int>(halfHeight) +
                     static_cast<int>(screenHeight * 0.06f);
    const int barAlpha = isLoading || progress < 1.0f ? 200 : 90;
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, barAlpha);
    DrawBox(barX, barY, barX + barWidth, barY + 3, GetColor(70, 58, 40),
            TRUE);
    DrawBox(barX, barY,
            barX + static_cast<int>(barWidth * progress), barY + 3,
            GetColor(255, 205, 70), TRUE);
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}
