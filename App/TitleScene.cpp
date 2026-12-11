/// @file TitleScene.cpp
/// @brief タイトル画面の手続き生成背景と演出の実装。

#include "TitleScene.h"

#include <algorithm>
#include <cmath>

#include "../Sys/Input.h"
#include "../Sys/TuningConfig.h"
#include "../Sys/UiDraw.h"

namespace {

/// @brief 三角形1枚分の頂点をジオメトリへ追加する。
void AddTriangle(std::vector<VERTEX3D>& geometry,
                 const VECTOR& position0,
                 const VECTOR& position1,
                 const VECTOR& position2,
                 const VECTOR& normal,
                 const COLOR_U8& diffuseColor)
{
    VERTEX3D vertex{};
    vertex.norm = normal;
    vertex.dif = diffuseColor;
    vertex.spc = GetColorU8(0, 0, 0, 0);
    vertex.u = vertex.v = vertex.su = vertex.sv = 0.0f;

    vertex.pos = position0;
    geometry.push_back(vertex);
    vertex.pos = position1;
    geometry.push_back(vertex);
    vertex.pos = position2;
    geometry.push_back(vertex);
}

/// @brief 内側から見える箱（通路の壁・床・天井）を追加する。
void AddBoxInside(std::vector<VERTEX3D>& geometry,
                  const VECTOR& minimum,
                  const VECTOR& maximum,
                  const COLOR_U8& diffuseColor)
{
    const VECTOR p000 = VGet(minimum.x, minimum.y, minimum.z);
    const VECTOR p001 = VGet(minimum.x, minimum.y, maximum.z);
    const VECTOR p010 = VGet(minimum.x, maximum.y, minimum.z);
    const VECTOR p011 = VGet(minimum.x, maximum.y, maximum.z);
    const VECTOR p100 = VGet(maximum.x, minimum.y, minimum.z);
    const VECTOR p101 = VGet(maximum.x, minimum.y, maximum.z);
    const VECTOR p110 = VGet(maximum.x, maximum.y, minimum.z);
    const VECTOR p111 = VGet(maximum.x, maximum.y, maximum.z);

    AddTriangle(geometry, p100, p111, p110, VGet(-1.0f, 0.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p100, p101, p111, VGet(-1.0f, 0.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p000, p010, p011, VGet(1.0f, 0.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p000, p011, p001, VGet(1.0f, 0.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p010, p110, p111, VGet(0.0f, -1.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p010, p111, p011, VGet(0.0f, -1.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p000, p001, p101, VGet(0.0f, 1.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p000, p101, p100, VGet(0.0f, 1.0f, 0.0f), diffuseColor);
    AddTriangle(geometry, p001, p011, p111, VGet(0.0f, 0.0f, -1.0f), diffuseColor);
    AddTriangle(geometry, p001, p111, p101, VGet(0.0f, 0.0f, -1.0f), diffuseColor);
    AddTriangle(geometry, p000, p100, p110, VGet(0.0f, 0.0f, 1.0f), diffuseColor);
    AddTriangle(geometry, p000, p110, p010, VGet(0.0f, 0.0f, 1.0f), diffuseColor);
}

} // namespace

TitleScene::~TitleScene()
{
    if (sceneGraphHandle_ != -1) {
        DeleteGraph(sceneGraphHandle_);
    }
    if (titleFontHandle_ != -1) {
        DeleteFontToHandle(titleFontHandle_);
    }
    if (subFontHandle_ != -1) {
        DeleteFontToHandle(subFontHandle_);
    }
}

void TitleScene::Initialize()
{

    // 描画先の大きさを実際の画面に合わせる。
    GetDrawScreenSize(&screenWidth_, &screenHeight_);
    Reset();
    sceneGraphHandle_ = MakeScreen(screenWidth_, screenHeight_, TRUE);
    titleFontHandle_ =
        CreateFontToHandle("Meiryo UI", 56, 6, DX_FONTTYPE_ANTIALIASING_8X8);
    subFontHandle_ =
        CreateFontToHandle("Meiryo UI", 24, 4, DX_FONTTYPE_ANTIALIASING_8X8);

    SetUseZBuffer3D(TRUE);
    SetWriteZBuffer3D(TRUE);
    SetUseBackCulling(TRUE);
    SetUseLighting(FALSE);

    SetFogEnable(TRUE);
    SetFogColor(8, 12, 14);
    SetFogStartEnd(500.0f, 2200.0f);
}
void TitleScene::Reset()
{
    elapsedSeconds_ = 0.0f;
    isStartRequested_ = false;
}

bool TitleScene::Update(float deltaTime, const InputState& input)
{
    elapsedSeconds_ += deltaTime;
    if (input.isConfirmPressed) {
        isStartRequested_ = true;
    }
    return isStartRequested_;
}

void TitleScene::Draw()
{
    const int screenWidth = screenWidth_;
    const int screenHeight = screenHeight_;

    const float cameraSpeed = 70.0f;
    const float cameraZ = -180.0f + elapsedSeconds_ * cameraSpeed;

    const float cameraSway = std::sin(elapsedSeconds_ * 1.7f) * 6.0f;
    const float cameraBob = std::sin(elapsedSeconds_ * 2.1f) * 3.0f;
    const float cameraYaw = std::sin(elapsedSeconds_ * 0.7f) * 0.10f;
    const float cameraPitch = std::sin(elapsedSeconds_ * 0.9f) * 0.05f;

    const VECTOR cameraPosition = VGet(cameraSway, 120.0f + cameraBob, cameraZ);
    const VECTOR cameraForward =
        VGet(std::sin(cameraYaw) * std::cos(cameraPitch), -std::sin(cameraPitch),
             std::cos(cameraYaw) * std::cos(cameraPitch));
    const VECTOR cameraTarget = VAdd(cameraPosition, cameraForward);

    float flickerRate = 1.0f;
    if (std::fmod(elapsedSeconds_, 9.0f) > 8.70f) {
        flickerRate = 0.25f;
    }
    if (std::fmod(elapsedSeconds_, 13.0f) > 12.88f) {
        flickerRate = 0.10f;
    }

    const auto scaleColor = [flickerRate](const COLOR_U8& color) {
        return GetColorU8(static_cast<int>(color.r * flickerRate),
                          static_cast<int>(color.g * flickerRate),
                          static_cast<int>(color.b * flickerRate), color.a);
    };

    const COLOR_U8 metalColor = scaleColor(GetColorU8(120, 130, 140, 255));
    const COLOR_U8 darkColor = scaleColor(GetColorU8(65, 72, 80, 255));
    const COLOR_U8 panelColor = scaleColor(GetColorU8(92, 102, 112, 255));
    const COLOR_U8 ledColor = scaleColor(GetColorU8(40, 220, 255, 255));
    const COLOR_U8 warningOnColor = scaleColor(GetColorU8(255, 60, 40, 255));
    const COLOR_U8 warningOffColor = scaleColor(GetColorU8(70, 15, 12, 255));

    // まず専用の描画先へ3D背景と文字を描く。
    SetDrawScreen(sceneGraphHandle_);
    ClearDrawScreen();
    DrawBox(0, 0, screenWidth, screenHeight, GetColor(0, 0, 0), TRUE);

    SetCameraPositionAndTarget_UpVecY(cameraPosition, cameraTarget);

    geometry_.clear();
    geometry_.reserve(4096);
    const auto addBox = [this](const VECTOR& minimum, const VECTOR& maximum,
                               const COLOR_U8& color) {
        AddBoxInside(geometry_, minimum, maximum, color);
    };

    constexpr float kHalfWidth = 220.0f;
    constexpr float kFloorHeight = 0.0f;
    constexpr float kCeilingHeight = 260.0f;
    constexpr float kSegmentLength = 240.0f;

    const float segmentStartZ = cameraZ - 200.0f;
    const float segmentEndZ = cameraZ + 3200.0f;
    const int firstSegment =
        static_cast<int>(std::floor(segmentStartZ / kSegmentLength));
    const int lastSegment =
        static_cast<int>(std::ceil(segmentEndZ / kSegmentLength));

    // 通路を一定長の区間に分け、カメラ前方へ繰り返し配置する。
    for (int i = firstSegment; i <= lastSegment; ++i) {
        const float segmentNearZ = static_cast<float>(i) * kSegmentLength;
        const float segmentFarZ = segmentNearZ + kSegmentLength;

        addBox(VGet(-kHalfWidth, kFloorHeight - 22, segmentNearZ),
               VGet(kHalfWidth, kFloorHeight, segmentFarZ), darkColor);
        addBox(VGet(-kHalfWidth, kCeilingHeight, segmentNearZ),
               VGet(kHalfWidth, kCeilingHeight + 22, segmentFarZ), darkColor);

        addBox(VGet(-kHalfWidth - 22, kFloorHeight, segmentNearZ),
               VGet(-kHalfWidth, kCeilingHeight, segmentFarZ), metalColor);
        addBox(VGet(kHalfWidth, kFloorHeight, segmentNearZ),
               VGet(kHalfWidth + 22, kCeilingHeight, segmentFarZ), metalColor);

        addBox(VGet(-kHalfWidth - 18, 40, segmentNearZ + 30),
               VGet(-kHalfWidth - 2, 140, segmentNearZ + 150), panelColor);
        addBox(VGet(kHalfWidth + 2, 60, segmentNearZ + 60),
               VGet(kHalfWidth + 18, 160, segmentNearZ + 190), panelColor);

        if ((i & 1) == 0) {
            addBox(VGet(-kHalfWidth, kCeilingHeight - 16, segmentNearZ),
                   VGet(kHalfWidth, kCeilingHeight + 6, segmentNearZ + 20), metalColor);
            addBox(VGet(-kHalfWidth - 6, kFloorHeight, segmentNearZ),
                   VGet(-kHalfWidth + 14, kCeilingHeight, segmentNearZ + 20), metalColor);
            addBox(VGet(kHalfWidth - 14, kFloorHeight, segmentNearZ),
                   VGet(kHalfWidth + 6, kCeilingHeight, segmentNearZ + 20), metalColor);
        }

        addBox(VGet(-kHalfWidth + 30, kCeilingHeight - 9, segmentNearZ),
               VGet(-kHalfWidth + 40, kCeilingHeight - 7, segmentFarZ), ledColor);
        addBox(VGet(kHalfWidth - 40, kCeilingHeight - 9, segmentNearZ),
               VGet(kHalfWidth - 30, kCeilingHeight - 7, segmentFarZ), ledColor);

        addBox(VGet(-kHalfWidth + 10, 200, segmentNearZ),
               VGet(-kHalfWidth + 22, 210, segmentFarZ), metalColor);
        addBox(VGet(-kHalfWidth + 24, 200, segmentNearZ),
               VGet(-kHalfWidth + 36, 210, segmentFarZ), metalColor);

        const float blinkPhase =
            std::fmod(elapsedSeconds_ + static_cast<float>(i) * 0.17f, 1.4f);
        const COLOR_U8 warningColor =
            blinkPhase < 0.14f ? warningOnColor : warningOffColor;
        addBox(VGet(-kHalfWidth + 55, 230, segmentNearZ + 10),
               VGet(-kHalfWidth + 75, 250, segmentNearZ + 30), warningColor);
    }

    if (!geometry_.empty()) {
        DrawPolygon3D(geometry_.data(), static_cast<int>(geometry_.size() / 3),
                      DX_NONE_GRAPH, FALSE);
    }

    const int blinkAlpha = static_cast<int>(
        120.0f + 120.0f * (0.5f + 0.5f * std::sin(elapsedSeconds_ * 3.0f)));
    if (tuningConfig_ != nullptr) {
        const UiDraw::Layout layout = UiDraw::GetLayout();
        if (UiDraw::BeginElement(tuningConfig_->GetValues().ui.title, 60,
                                 70)) {
            UiDraw::DrawText(60, 70, "THROALL`IN", UiDraw::ColorCyan(),
                             UiDraw::FontRole::Hero, layout.scale);
            UiDraw::DrawText(60, 140, "PRESS ENTER", UiDraw::ColorText(),
                             UiDraw::FontRole::Heading, layout.scale,
                             blinkAlpha);
        }
        UiDraw::EndElement();
    } else {
        DrawStringToHandle(60, 70, "THROALL`IN", GetColor(200, 240, 255),
                           titleFontHandle_);
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, blinkAlpha);
        DrawStringToHandle(60, 140, "PRESS ENTER", GetColor(220, 230, 240),
                           subFontHandle_);
        SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
    }

    // 裏画面へ転送し、その上へ演出を重ねる。
    SetDrawScreen(DX_SCREEN_BACK);
    DrawGraph(0, 0, sceneGraphHandle_, FALSE);

    // 走査線を重ねてモニター越しの質感を出す。
    for (int scanlineY = 0; scanlineY < screenHeight; scanlineY += 3) {
        const int scanlineAlpha = (scanlineY % 6 == 0) ? 22 : 10;
        SetDrawBlendMode(DX_BLENDMODE_ALPHA, scanlineAlpha);
        DrawLine(0, scanlineY, screenWidth, scanlineY, GetColor(0, 0, 0));
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);

    // ノイズを重ねる。
    constexpr int kNoiseDotCount = 900;
    SetDrawBlendMode(DX_BLENDMODE_ALPHA, 28);
    std::uniform_int_distribution<int> xDistribution(0, screenWidth - 1);
    std::uniform_int_distribution<int> yDistribution(0, screenHeight - 1);
    std::uniform_int_distribution<int> brightnessDistribution(140, 254);
    for (int i = 0; i < kNoiseDotCount; ++i) {
        const int x = xDistribution(randomEngine_);
        const int y = yDistribution(randomEngine_);
        const int brightness = brightnessDistribution(randomEngine_);
        DrawPixel(x, y, GetColor(brightness, brightness, brightness));
    }
    SetDrawBlendMode(DX_BLENDMODE_NOBLEND, 0);
}
