/// @file TitleScene.cpp
/// @brief タイトル画面の状態遷移、ロゴ演出、メニュー、ロード表示の実装。

#include "TitleScene.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "TitleLogoImage.h"
#include "TitleSelectionImage.h"

#include "../Sys/AudioManager.h"
#include "../Sys/DebugLog.h"
#include "../Sys/Input.h"
#include "../Sys/TuningConfig.h"
#include "../Sys/UiDraw.h"

namespace {

constexpr float kIntroSeconds = 2.2f;
constexpr float kIntroSlamSeconds = 0.55f;
constexpr float kBattleTransitionSeconds = 0.75f;
constexpr float kPi = 3.14159265f;

/// @brief 0.0〜1.0へ丸める。
float ClampRate(float value)
{
    return std::clamp(value, 0.0f, 1.0f);
}

/// @brief 緩やかに加速して減速する補間係数。
float EaseInOut(float rate)
{
    rate = ClampRate(rate);
    return rate * rate * (3.0f - 2.0f * rate);
}

/// @brief 行き過ぎてから戻る補間係数。ロゴの着地に使う。
float EaseOutBack(float rate)
{
    rate = ClampRate(rate);
    const float shifted = rate - 1.0f;
    return 1.0f + shifted * shifted * (2.70158f * shifted + 1.70158f);
}

// キーキャップ風の操作ヒント。最後に使ったデバイスで記号を切り替える。
struct KeyHint {
    const char* controllerKey;
    const char* keyboardKey;
    const char* mouseKey;
    const char* label;
};

int KeyHintTextWidth(const char* text, const UiDraw::Layout& layout)
{
    int width = 0;
    for (const unsigned char* p =
             reinterpret_cast<const unsigned char*>(text);
         *p != 0; ++p) {
        if (*p < 0x80) {
            width += layout.Scale(9.0f);
        } else if ((*p & 0xC0) != 0x80) {
            width += layout.Scale(17.0f);
        }
    }
    return width;
}

/// @brief ヒント列を中央揃えで描く。device: 0マウス 1キーボード 2コントローラー。
void DrawKeyHints(int centerX, int y, int device, const KeyHint* hints,
                  int hintCount, const UiDraw::Layout& layout,
                  const TuningConfig* tuningConfig)
{
    const int capHeight = layout.Scale(30.0f);
    const int gap = layout.Scale(22.0f);
    int totalWidth = 0;
    for (int i = 0; i < hintCount; ++i) {
        const char* key = device == 2   ? hints[i].controllerKey
                          : device == 0 ? hints[i].mouseKey
                                        : hints[i].keyboardKey;
        const int iconWidth = UiDraw::KeyIconDrawWidth(
            tuningConfig, device, key, capHeight);
        totalWidth += (iconWidth > 0
                           ? iconWidth
                           : KeyHintTextWidth(key, layout) +
                                 layout.Scale(22.0f)) +
                      layout.Scale(8.0f) +
                      KeyHintTextWidth(hints[i].label, layout);
        if (i + 1 < hintCount) {
            totalWidth += gap;
        }
    }
    int x = centerX - totalWidth / 2;
    for (int i = 0; i < hintCount; ++i) {
        const char* key = device == 2   ? hints[i].controllerKey
                          : device == 0 ? hints[i].mouseKey
                                        : hints[i].keyboardKey;
        const int iconWidth = UiDraw::KeyIconDrawWidth(
            tuningConfig, device, key, capHeight);
        const int capWidth =
            iconWidth > 0
                ? iconWidth
                : KeyHintTextWidth(key, layout) + layout.Scale(22.0f);
        if (!UiDraw::DrawKeyIcon(tuningConfig, device, key, x, y,
                                 capHeight)) {
            UiDraw::DrawSlantedPanel(x, y, capWidth, capHeight,
                                     layout.Scale(6.0f),
                                     UiDraw::ColorPanelLight(), 235,
                                     device == 2 ? UiDraw::ColorGold()
                                                 : UiDraw::ColorCyan(),
                                     255);
            UiDraw::DrawText(x + capWidth / 2, y + layout.Scale(4.0f), key,
                             UiDraw::ColorText(), UiDraw::FontRole::Caption,
                             1.0f, 255, UiDraw::TextAlign::Center);
        }
        x += capWidth + layout.Scale(8.0f);
        UiDraw::DrawText(x, y + layout.Scale(4.0f), hints[i].label,
                         UiDraw::ColorMuted(), UiDraw::FontRole::Caption,
                         1.0f, 240);
        x += KeyHintTextWidth(hints[i].label, layout) + gap;
    }
}

/// @brief 線形補間。
float Lerp(float from, float to, float rate)
{
    return from + (to - from) * rate;
}

/// @brief ロゴの配置（基準解像度での中心Yと横幅）。
struct LogoPose {
    float centerY;
    float width;
};

/// @brief 状態ごとのロゴ配置。メニューへ進むほど小さく上へ寄る。
/// @param useClassicTitle 旧表示では従来の配置をそのまま使う。
LogoPose PoseForState(int stateIndex, bool useClassicTitle)
{
    // State列挙の並び（Intro, MainMenu, ModeSelect, Loading,
    // BattleTransition）に合わせる。
    constexpr LogoPose kClassicPoses[] = {
        {235.0f, 760.0f}, {235.0f, 760.0f}, {150.0f, 520.0f},
        {145.0f, 470.0f}, {235.0f, 760.0f},
    };
    // 新構成はロゴを少し上へ寄せて大きくし、下にキャッチコピーと
    // メニューの余白を作る。左前景のプレイヤーとは重ならない。
    constexpr LogoPose kPoses[] = {
        {200.0f, 800.0f}, {200.0f, 800.0f}, {150.0f, 520.0f},
        {145.0f, 470.0f}, {200.0f, 800.0f},
    };
    const int index = std::clamp(stateIndex, 0, 4);
    return useClassicTitle ? kClassicPoses[index] : kPoses[index];
}

/// @brief 状態ごとのカメラ距離と高さ。
void CameraForState(int stateIndex, float& radius, float& height)
{
    constexpr float kRadii[] = {17.0f, 13.0f, 9.5f, 11.0f, 7.0f};
    constexpr float kHeights[] = {5.6f, 4.2f, 2.7f, 3.8f, 2.1f};
    const int index = std::clamp(stateIndex, 0, 4);
    radius = kRadii[index];
    height = kHeights[index];
}

/// @brief TuningColorをDxLibの色へ変換する。
unsigned int ToColor(const TuningColor& color)
{
    return GetColor(color.red, color.green, color.blue);
}

/// @brief Base64文字列をバイト列へ戻す。壊れている場合は空を返す。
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
    // メモリ上のPNGイメージからグラフィックハンドルを作る。
    return CreateGraphFromMem(png.data(), static_cast<int>(png.size()));
}

/// @brief ゲーム本体へ埋め込んだ選択表示画像を読み込む。失敗時は-1。
int LoadEmbeddedSelectionGraph()
{
    const std::vector<std::uint8_t> png =
        DecodeBase64(TitleSelectionImage::kPngBase64);
    if (png.empty() ||
        static_cast<int>(png.size()) !=
            TitleSelectionImage::kPngByteCount) {
        return -1;
    }
    return CreateGraphFromMem(png.data(), static_cast<int>(png.size()));
}

} // namespace

const TitleTuning& TitleScene::TitleSettings() const
{
    static const TitleTuning kDefaults;
    return tuningConfig_ != nullptr ? tuningConfig_->GetValues().title
                                    : kDefaults;
}

const LoadingTuning& TitleScene::LoadingSettings() const
{
    static const LoadingTuning kDefaults;
    return tuningConfig_ != nullptr ? tuningConfig_->GetValues().loading
                                    : kDefaults;
}

TitleScene::~TitleScene()
{
    if (logoGraphHandle_ != -1) {
        DeleteGraph(logoGraphHandle_);
    }
    if (selectionGraphHandle_ != -1) {
        DeleteGraph(selectionGraphHandle_);
    }
}

void TitleScene::EnsureSelectionGraph()
{
    const std::string& selectionPath = TitleSettings().selectionImagePath;
    if (hasLoadedSelection_ && selectionPath == loadedSelectionPath_) {
        return;
    }
    // エディタで付け替えたら、実行中のタイトルへそのまま反映する。
    // 読めない場合は標準の帯へ戻し、同じパスでは読み直しを繰り返さない。
    if (selectionGraphHandle_ != -1) {
        DeleteGraph(selectionGraphHandle_);
        selectionGraphHandle_ = -1;
    }
    if (!selectionPath.empty()) {
        const std::string resolvedPath = tuningConfig_ != nullptr
                                             ? tuningConfig_->ResolveAssetPath(
                                                   selectionPath)
                                             : selectionPath;
        selectionGraphHandle_ = LoadGraph(resolvedPath.c_str());
        if (selectionGraphHandle_ == -1) {
            DebugLog::Write("Title: 選択表示画像を読めないため標準の帯を"
                            "使う path=%s resolved=%s\n",
                            selectionPath.c_str(), resolvedPath.c_str());
        }
    }
    if (selectionGraphHandle_ == -1) {
        selectionGraphHandle_ = LoadEmbeddedSelectionGraph();
    }
    loadedSelectionPath_ = selectionPath;
    hasLoadedSelection_ = true;
}

void TitleScene::LoadLogoGraph()
{
    if (logoGraphHandle_ != -1) {
        DeleteGraph(logoGraphHandle_);
        logoGraphHandle_ = -1;
    }
    // 指定されたロゴ画像を優先し、空欄・読めない場合は埋め込みロゴ、
    // それも失敗した場合は文字タイトルで代替する。
    const std::string& logoPath = TitleSettings().logoPath;
    if (!logoPath.empty()) {
        const std::string resolvedPath = tuningConfig_ != nullptr
                                             ? tuningConfig_->ResolveAssetPath(
                                                   logoPath)
                                             : logoPath;
        logoGraphHandle_ = LoadGraph(resolvedPath.c_str());
        if (logoGraphHandle_ == -1) {
            DebugLog::Write("Title: ロゴ画像を読めないため埋め込みロゴを"
                            "使う path=%s resolved=%s\n",
                            logoPath.c_str(), resolvedPath.c_str());
        }
    }
    if (logoGraphHandle_ == -1) {
        logoGraphHandle_ = LoadEmbeddedLogoGraph();
        if (logoGraphHandle_ == -1) {
            DebugLog::Write("Title: 埋め込みロゴも読めないため文字"
                            "タイトルを使う\n");
        }
    }
    if (logoGraphHandle_ != -1) {
        GetGraphSize(logoGraphHandle_, &logoWidth_, &logoHeight_);
    }
}

void TitleScene::ReloadGraphs()
{
    LoadLogoGraph();
    // 選択表示も読み直させる。メニュー位置や演出状態は変えない。
    hasLoadedSelection_ = false;
    EnsureSelectionGraph();
}

void TitleScene::Initialize()
{
    LoadLogoGraph();
    EnsureSelectionGraph();
    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(TRUE);
    SetUseLighting(FALSE);
    hasPlayedIntroCoinSound_ = false;
    hasPlayedIntroSlamSound_ = false;
    Reset(true);
}

void TitleScene::Reset(bool playIntro)
{
    elapsedSeconds_ = 0.0f;
    mainMenuIndex_ = 0;
    modeMenuIndex_ = selectedMode_ == GameMode::Rush ? 1 : 0;
    introCoinSoundPlayed_ = false;
    introSlamSoundPlayed_ = false;
    shakeSeconds_ = 0.0f;
    loadingRate_ = 0.0f;
    loadingDisplayRate_ = 0.0f;
    loadingItemName_.clear();
    loadingDebugText_.clear();
    for (Particle& particle : particles_) {
        particle.lifeSeconds = 0.0f;
    }
    previousState_ = playIntro ? State::Intro : State::MainMenu;
    state_ = previousState_;
    stateSeconds_ = 0.0f;
    transitionRate_ = 1.0f;
    transitionDirection_ = 1;
}

void TitleScene::SetState(State state)
{
    previousState_ = state_;
    state_ = state;
    stateSeconds_ = 0.0f;
    transitionRate_ = 0.0f;
}

void TitleScene::PlayMenuMoveSound()
{
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::MenuMove, 0.45f);
    }
}

void TitleScene::PlayMenuCancelSound()
{
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::MenuCancel, 0.45f);
    }
}

void TitleScene::SpawnSparks(const VECTOR& origin, int count, float speed)
{
    std::uniform_real_distribution<float> angleDistribution(0.0f, kPi * 2.0f);
    std::uniform_real_distribution<float> speedDistribution(0.35f, 1.0f);
    std::uniform_real_distribution<float> lifeDistribution(0.35f, 0.9f);
    const int particleLimit =
        std::clamp(TitleSettings().particleCount, 0, kMaxParticles);
    const int scaledCount = particleLimit <= 0
                                ? 0
                                : std::max(1, count * particleLimit /
                                                  kMaxParticles);
    for (int i = 0; i < scaledCount; ++i) {
        Particle& particle = particles_[static_cast<size_t>(nextParticleIndex_)];
        nextParticleIndex_ = (nextParticleIndex_ + 1) % kMaxParticles;
        const float angle = angleDistribution(randomEngine_);
        const float particleSpeed = speed * speedDistribution(randomEngine_);
        particle.position = origin;
        particle.velocity = VGet(std::cos(angle) * particleSpeed,
                                 std::abs(std::sin(angle)) * particleSpeed * 0.7f,
                                 std::sin(angle) * particleSpeed);
        particle.maxLifeSeconds = lifeDistribution(randomEngine_);
        particle.lifeSeconds = particle.maxLifeSeconds;
        particle.size = 0.045f;
        particle.isGold = (i % 3) != 0;
    }
}

void TitleScene::UpdateParticles(float deltaTime)
{
    // 周囲を漂う火の粉を一定間隔で補充する。総数は固定配列の上限内。
    particleSpawnTimer_ -= deltaTime;
    const int particleLimit =
        std::clamp(TitleSettings().particleCount, 0, kMaxParticles);
    int activeParticles = 0;
    for (const Particle& particle : particles_) {
        if (particle.lifeSeconds > 0.0f) {
            ++activeParticles;
        }
    }
    if (particleSpawnTimer_ <= 0.0f && activeParticles < particleLimit) {
        particleSpawnTimer_ = 0.06f;
        std::uniform_real_distribution<float> radiusDistribution(2.0f, 15.0f);
        std::uniform_real_distribution<float> angleDistribution(0.0f, kPi * 2.0f);
        std::uniform_real_distribution<float> heightDistribution(0.2f, 5.5f);
        Particle& particle = particles_[static_cast<size_t>(nextParticleIndex_)];
        nextParticleIndex_ = (nextParticleIndex_ + 1) % kMaxParticles;
        const float radius = radiusDistribution(randomEngine_);
        const float angle = angleDistribution(randomEngine_);
        particle.position = VGet(std::cos(angle) * radius,
                                 heightDistribution(randomEngine_),
                                 std::sin(angle) * radius);
        particle.velocity = VGet(0.0f, 0.35f, 0.0f);
        particle.maxLifeSeconds = 2.6f;
        particle.lifeSeconds = particle.maxLifeSeconds;
        particle.size = 0.035f;
        particle.isGold = (nextParticleIndex_ % 4) != 0;
    }
    for (Particle& particle : particles_) {
        if (particle.lifeSeconds <= 0.0f) {
            continue;
        }
        particle.lifeSeconds -= deltaTime;
        particle.velocity.y -= 2.2f * deltaTime;
        particle.position =
            VAdd(particle.position, VScale(particle.velocity, deltaTime));
        if (particle.position.y < 0.03f) {
            particle.position.y = 0.03f;
            particle.velocity.y = std::abs(particle.velocity.y) * 0.4f;
        }
    }
}

int TitleScene::HitTestMenuItem(const MenuItemRect* rects, int itemCount,
                                int mouseX, int mouseY) const
{
    for (int i = 0; i < itemCount; ++i) {
        const MenuItemRect& rect = rects[i];
        if (rect.width > 0 && mouseX >= rect.x && mouseX < rect.x + rect.width &&
            mouseY >= rect.y && mouseY < rect.y + rect.height) {
            return i;
        }
    }
    return -1;
}

TitleAction TitleScene::Update(float deltaTime, const InputState& input)
{
    lastInputDevice_ = static_cast<int>(input.lastInputDevice);
    elapsedSeconds_ += deltaTime;
    stateSeconds_ += deltaTime;
    transitionRate_ = ClampRate(
        transitionRate_ +
        deltaTime / std::max(0.05f, TitleSettings().transitionSeconds));
    shakeSeconds_ = std::max(0.0f, shakeSeconds_ - deltaTime);
    UpdateParticles(deltaTime);

    // マウス位置でロゴとカメラへ小さな視差を付ける。
    int screenWidth = 1280;
    int screenHeight = 720;
    GetDrawScreenSize(&screenWidth, &screenHeight);
    const float targetParallaxX =
        input.isMouseInputEnabled && screenWidth > 0
            ? std::clamp((static_cast<float>(input.mouseX) / screenWidth - 0.5f) * 2.0f,
                         -1.0f, 1.0f)
            : 0.0f;
    const float targetParallaxY =
        input.isMouseInputEnabled && screenHeight > 0
            ? std::clamp((static_cast<float>(input.mouseY) / screenHeight - 0.5f) * 2.0f,
                         -1.0f, 1.0f)
            : 0.0f;
    const float parallaxBlend = std::min(1.0f, deltaTime * 5.0f);
    mouseParallaxX_ += (targetParallaxX - mouseParallaxX_) * parallaxBlend;
    mouseParallaxY_ += (targetParallaxY - mouseParallaxY_) * parallaxBlend;

    const bool isConfirm =
        input.isConfirmPressed ||
        (input.isMouseInputEnabled && input.isMouseLeftPressed);
    const bool isMenuReady = transitionRate_ > 0.55f;

    switch (state_) {
    case State::Intro: {
        if (!introCoinSoundPlayed_ && !hasPlayedIntroCoinSound_ &&
            stateSeconds_ >= 0.05f) {
            introCoinSoundPlayed_ = true;
            hasPlayedIntroCoinSound_ = true;
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::CoinThrow);
            }
        }
        const float introSeconds =
            std::max(0.1f, TitleSettings().introSeconds);
        const float introSlamSeconds = introSeconds * 0.25f;
        if (!introSlamSoundPlayed_ && !hasPlayedIntroSlamSound_ &&
            stateSeconds_ >= introSlamSeconds) {
            introSlamSoundPlayed_ = true;
            hasPlayedIntroSlamSound_ = true;
            accentEventPending_ = true;
            shakeSeconds_ = 0.38f;
            SpawnSparks(VGet(0.0f, 2.4f, 0.0f), 70, 5.5f);
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::TitleIntroShoot);
                audioManager_->Play(SoundEffect::TitleIntroReflect);
                audioManager_->Play(SoundEffect::TitleLogoLand, 0.8f);
            }
        }
        const bool isSkipRequested =
            TitleSettings().introSkippable && stateSeconds_ > 0.15f &&
            (isConfirm || input.isCancelPressed);
        if (isSkipRequested || stateSeconds_ >= introSeconds) {
            // スキップの入力でSTARTまで押してしまわないよう、このフレームで消費する。
            state_ = State::MainMenu;
            previousState_ = State::MainMenu;
            stateSeconds_ = 0.0f;
            transitionRate_ = 1.0f;
        }
        break;
    }
    case State::MainMenu: {
        const int hoverIndex =
            input.isMouseInputEnabled
                ? HitTestMenuItem(mainMenuRects_.data(), 3, input.mouseX,
                                  input.mouseY)
                : -1;
        if (hoverIndex >= 0 && hoverIndex != mainMenuIndex_) {
            mainMenuIndex_ = hoverIndex;
            PlayMenuMoveSound();
        }
        if (input.isMenuUpPressed) {
            mainMenuIndex_ = (mainMenuIndex_ + 2) % 3;
            PlayMenuMoveSound();
        }
        if (input.isMenuDownPressed) {
            mainMenuIndex_ = (mainMenuIndex_ + 1) % 3;
            PlayMenuMoveSound();
        }
        if (isMenuReady && isConfirm) {
            if (audioManager_ != nullptr) {
                audioManager_->Play(SoundEffect::MenuConfirm);
                audioManager_->Play(SoundEffect::CoinHit, 0.7f);
            }
            SpawnSparks(VGet(0.0f, 1.8f, 0.0f), 36, 4.0f);
            if (mainMenuIndex_ == 2) {
                return TitleAction::ExitGame;
            }
            transitionDirection_ = 1;
            if (mainMenuIndex_ == 1) {
                // チュートリアルはモード選択を挟まず、そのまま始める。
                selectedMode_ = GameMode::Tutorial;
                DebugLog::Write("Title: チュートリアル決定\n");
                SetState(State::Loading);
                return TitleAction::StartLoading;
            }
            SetState(State::ModeSelect);
        }
        break;
    }
    case State::ModeSelect: {
        const int hoverIndex =
            input.isMouseInputEnabled
                ? HitTestMenuItem(modeMenuRects_.data(), 3, input.mouseX,
                                  input.mouseY)
                : -1;
        if (hoverIndex >= 0 && hoverIndex != modeMenuIndex_) {
            modeMenuIndex_ = hoverIndex;
            PlayMenuMoveSound();
        }
        if (input.isMenuUpPressed) {
            modeMenuIndex_ = (modeMenuIndex_ + 2) % 3;
            PlayMenuMoveSound();
        }
        if (input.isMenuDownPressed) {
            modeMenuIndex_ = (modeMenuIndex_ + 1) % 3;
            PlayMenuMoveSound();
        }
        if (isMenuReady && input.isCancelPressed) {
            transitionDirection_ = -1;
            PlayMenuCancelSound();
            SetState(State::MainMenu);
            break;
        }
        if (isMenuReady && isConfirm) {
            if (modeMenuIndex_ == 2) {
                transitionDirection_ = -1;
                PlayMenuCancelSound();
                SetState(State::MainMenu);
                break;
            }
            selectedMode_ =
                modeMenuIndex_ == 1 ? GameMode::Rush : GameMode::Normal;
            DebugLog::Write("Title: モード決定 index=%d mode=%s\n",
                            modeMenuIndex_,
                            selectedMode_ == GameMode::Rush ? "RUSH"
                                                            : "NORMAL");
            shakeSeconds_ = 0.25f;
            accentEventPending_ = true;
            SpawnSparks(VGet(0.0f, 2.2f, 0.0f), 60, 5.0f);
            if (audioManager_ != nullptr) {
                DebugLog::Write("Title: モード決定SEを再生\n");
                audioManager_->Play(SoundEffect::ModeSelect);
                audioManager_->Play(SoundEffect::CoinHit);
                DebugLog::Write("Title: モード決定SEを再生済み\n");
            }
            transitionDirection_ = 1;
            SetState(State::Loading);
            return TitleAction::StartLoading;
        }
        break;
    }
    case State::Loading: {
        // 表示上の進捗は実進捗へなめらかに追従させ、跳ねを抑える。
        loadingDisplayRate_ +=
            (loadingRate_ - loadingDisplayRate_) * std::min(1.0f, deltaTime * 6.0f);
        if (loadingRate_ >= 1.0f) {
            loadingDisplayRate_ = std::min(1.0f, loadingDisplayRate_ + deltaTime * 1.5f);
        }
        break;
    }
    case State::BattleTransition:
        break;
    }
    return TitleAction::None;
}

VECTOR TitleScene::GetCameraPosition() const
{
    if (!TitleSettings().useClassicTitle) {
        // 新構成: 左前景のプレイヤー越しにアリーナを見る固定寄りの
        // カメラ。ゆっくり揺らして展示でも動きが見えるようにする。
        // 状態が進むほど少し寄り、戦闘遷移では大きく寄る。
        constexpr float kStateDistance[] = {1.0f, 1.0f, 0.86f, 0.92f, 0.66f};
        const float fromDistance =
            kStateDistance[std::clamp(static_cast<int>(previousState_), 0, 4)];
        const float toDistance =
            kStateDistance[std::clamp(static_cast<int>(state_), 0, 4)];
        float distance = Lerp(fromDistance, toDistance,
                              EaseInOut(transitionRate_));
        if (state_ == State::Intro) {
            const float introRate = EaseInOut(
                stateSeconds_ /
                std::max(0.1f, TitleSettings().introSeconds * (1.4f / 2.2f)));
            distance = Lerp(1.18f, 1.0f, introRate);
        }
        distance *= TitleSettings().cameraDistanceScale;
        const VECTOR target = GetCameraTarget();
        VECTOR position = VGet(
            target.x + 1.7f * distance +
                std::sin(elapsedSeconds_ * 0.11f) * 0.55f +
                mouseParallaxX_ * 0.7f,
            (2.9f + std::sin(elapsedSeconds_ * 0.07f + 1.0f) * 0.18f) *
                    TitleSettings().cameraHeightScale +
                mouseParallaxY_ * -0.35f,
            target.z - 12.8f * distance);
        if (shakeSeconds_ > 0.0f) {
            const float shake = shakeSeconds_ * 0.55f;
            position.x += std::sin(elapsedSeconds_ * 91.0f) * shake;
            position.y += std::cos(elapsedSeconds_ * 113.0f) * shake * 0.7f;
        }
        return position;
    }
    float fromRadius = 0.0f;
    float fromHeight = 0.0f;
    float toRadius = 0.0f;
    float toHeight = 0.0f;
    CameraForState(static_cast<int>(previousState_), fromRadius, fromHeight);
    CameraForState(static_cast<int>(state_), toRadius, toHeight);
    const float rate = EaseInOut(transitionRate_);
    float radius = Lerp(fromRadius, toRadius, rate);
    float height = Lerp(fromHeight, toHeight, rate);
    if (state_ == State::Intro) {
        // 起動時は遠くから寄り、ロゴの着地で止まる。
        const float introRate = EaseInOut(
            stateSeconds_ /
            std::max(0.1f, TitleSettings().introSeconds * (1.4f / 2.2f)));
        radius = Lerp(20.0f, 13.0f, introRate);
        height = Lerp(6.8f, 4.2f, introRate);
    }
    radius *= TitleSettings().cameraDistanceScale;
    height *= TitleSettings().cameraHeightScale;
    const float orbitAngle =
        elapsedSeconds_ * TitleSettings().cameraOrbitSpeed +
        mouseParallaxX_ * 0.06f;
    VECTOR position = VGet(std::sin(orbitAngle) * radius,
                           height + mouseParallaxY_ * -0.4f,
                           -std::cos(orbitAngle) * radius);
    if (shakeSeconds_ > 0.0f) {
        const float shake = shakeSeconds_ * 0.55f;
        position.x += std::sin(elapsedSeconds_ * 91.0f) * shake;
        position.y += std::cos(elapsedSeconds_ * 113.0f) * shake * 0.7f;
    }
    return position;
}

VECTOR TitleScene::GetCameraTarget() const
{
    if (!TitleSettings().useClassicTitle) {
        // アリーナ中央の反応炉寄りを見て、左前景のプレイヤーと
        // ステージの奥行きが同時に入る注視点。
        return VGet(0.1f + mouseParallaxX_ * 0.4f,
                    2.5f - mouseParallaxY_ * 0.2f, -2.0f);
    }
    return VGet(mouseParallaxX_ * 0.5f, 2.2f - mouseParallaxY_ * 0.25f, -2.0f);
}

void TitleScene::DrawWorldEffects() const
{
    const bool useClassicTitle = TitleSettings().useClassicTitle;
    const float accentStrength =
        std::clamp(TitleSettings().accentLightStrength, 0.0f, 2.0f);

    if (!useClassicTitle && accentStrength > 0.0f) {
        // 差し色の青緑は床の細い光の筋だけに絞り、赤い警告灯の
        // 点滅と対にする。ステージ自体の造形は変えない。
        const float pulse = 0.65f + 0.35f * std::sin(elapsedSeconds_ * 1.6f);
        SetDrawBlendMode(
            DX_BLENDMODE_ADD,
            static_cast<int>(120.0f * accentStrength * pulse));
        const unsigned int teal = GetColor(0, 215, 190);
        DrawLine3D(VGet(-1.7f, 0.07f, -11.5f), VGet(-1.1f, 0.07f, -6.2f),
                   teal);
        DrawLine3D(VGet(3.6f, 0.07f, -11.5f), VGet(2.4f, 0.07f, -6.2f),
                   teal);
        DrawLine3D(VGet(-1.1f, 0.07f, -6.2f), VGet(2.4f, 0.07f, -6.2f),
                   teal);
        const float warnPulse =
            0.5f + 0.5f * std::sin(elapsedSeconds_ * 2.4f);
        SetDrawBlendMode(
            DX_BLENDMODE_ADD,
            static_cast<int>(150.0f * accentStrength * warnPulse));
        const unsigned int warningRed = GetColor(255, 60, 45);
        DrawLine3D(VGet(-6.5f, 0.4f, -8.0f), VGet(-6.5f, 2.6f, -8.0f),
                   warningRed);
        DrawLine3D(VGet(7.0f, 0.4f, -8.0f), VGet(7.0f, 2.6f, -8.0f),
                   warningRed);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    // 金コイン1枚を回転する円盤として描く。
    constexpr int kCoinSegments = 20;
    const auto drawCoin = [](const VECTOR& center, float coinRadius,
                             float spinAngle) {
        std::array<VERTEX3D, kCoinSegments * 3> coinVertices{};
        const VECTOR axisU =
            VGet(std::cos(spinAngle), 0.0f, std::sin(spinAngle));
        const VECTOR axisV = VGet(0.0f, 1.0f, 0.0f);
        const float shade = 0.55f + 0.45f * std::abs(std::cos(spinAngle));
        const COLOR_U8 color = GetColorU8(
            static_cast<int>(255.0f * shade),
            static_cast<int>(205.0f * shade),
            static_cast<int>(70.0f * shade), 255);
        for (int segment = 0; segment < kCoinSegments; ++segment) {
            const float angle0 = kPi * 2.0f * segment / kCoinSegments;
            const float angle1 = kPi * 2.0f * (segment + 1) / kCoinSegments;
            const VECTOR point0 = VAdd(
                center, VAdd(VScale(axisU, std::cos(angle0) * coinRadius),
                             VScale(axisV, std::sin(angle0) * coinRadius)));
            const VECTOR point1 = VAdd(
                center, VAdd(VScale(axisU, std::cos(angle1) * coinRadius),
                             VScale(axisV, std::sin(angle1) * coinRadius)));
            VERTEX3D vertex{};
            vertex.norm = VGet(0.0f, 0.0f, -1.0f);
            vertex.dif = color;
            vertex.spc = GetColorU8(0, 0, 0, 0);
            vertex.u = vertex.v = vertex.su = vertex.sv = 0.0f;
            vertex.pos = center;
            coinVertices[static_cast<size_t>(segment * 3)] = vertex;
            vertex.pos = point0;
            coinVertices[static_cast<size_t>(segment * 3 + 1)] = vertex;
            vertex.pos = point1;
            coinVertices[static_cast<size_t>(segment * 3 + 2)] = vertex;
        }
        SetUseBackCulling(FALSE);
        DrawPolygon3D(coinVertices.data(), kCoinSegments, DX_NONE_GRAPH,
                      FALSE);
        SetUseBackCulling(TRUE);
    };

    if (useClassicTitle) {
        // 旧表示: プレイヤーの周囲を回る金コイン。
        constexpr int kCoinCount = 3;
        for (int coinIndex = 0; coinIndex < kCoinCount; ++coinIndex) {
            const float orbitAngle = elapsedSeconds_ * 0.85f +
                                     coinIndex * (kPi * 2.0f / kCoinCount);
            const VECTOR center =
                VGet(std::cos(orbitAngle) * 2.2f,
                     2.35f + std::sin(elapsedSeconds_ * 1.7f +
                                      coinIndex * 2.1f) * 0.35f,
                     -5.0f + std::sin(orbitAngle) * 2.2f);
            drawCoin(center, 0.34f, elapsedSeconds_ * 4.2f + coinIndex * 1.3f);
        }
    } else {
        // 新構成: 中景に浮く5枚のコインへ、跳弾の光が順に跳ねる。
        // 実際の跳弾と同じ金色の軌跡で、遊びが一目で伝わる。
        constexpr int kCoinCount = 5;
        std::array<VECTOR, kCoinCount> coinCenters{};
        for (int coinIndex = 0; coinIndex < kCoinCount; ++coinIndex) {
            const float rate =
                static_cast<float>(coinIndex) / (kCoinCount - 1);
            coinCenters[static_cast<size_t>(coinIndex)] = VGet(
                -1.4f + rate * 5.2f,
                3.1f + std::sin(rate * kPi) * 1.1f +
                    std::sin(elapsedSeconds_ * 1.5f + coinIndex * 1.7f) *
                        0.16f,
                -6.8f + rate * 2.4f);
            drawCoin(coinCenters[static_cast<size_t>(coinIndex)], 0.30f,
                     elapsedSeconds_ * 3.6f + coinIndex * 1.3f);
        }
        // 光の跳ねは数秒周期で左から右へ渡り、最後に少し間を置く。
        const float cycle = std::fmod(elapsedSeconds_, 3.6f);
        const float travelRate = ClampRate(cycle / 2.4f);
        if (cycle < 2.6f && accentStrength > 0.0f) {
            const float segmentPosition = travelRate * (kCoinCount - 1);
            for (int i = 0; i + 1 < kCoinCount; ++i) {
                const float segmentRate =
                    ClampRate(segmentPosition - static_cast<float>(i));
                if (segmentRate <= 0.0f) {
                    continue;
                }
                const VECTOR from = coinCenters[static_cast<size_t>(i)];
                const VECTOR to = coinCenters[static_cast<size_t>(i + 1)];
                const VECTOR head =
                    VAdd(from, VScale(VSub(to, from), segmentRate));
                SetDrawBlendMode(
                    DX_BLENDMODE_ADD,
                    static_cast<int>(170.0f * accentStrength));
                DrawLine3D(from, head, GetColor(255, 220, 120));
                SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
            }
        }
    }

    // 粒子は速度方向の短い線で描き、加算で光らせる。
    SetDrawBlendMode(DX_BLENDMODE_ADD, 190);
    for (const Particle& particle : particles_) {
        if (particle.lifeSeconds <= 0.0f) {
            continue;
        }
        const float lifeRate =
            ClampRate(particle.lifeSeconds / particle.maxLifeSeconds);
        const VECTOR tail =
            VSub(particle.position, VScale(particle.velocity, 0.045f));
        const unsigned int color =
            particle.isGold
                ? GetColor(255, 205, 80)
                : (useClassicTitle ? GetColor(255, 90, 70)
                                   : GetColor(0, 215, 190));
        if (lifeRate > 0.12f) {
            DrawLine3D(tail, particle.position, color);
        }
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void TitleScene::DrawLogo(int centerX, int centerY, float width, float angle,
                          int alpha, float shineRate) const
{
    if (alpha <= 0 || width <= 1.0f) {
        return;
    }
    if (logoGraphHandle_ == -1 || logoWidth_ <= 0) {
        // 画像が無い場合の文字タイトル。赤と金の二重描きでロゴの色味に寄せる。
        const UiDraw::Layout layout = UiDraw::GetLayout();
        const float fontScale = layout.scale * (width / 760.0f) * 1.6f;
        UiDraw::DrawText(centerX + layout.Scale(4.0f),
                         centerY - layout.Scale(42.0f), "THROALL'IN",
                         GetColor(120, 70, 10), UiDraw::FontRole::Hero,
                         fontScale, alpha, UiDraw::TextAlign::Center);
        UiDraw::DrawText(centerX, centerY - layout.Scale(46.0f), "THROALL'IN",
                         GetColor(235, 45, 45), UiDraw::FontRole::Hero,
                         fontScale, alpha, UiDraw::TextAlign::Center);
        return;
    }
    const float extRate = width / static_cast<float>(logoWidth_);
    // 背後の金色の発光。呼吸するように濃さを変える。
    const float glowPulse = 0.5f + 0.5f * std::sin(elapsedSeconds_ * 2.2f);
    SetDrawBlendMode(DX_BLENDMODE_ADD,
                     static_cast<int>(alpha * (0.10f + 0.08f * glowPulse)));
    SetDrawBright(255, 190, 70);
    DrawRotaGraph(centerX, centerY, extRate * 1.045f, angle, logoGraphHandle_,
                  TRUE);
    SetDrawBright(255, 255, 255);
    // 影を落として背景から浮かせる。
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha * 2 / 3);
    SetDrawBright(0, 0, 0);
    const int shadowOffset = std::max(2, static_cast<int>(width * 0.008f));
    DrawRotaGraph(centerX + shadowOffset, centerY + shadowOffset, extRate,
                  angle, logoGraphHandle_, TRUE);
    SetDrawBright(255, 255, 255);
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
    DrawRotaGraph(centerX, centerY, extRate, angle, logoGraphHandle_, TRUE);

    // 光の走査。ロゴの縦スライスを加算で重ねるため、形に沿って光る。
    if (shineRate >= 0.0f && shineRate <= 1.0f) {
        const int sliceWidth = 120;
        const int sourceX = static_cast<int>(
            shineRate * static_cast<float>(logoWidth_ + sliceWidth * 2)) -
            sliceWidth;
        const int destX = centerX + static_cast<int>(
            (static_cast<float>(sourceX + sliceWidth / 2) -
             static_cast<float>(logoWidth_) / 2.0f) * extRate);
        SetDrawBlendMode(DX_BLENDMODE_ADD, alpha * 3 / 5);
        SetDrawBright(255, 244, 205);
        DrawRectRotaGraph(destX, centerY, sourceX, 0, sliceWidth, logoHeight_,
                          extRate, angle, logoGraphHandle_, TRUE);
        SetDrawBright(255, 255, 255);
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}

void TitleScene::DrawMenuItems(int centerX, int topY, float slideRate,
                               const char* const* labels, int itemCount,
                               int selectedIndex, MenuItemRect* rects) const
{
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    centerX += layout.Scale(TitleSettings().menuOffsetX);
    topY += layout.Scale(TitleSettings().menuOffsetY);
    const int itemWidth = layout.Scale(470.0f);
    const int itemHeight = layout.Scale(62.0f);
    const int itemGap = layout.Scale(18.0f);
    const float ease = EaseInOut(slideRate);
    for (int i = 0; i < itemCount; ++i) {
        // 項目ごとに少し遅らせて滑り込ませる。
        const float itemRate = EaseInOut(ClampRate(slideRate * 1.25f - i * 0.12f));
        const int slideOffset = static_cast<int>(
            (1.0f - itemRate) * layout.Scale(220.0f) * transitionDirection_);
        const int itemX = centerX - itemWidth / 2 + slideOffset;
        const int itemY = topY + i * (itemHeight + itemGap);
        const bool isSelected = i == selectedIndex;
        const int alpha = static_cast<int>(255.0f * itemRate);
        rects[i] = {itemX, itemY, itemWidth, itemHeight};
        if (alpha <= 0) {
            continue;
        }
        const float selectedPulse =
            isSelected ? 0.5f + 0.5f * std::sin(elapsedSeconds_ * 6.0f) : 0.0f;
        const bool useClassicTitle = TitleSettings().useClassicTitle;
        if (useClassicTitle) {
            UiDraw::DrawSlantedPanel(
                itemX, itemY, itemWidth, itemHeight, layout.Scale(14.0f),
                isSelected ? GetColor(46, 14, 16) : UiDraw::ColorPanel(),
                alpha * (isSelected ? 215 : 150) / 255,
                isSelected ? UiDraw::ColorGold() : UiDraw::ColorCyanDim(),
                alpha);
        } else if (isSelected) {
            // 新構成の選択中: 楕円の発光ではなく、斜めに切り欠いた
            // 帯状の画像で示す。エディタで画像を付け替えられる。
            const int bandWidth = layout.Scale(560.0f);
            const int bandHeight = layout.Scale(88.0f);
            const int bandCenterX = centerX + slideOffset;
            const int bandCenterY = itemY + itemHeight / 2;
            if (selectionGraphHandle_ != -1) {
                SetDrawBlendMode(
                    DX_BLENDMODE_ALPHA,
                    static_cast<int>(alpha *
                                     (0.86f + 0.14f * selectedPulse)));
                DrawExtendGraph(bandCenterX - bandWidth / 2,
                                bandCenterY - bandHeight / 2,
                                bandCenterX + bandWidth / 2,
                                bandCenterY + bandHeight / 2,
                                selectionGraphHandle_, TRUE);
                SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
            } else {
                // 画像が読めない場合も楕円には戻さず、斜めのパネルで示す。
                UiDraw::DrawSlantedPanel(
                    bandCenterX - bandWidth / 2,
                    bandCenterY - bandHeight / 2, bandWidth, bandHeight,
                    layout.Scale(28.0f), GetColor(38, 16, 20),
                    alpha * 205 / 255, UiDraw::ColorGold(), alpha);
            }
        } else {
            // 未選択は青緑の細い下線だけにし、選択中との差を付ける。
            const int ruleY = itemY + itemHeight - layout.Scale(6.0f);
            const int ruleWidth = layout.Scale(190.0f);
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha * 130 / 255);
            DrawBox(centerX + slideOffset - ruleWidth / 2, ruleY,
                    centerX + slideOffset + ruleWidth / 2,
                    ruleY + std::max(2, layout.Scale(2.0f)),
                    UiDraw::ColorCyanDim(), TRUE);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        }
        if (isSelected) {
            // 選択項目の左端に回転するコインを置く。
            const float coinSpin = std::abs(std::cos(elapsedSeconds_ * 3.4f));
            const int coinRadius = layout.Scale(17.0f);
            const int coinCenterX = itemX + layout.Scale(42.0f);
            const int coinCenterY = itemY + itemHeight / 2;
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
            DrawOvalAA(static_cast<float>(coinCenterX),
                       static_cast<float>(coinCenterY),
                       coinRadius * (0.25f + 0.75f * coinSpin),
                       static_cast<float>(coinRadius), 24,
                       UiDraw::ColorGold(), TRUE);
            DrawOvalAA(static_cast<float>(coinCenterX),
                       static_cast<float>(coinCenterY),
                       coinRadius * 0.72f * (0.25f + 0.75f * coinSpin),
                       coinRadius * 0.72f, 24, GetColor(255, 232, 150), TRUE);
            SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
            if (useClassicTitle) {
                // 新構成は帯画像の下辺が赤いため、二重に引かない。
                UiDraw::DrawSlantedQuad(
                    itemX + layout.Scale(70.0f),
                    itemY + itemHeight - layout.Scale(5.0f),
                    static_cast<int>((itemWidth - layout.Scale(120.0f)) *
                                     (0.75f + 0.25f * selectedPulse)),
                    layout.Scale(3.0f), layout.Scale(3.0f),
                    GetColor(235, 45, 45), alpha);
            }
        }
        const int textX =
            centerX + slideOffset + (isSelected ? layout.Scale(16.0f) : 0);
        const int textY = itemY + layout.Scale(13.0f);
        if (!useClassicTitle) {
            // 背景へ溶け込ませても読めるよう、文字へ影を落とす。
            UiDraw::DrawText(textX + layout.Scale(2.0f),
                             textY + layout.Scale(2.0f), labels[i],
                             GetColor(0, 0, 0), UiDraw::FontRole::Heading,
                             scale * 1.15f * TitleSettings().menuTextScale,
                             alpha, UiDraw::TextAlign::Center);
        }
        UiDraw::DrawText(
            textX, textY, labels[i],
            isSelected
                ? (useClassicTitle
                       ? ToColor(TitleSettings().menuSelectedColor)
                       : UiDraw::ColorGold())
                : ToColor(TitleSettings().menuColor),
            UiDraw::FontRole::Heading,
            scale * 1.15f * TitleSettings().menuTextScale, alpha,
            UiDraw::TextAlign::Center);
        if (isSelected && alpha > 200) {
            // 選択肢のすぐ右に、今のデバイスで押すキーを記号で出す。
            const KeyHint hints[] = {
                {"×", "Enter", "クリック", "決定"},
                {"十字キー", "↑↓", "ホバー", "選択"},
            };
            DrawKeyHints(itemX + itemWidth + layout.Scale(158.0f),
                         itemY + layout.Scale(16.0f), lastInputDevice_,
                         hints, 2, layout, tuningConfig_);
        }
        (void)ease;
    }
}

void TitleScene::DrawOverlay()
{
    EnsureSelectionGraph();
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    const int centerX = layout.screenWidth / 2;
    const int centerY = layout.screenHeight / 2;

    // 背景を少し落とし、ロゴとメニューを際立たせる。
    const bool useClassicTitle = TitleSettings().useClassicTitle;
    // 新構成はステージを明るく見せ、ロゴの後ろだけを暗く保つ。
    const int dimAlpha = state_ == State::Intro
                             ? static_cast<int>(200.0f *
                                                (1.0f - EaseInOut(stateSeconds_ / 1.2f)))
                             : (useClassicTitle ? 88 : 42);
    if (dimAlpha > 0) {
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, dimAlpha);
        DrawBox(0, 0, layout.screenWidth, layout.screenHeight,
                GetColor(2, 3, 8), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
    UiDraw::DrawVignette(layout.screenWidth, layout.screenHeight,
                         GetColor(0, 0, 0), 110);

    // ロゴの配置は状態遷移で補間し、視差と呼吸を重ねる。
    const LogoPose fromPose =
        PoseForState(static_cast<int>(previousState_), useClassicTitle);
    const LogoPose toPose =
        PoseForState(static_cast<int>(state_), useClassicTitle);
    const float poseRate = EaseInOut(transitionRate_);
    float logoWidth = Lerp(fromPose.width, toPose.width, poseRate);
    float logoCenterY = Lerp(fromPose.centerY, toPose.centerY, poseRate);
    float logoAngle = std::sin(elapsedSeconds_ * 0.9f) * 0.006f;
    int logoAlpha = 255;
    float shineRate = -1.0f;
    const float breath = 1.0f + std::sin(elapsedSeconds_ * 1.8f) * 0.008f;
    logoWidth *= breath * TitleSettings().logoScale;

    const float introTimeScale =
        std::max(0.1f, TitleSettings().introSeconds) / kIntroSeconds;
    const float introSlamSeconds = kIntroSlamSeconds * introTimeScale;
    if (state_ == State::Intro) {
        if (stateSeconds_ < introSlamSeconds) {
            logoAlpha = 0;
        } else {
            const float slamRate = ClampRate(
                (stateSeconds_ - introSlamSeconds) / (0.55f * introTimeScale));
            logoWidth *= Lerp(1.85f, 1.0f, EaseOutBack(slamRate));
            logoAngle += (1.0f - slamRate) * -0.055f;
            logoAlpha = static_cast<int>(255.0f * ClampRate(slamRate * 2.5f));
            shineRate = ClampRate((stateSeconds_ - 0.85f * introTimeScale) /
                                  (0.8f * introTimeScale));
            if (stateSeconds_ < 0.85f * introTimeScale ||
                stateSeconds_ > 1.75f * introTimeScale) {
                shineRate = -1.0f;
            }
        }
    } else {
        // 数秒ごとに光沢が走る。
        const float shineCycle = std::fmod(elapsedSeconds_, 4.5f);
        if (shineCycle < 0.9f && state_ != State::Loading) {
            shineRate = shineCycle / 0.9f;
        }
    }
    if (state_ == State::BattleTransition) {
        const float rate = ClampRate(stateSeconds_ / kBattleTransitionSeconds);
        logoWidth *= Lerp(1.0f, 1.7f, EaseInOut(rate));
        logoAlpha = static_cast<int>(255.0f * (1.0f - rate));
    }

    int logoDrawX = centerX + layout.Scale(TitleSettings().logoOffsetX) +
                    static_cast<int>(mouseParallaxX_ * layout.Scale(14.0f));
    int logoDrawY = layout.Scale(logoCenterY + TitleSettings().logoOffsetY) +
                    static_cast<int>(mouseParallaxY_ * layout.Scale(8.0f)) +
                    static_cast<int>(std::sin(elapsedSeconds_ * 1.4f) *
                                     layout.Scale(4.0f));
    if (shakeSeconds_ > 0.0f) {
        const float shake = shakeSeconds_ * layout.Scale(16.0f);
        logoDrawX += static_cast<int>(std::sin(elapsedSeconds_ * 97.0f) * shake);
        logoDrawY += static_cast<int>(std::cos(elapsedSeconds_ * 121.0f) * shake);
    }
    const bool isTitleVisible =
        tuningConfig_ == nullptr || tuningConfig_->GetValues().ui.title.isVisible;
    if (isTitleVisible && !useClassicTitle &&
        state_ != State::BattleTransition) {
        // ロゴの後ろだけを暗く落とし、明るいステージでも視認性を保つ。
        // 硬い楕円の輪郭が見えないよう、大きな薄い層から重ねて
        // 中心ほど濃く、外へ滑らかに抜ける暗がりにする。
        for (int layer = 0; layer < 7; ++layer) {
            const float layerRate = static_cast<float>(layer) / 6.0f;
            const float radiusScale = Lerp(1.30f, 0.88f, layerRate);
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, 17);
            DrawOvalAA(static_cast<float>(logoDrawX),
                       static_cast<float>(logoDrawY),
                       layout.Scale(logoWidth) * 0.56f * radiusScale,
                       layout.Scale(logoWidth) * 0.30f * radiusScale, 40,
                       GetColor(2, 3, 8), TRUE);
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }
    if (isTitleVisible) {
        DrawLogo(logoDrawX, logoDrawY, layout.Scale(logoWidth), logoAngle,
                 static_cast<int>(logoAlpha *
                                  TitleSettings().logoOpacity),
                 shineRate);
    }

    if (!useClassicTitle && TitleSettings().showSubtitle &&
        !TitleSettings().subtitleText.empty() &&
        (state_ == State::Intro || state_ == State::MainMenu) &&
        logoAlpha > 0) {
        // ポスターと揃えたキャッチコピー。ゲーム性を説明せず想像させる。
        // エディタで表示のオン/オフと文言を変更できる。
        const int taglineY = logoDrawY + layout.Scale(logoWidth * 0.30f);
        const int taglineAlpha = logoAlpha * 235 / 255;
        UiDraw::DrawText(centerX + layout.Scale(2.0f),
                         taglineY + layout.Scale(2.0f),
                         TitleSettings().subtitleText.c_str(),
                         GetColor(0, 0, 0),
                         UiDraw::FontRole::Heading, scale * 0.92f,
                         taglineAlpha, UiDraw::TextAlign::Center);
        UiDraw::DrawText(centerX, taglineY,
                         TitleSettings().subtitleText.c_str(),
                         GetColor(255, 232, 170), UiDraw::FontRole::Heading,
                         scale * 0.92f, taglineAlpha,
                         UiDraw::TextAlign::Center);
    }
    // 起動アニメーション中は、コインが弧を描いてロゴへ飛ぶ。
    if (state_ == State::Intro && stateSeconds_ < introSlamSeconds + 0.08f * introTimeScale) {
        const float coinRate = ClampRate(stateSeconds_ / introSlamSeconds);
        const float eased = coinRate * coinRate;
        const int coinX = static_cast<int>(
            Lerp(-layout.Scale(80.0f), static_cast<float>(centerX), eased));
        const int coinY = static_cast<int>(Lerp(
            layout.Scale(560.0f), static_cast<float>(layout.Scale(235.0f)),
            EaseInOut(coinRate)) -
            std::sin(coinRate * kPi) * layout.Scale(150.0f));
        // 軌跡を弾道のように引く。
        SetDrawBlendMode(DX_BLENDMODE_ADD, 170);
        for (int i = 1; i <= 10; ++i) {
            const float trailRate =
                ClampRate(coinRate - static_cast<float>(i) * 0.028f);
            const float trailEased = trailRate * trailRate;
            const int trailX = static_cast<int>(Lerp(
                -layout.Scale(80.0f), static_cast<float>(centerX), trailEased));
            const int trailY = static_cast<int>(Lerp(
                layout.Scale(560.0f), static_cast<float>(layout.Scale(235.0f)),
                EaseInOut(trailRate)) -
                std::sin(trailRate * kPi) * layout.Scale(150.0f));
            DrawCircleAA(static_cast<float>(trailX), static_cast<float>(trailY),
                         layout.Scale(9.0f) * (1.0f - i * 0.08f), 16,
                         UiDraw::ColorGold(), TRUE);
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        const float coinSpin =
            std::abs(std::cos(stateSeconds_ * 16.0f));
        const int coinRadius = layout.Scale(30.0f);
        DrawOvalAA(static_cast<float>(coinX), static_cast<float>(coinY),
                   coinRadius * (0.18f + 0.82f * coinSpin),
                   static_cast<float>(coinRadius), 28, UiDraw::ColorGold(),
                   TRUE);
        DrawOvalAA(static_cast<float>(coinX), static_cast<float>(coinY),
                   coinRadius * 0.7f * (0.18f + 0.82f * coinSpin),
                   coinRadius * 0.7f, 28, GetColor(255, 236, 160), TRUE);
    }
    // ロゴ着地の閃光。
    if (state_ == State::Intro && stateSeconds_ >= introSlamSeconds &&
        stateSeconds_ < introSlamSeconds + 0.22f * introTimeScale) {
        const float flashRate =
            1.0f - (stateSeconds_ - introSlamSeconds) / (0.22f * introTimeScale);
        SetDrawBlendMode(DX_BLENDMODE_ADD,
                         static_cast<int>(150.0f * flashRate));
        DrawBox(0, 0, layout.screenWidth, layout.screenHeight,
                GetColor(255, 220, 160), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    const int footerY = layout.screenHeight - layout.Scale(42.0f);
    switch (state_) {
    case State::Intro: {
        if (stateSeconds_ > 1.15f * introTimeScale) {
            const float menuRate = ClampRate(
                (stateSeconds_ - 1.15f * introTimeScale) /
                (0.6f * introTimeScale));
            const char* labels[] = {"START", "チュートリアル", "終了"};
            DrawMenuItems(centerX, layout.Scale(468.0f), menuRate, labels, 3,
                          mainMenuIndex_, mainMenuRects_.data());
        }
        break;
    }
    case State::MainMenu: {
        const char* labels[] = {"START", "チュートリアル", "終了"};
        DrawMenuItems(centerX, layout.Scale(468.0f), transitionRate_, labels, 3,
                      mainMenuIndex_, mainMenuRects_.data());
        break;
    }
    case State::ModeSelect: {
        UiDraw::DrawText(centerX, layout.Scale(262.0f), "SELECT MODE",
                         UiDraw::ColorGold(), UiDraw::FontRole::Heading,
                         scale * 1.1f,
                         static_cast<int>(255.0f * EaseInOut(transitionRate_)),
                         UiDraw::TextAlign::Center);
        const char* labels[] = {"NORMAL MODE", "RUSH MODE", "BACK"};
        DrawMenuItems(centerX, layout.Scale(306.0f), transitionRate_, labels, 3,
                      modeMenuIndex_, modeMenuRects_.data());
        char rushDescription[128];
        const int rushMinutes =
            static_cast<int>(TitleSettings().rushTimeLimitSeconds) / 60;
        const int rushSeconds =
            static_cast<int>(TitleSettings().rushTimeLimitSeconds) % 60;
        std::snprintf(rushDescription, sizeof(rushDescription),
                      "%d WAVES - MORE ENEMIES, %d:%02d TIME LIMIT, SCORE x%.1f",
                      TitleSettings().rushWaveCount, rushMinutes, rushSeconds,
                      static_cast<double>(TitleSettings().rushScoreScale));
        const char* description = modeMenuIndex_ == 0
                                      ? "3 WAVES - STANDARD ARENA COMBAT"
                                  : modeMenuIndex_ == 1 ? rushDescription
                                                        : "RETURN TO TITLE MENU";
        {
            // 選択中モードのハイスコアを説明文の上に表示する。
            char highScoreBuffer[64];
            const int highScore = modeMenuIndex_ == 1 ? rushHighScore_
                                                      : normalHighScore_;
            std::snprintf(highScoreBuffer, sizeof(highScoreBuffer),
                          "HIGH SCORE  %d    COIN LIMIT Lv.%d (WAVE STOCK %d)",
                          highScore, coinUnlockLevel_,
                          3 + coinUnlockLevel_);
            if (modeMenuIndex_ != 2) {
                UiDraw::DrawText(centerX, layout.Scale(532.0f),
                                 highScoreBuffer, UiDraw::ColorGold(),
                                 UiDraw::FontRole::Body, scale,
                                 static_cast<int>(255.0f *
                                                  EaseInOut(transitionRate_)),
                                 UiDraw::TextAlign::Center);
            }
        }
        UiDraw::DrawText(centerX, layout.Scale(566.0f), description,
                         modeMenuIndex_ == 1 ? GetColor(255, 120, 110)
                                             : UiDraw::ColorMuted(),
                         UiDraw::FontRole::Body, scale,
                         static_cast<int>(255.0f * EaseInOut(transitionRate_)),
                         UiDraw::TextAlign::Center);
        {
            const KeyHint hints[] = {{"○", "ESC", "右クリック", "戻る"}};
            DrawKeyHints(centerX, footerY - layout.Scale(6.0f),
                         lastInputDevice_, hints, 1, layout, tuningConfig_);
        }
        break;
    }
    case State::Loading: {
        const int alpha =
            static_cast<int>(255.0f * EaseInOut(transitionRate_));
        UiDraw::DrawText(centerX, layout.Scale(292.0f),
                         selectedMode_ == GameMode::Tutorial
                             ? "TUTORIAL"
                             : selectedMode_ == GameMode::Rush
                                   ? "RUSH MODE"
                                   : "NORMAL MODE",
                         selectedMode_ == GameMode::Rush
                             ? GetColor(255, 120, 110)
                             : UiDraw::ColorGold(),
                         UiDraw::FontRole::Heading, scale * 1.15f, alpha,
                         UiDraw::TextAlign::Center);
        // 回転するコイン。
        const int coinCenterY = layout.Scale(392.0f);
        const int coinRadius = layout.Scale(44.0f);
        const float coinSpin = std::abs(std::cos(elapsedSeconds_ * 5.2f));
        SetDrawBlendMode(DX_BLENDMODE_ADD, alpha / 3);
        DrawCircleAA(static_cast<float>(centerX),
                     static_cast<float>(coinCenterY),
                     coinRadius * 1.35f, 32, UiDraw::ColorGold(), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
        DrawOvalAA(static_cast<float>(centerX),
                   static_cast<float>(coinCenterY),
                   coinRadius * (0.16f + 0.84f * coinSpin),
                   static_cast<float>(coinRadius), 32, UiDraw::ColorGold(),
                   TRUE);
        DrawOvalAA(static_cast<float>(centerX),
                   static_cast<float>(coinCenterY),
                   coinRadius * 0.72f * (0.16f + 0.84f * coinSpin),
                   coinRadius * 0.72f, 32, GetColor(255, 236, 160), TRUE);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        // ロゴの波形を模したバー。読み込み中も止まらない。
        constexpr int kWaveBars = 36;
        const int waveWidth = layout.Scale(560.0f);
        const int waveY = layout.Scale(478.0f);
        for (int i = 0; i < kWaveBars; ++i) {
            const float phase = elapsedSeconds_ * 7.0f + i * 0.55f;
            const float barRate =
                0.25f + 0.75f * std::abs(std::sin(phase)) *
                            (0.4f + 0.6f * loadingDisplayRate_);
            const int barHeight =
                std::max(2, static_cast<int>(layout.Scale(30.0f) * barRate));
            const int barX = centerX - waveWidth / 2 +
                             waveWidth * i / kWaveBars;
            const bool isLoadedPart =
                static_cast<float>(i) / kWaveBars <= loadingDisplayRate_;
            SetDrawBlendMode(DX_BLENDMODE_ALPHA, alpha);
            DrawBox(barX, waveY - barHeight / 2,
                    barX + std::max(2, layout.Scale(7.0f)),
                    waveY + barHeight / 2,
                    isLoadedPart ? ToColor(LoadingSettings().progressColor)
                                 : GetColor(120, 40, 40),
                    TRUE);
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        // 進捗バーと項目名。
        const int barWidth = layout.Scale(
            640.0f * LoadingSettings().progressWidthScale);
        const int barHeight = layout.Scale(
            16.0f * LoadingSettings().progressHeightScale);
        const int barX = centerX - barWidth / 2 +
                         layout.Scale(LoadingSettings().progressOffsetX);
        const int barY = layout.Scale(528.0f +
                                      LoadingSettings().progressOffsetY);
        UiDraw::DrawGauge(barX, barY, barWidth, barHeight, loadingDisplayRate_,
                          ToColor(LoadingSettings().progressColor), alpha, 8);
        UiDraw::DrawTextFormat(
            centerX, barY + layout.Scale(26.0f), UiDraw::ColorText(),
            UiDraw::FontRole::Body, scale, alpha, UiDraw::TextAlign::Center,
            "NOW LOADING  %d%%",
            static_cast<int>(loadingDisplayRate_ * 100.0f));
        if (!loadingItemName_.empty()) {
            UiDraw::DrawText(centerX, barY + layout.Scale(56.0f),
                             loadingItemName_.c_str(), UiDraw::ColorMuted(),
                             UiDraw::FontRole::Caption, scale, alpha,
                             UiDraw::TextAlign::Center);
        }
#ifdef _DEBUG
        if (!loadingDebugText_.empty()) {
            UiDraw::DrawText(centerX, barY + layout.Scale(82.0f),
                             loadingDebugText_.c_str(),
                             GetColor(255, 180, 120), UiDraw::FontRole::Caption,
                             scale * 0.82f, alpha, UiDraw::TextAlign::Center);
        }
#endif
        const char* tips[] = {
            "TIP : SHOOT THE COIN AT ITS PEAK FOR A JUST REFLECT",
            "TIP : A REFLECTED SHOT BUILDS THE WEAK GAUGE FAST",
            "TIP : DODGE THROUGH ENEMY FIRE TO KEEP YOUR STYLE",
        };
        const int tipIndex =
            static_cast<int>(elapsedSeconds_ / 3.5f) % 3;
        if (LoadingSettings().showTips) {
            UiDraw::DrawText(centerX, footerY, tips[tipIndex],
                             UiDraw::ColorMuted(),
                             UiDraw::FontRole::Caption, scale, 190,
                             UiDraw::TextAlign::Center);
        }
        break;
    }
    case State::BattleTransition: {
        const float rate = ClampRate(stateSeconds_ / kBattleTransitionSeconds);
        // 金色の閃光から黒へ落とし、戦闘画面へつなぐ。
        if (rate < 0.45f) {
            SetDrawBlendMode(DX_BLENDMODE_ADD,
                             static_cast<int>(170.0f * (rate / 0.45f)));
            DrawBox(0, 0, layout.screenWidth, layout.screenHeight,
                    GetColor(255, 214, 140), TRUE);
        } else {
            SetDrawBlendMode(DX_BLENDMODE_ALPHA,
                             static_cast<int>(255.0f * (rate - 0.45f) / 0.55f));
            DrawBox(0, 0, layout.screenWidth, layout.screenHeight,
                    GetColor(0, 0, 0), TRUE);
        }
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
        break;
    }
    }
    (void)centerY;
}

void TitleScene::SetLoadingProgress(float rate, const std::string& itemName,
                                    const std::string& debugText)
{
    loadingRate_ = ClampRate(rate);
    loadingItemName_ = itemName;
    loadingDebugText_ = debugText;
}

void TitleScene::BeginBattleTransition()
{
    loadingRate_ = 1.0f;
    loadingDisplayRate_ = 1.0f;
    transitionDirection_ = 1;
    SetState(State::BattleTransition);
    SpawnSparks(VGet(0.0f, 2.4f, 0.0f), 50, 5.0f);
    if (audioManager_ != nullptr) {
        audioManager_->Play(SoundEffect::BattleStart);
    }
}

bool TitleScene::IsBattleTransitionFinished() const
{
    return state_ == State::BattleTransition &&
           stateSeconds_ >= kBattleTransitionSeconds;
}
