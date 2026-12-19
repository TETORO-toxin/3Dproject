/// @file EnemyHud.cpp
/// @brief 敵HUDの描画実装。

#include "EnemyHud.h"

#include <algorithm>
#include <cmath>

#include "../Sys/UiDraw.h"
#include "Enemy.h"
#include "ScreenProjection.h"

namespace {

/// @brief 敵の役割に応じたHPバーの色。
unsigned int HitPointColor(EnemyType type)
{
    switch (type) {
    case EnemyType::Shooter:
        return UiDraw::ColorCyan();
    case EnemyType::Heavy:
        return UiDraw::ColorGold();
    case EnemyType::Shield:
        return GetColor(255, 210, 80);
    case EnemyType::Boss:
        return UiDraw::ColorMagenta();
    case EnemyType::Melee:
    default:
        return UiDraw::ColorMagenta();
    }
}

/// @brief 敵の役割を示す短いラベル。通常の近接型は表示しない。
const char* TypeLabel(EnemyType type)
{
    switch (type) {
    case EnemyType::Shooter:
        return "SHOOTER";
    case EnemyType::Heavy:
        return "HEAVY";
    case EnemyType::Shield:
        return "SHIELD - COIN ONLY";
    case EnemyType::Boss:
        return "BOSS";
    case EnemyType::Melee:
    default:
        return nullptr;
    }
}

} // namespace

namespace EnemyHud {

void Draw(const Enemy& enemy, bool isLockedOn)
{
    if (enemy.IsDead()) {
        return;
    }
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;

    // 頭上表示の基準点。実際に表示されているモデルの頭頂へ
    // 余白を足し、どのモデルでも頭の上へパネルを浮かせる。
    constexpr float kOverheadMargin = 0.35f;
    const VECTOR headPosition = VAdd(
        enemy.GetOverheadPosition(), VGet(0.0f, kOverheadMargin, 0.0f));
    const VECTOR screenPosition = ConvWorldPosToScreenPos(headPosition);
    const int centerX = static_cast<int>(screenPosition.x);
    const int centerY = static_cast<int>(screenPosition.y);
    // 画面外やカメラ後方だけを弾く。呼び出し側で前方深度を確認済みのため、
    // ここでは投影中心が画面内かだけを見る。画面端ではパネルを寄せて出す。
    if (!ScreenProjection::IsVisible(1.0f, screenPosition.x,
                                     screenPosition.y, layout.screenWidth,
                                     layout.screenHeight)) {
        return;
    }

    if (enemy.GetType() == EnemyType::Boss) {
        // ボスのHP等は画面上部のバーへ集約し、頭上は攻撃予告だけ残す。
        if (enemy.IsAttacking() && enemy.GetTelegraphStrength() > 0.01f) {
            const float bossPulse =
                0.5f + 0.5f *
                           std::sin(static_cast<float>(GetNowCount()) *
                                    0.012f);
            const float progress =
                std::clamp(enemy.GetAttackWindupProgress(), 0.0f, 1.0f);
            const int markerY =
                std::max(layout.Scale(18.0f), centerY);
            UiDraw::DrawWarningMarker(
                centerX, markerY,
                layout.Scale(15.0f + 9.0f * progress) +
                    static_cast<int>(3.0f * bossPulse * scale),
                200 + static_cast<int>(55.0f * bossPulse));
            // 判定までの進み具合をバーでも示し、避ける／ジャストを
            // 狙う判断の材料にする。
            const int gaugeWidth = layout.Scale(72.0f);
            UiDraw::DrawGauge(centerX - gaugeWidth / 2,
                              markerY + layout.Scale(24.0f), gaugeWidth,
                              layout.Scale(6.0f), progress,
                              progress > 0.82f ? GetColor(255, 240, 220)
                                               : UiDraw::ColorRed(),
                              245, 4);
        }
        return;
    }

    const bool isHeavy = enemy.GetType() == EnemyType::Heavy ||
                         enemy.GetType() == EnemyType::Boss;
    const int barWidth = layout.Scale(
        enemy.GetType() == EnemyType::Boss
            ? 132.0f
            : (enemy.GetType() == EnemyType::Shield
                   ? 118.0f
                   : (isHeavy ? 104.0f : 76.0f)));
    const int padding = layout.Scale(7.0f);
    const int panelWidth = barWidth + padding * 2;
    const int panelHeight = layout.Scale(40.0f);
    const int panelMargin = layout.Scale(4.0f);
    const int panelX = std::clamp(centerX - panelWidth / 2, panelMargin,
                                  std::max(panelMargin, layout.screenWidth -
                                                            panelWidth -
                                                            panelMargin));
    // パネルの下端を頭上の基準点に合わせ、常にモデルの上へ出す。
    // 画面下方向へクランプすると体へ被るため、上端の余白だけを守り、
    // 下へは押し戻さない（基準点が画面外なら上で弾かれている）。
    const int panelBottom = centerY;
    const int panelY =
        std::max(panelMargin, panelBottom - panelHeight);

    // 明滅は実時間で刻み、スローモーション中も警告として読めるようにする。
    const float pulse =
        0.5f + 0.5f * std::sin(static_cast<float>(GetNowCount()) * 0.012f);
    const bool isWeak = enemy.IsWeak() || enemy.IsDown();
    const unsigned int edgeColor = isWeak ? UiDraw::ColorMagenta()
                                 : enemy.IsWeakMarked() || isLockedOn
                                     ? UiDraw::ColorGold()
                                     : UiDraw::ColorCyanDim();
    const int edgeAlpha = isWeak ? 170 + static_cast<int>(85.0f * pulse) : 190;

    UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                             layout.Scale(8.0f), UiDraw::ColorPanel(), 165,
                             edgeColor, edgeAlpha);
    // 左端のアクセントで敵の役割色を示し、HPバーと対応付ける。
    UiDraw::DrawSlantedQuad(panelX + layout.Scale(3.0f), panelY + layout.Scale(4.0f),
                            layout.Scale(4.0f), panelHeight - layout.Scale(8.0f),
                            layout.Scale(3.0f), HitPointColor(enemy.GetType()),
                            220);

    const int barX = panelX + padding + layout.Scale(4.0f);
    const int innerWidth = barWidth - layout.Scale(4.0f);
    const int labelY = panelY + layout.Scale(3.0f);

    // 上段は役割ラベル、WEAK中は状態表示を優先する。
    if (enemy.IsDown()) {
        // 残り秒数と追撃の合図を並べ、今攻めるべき状態だと伝える。
        UiDraw::DrawTextFormat(barX, labelY, UiDraw::ColorGold(),
                               UiDraw::FontRole::Caption, scale,
                               190 + static_cast<int>(65.0f * pulse),
                               UiDraw::TextAlign::Left, "DOWN! %.1f",
                               enemy.GetDownTimer());
        UiDraw::DrawText(panelX + panelWidth - padding, labelY, "追撃",
                         UiDraw::ColorGold(), UiDraw::FontRole::Caption,
                         scale, 190 + static_cast<int>(65.0f * pulse),
                         UiDraw::TextAlign::Right);
    } else if (isWeak) {
        UiDraw::DrawText(barX, labelY, "WEAK!", UiDraw::ColorMagenta(),
                         UiDraw::FontRole::Caption, scale,
                         190 + static_cast<int>(65.0f * pulse));
        UiDraw::DrawText(panelX + panelWidth - padding, labelY, "追撃",
                         UiDraw::ColorMagenta(), UiDraw::FontRole::Caption,
                         scale, 190 + static_cast<int>(65.0f * pulse),
                         UiDraw::TextAlign::Right);
    } else if (const char* label = TypeLabel(enemy.GetType())) {
        UiDraw::DrawText(barX, labelY, label, UiDraw::ColorMuted(),
                         UiDraw::FontRole::Caption, scale, 220);
    }
    // 弱点マーク中は右側へ金色で示し、銃で撃つ相手だと分かるようにする。
    if (!isWeak && enemy.IsWeakMarked()) {
        UiDraw::DrawTextFormat(panelX + panelWidth - padding, labelY,
                               UiDraw::ColorGold(), UiDraw::FontRole::Caption,
                               scale,
                               190 + static_cast<int>(65.0f * pulse),
                               UiDraw::TextAlign::Right, "弱点 %.0f",
                               enemy.GetWeakMarkTimer());
    } else if (!isWeak &&
               (TypeLabel(enemy.GetType()) == nullptr || isHeavy)) {
        UiDraw::DrawText(panelX + panelWidth - padding, labelY, "WEAK",
                         UiDraw::ColorCyanDim(), UiDraw::FontRole::Caption,
                         scale, 200, UiDraw::TextAlign::Right);
    }

    // HPバー。残りが少ないほど赤へ寄せ、倒し切る判断をしやすくする。
    const float hitPointRate = enemy.GetMaxHitPoints() > 0.0f
                                   ? std::clamp(enemy.GetHitPoints() /
                                                    enemy.GetMaxHitPoints(),
                                                0.0f, 1.0f)
                                   : 0.0f;
    const unsigned int hitPointColor =
        hitPointRate <= 0.3f ? UiDraw::ColorRed() : HitPointColor(enemy.GetType());
    const int hitPointY = panelY + layout.Scale(19.0f);
    UiDraw::DrawGauge(barX, hitPointY, innerWidth, layout.Scale(8.0f),
                      hitPointRate, hitPointColor, 245, isHeavy ? 8 : 5);
    // 被弾直後は白く光らせ、命中したことを頭上でも伝える。
    const float hitFlashRate = std::clamp(enemy.GetHitFlashTimer() / 0.14f, 0.0f, 1.0f);
    if (hitFlashRate > 0.0f) {
        UiDraw::DrawSlantedQuad(barX, hitPointY, innerWidth, layout.Scale(8.0f),
                                layout.Scale(4.0f), GetColor(255, 255, 255),
                                static_cast<int>(150.0f * hitFlashRate));
    }

    // WEAKゲージ。満タンに近づくほどマゼンタへ寄せて太くし、
    // 打ち上げが近いことを蓄積の見た目で伝える。大ダウン中は
    // 同じ場所を残り時間ゲージへ切り替え、終わり際が分かる。
    const float weakRate = std::clamp(enemy.GetWeakGauge() / 100.0f, 0.0f, 1.0f);
    const bool isDown = enemy.IsDown();
    const unsigned int weakColor =
        isDown ? UiDraw::ColorGold()
        : isWeak || weakRate >= 0.8f ? UiDraw::ColorMagenta()
                                     : UiDraw::ColorCyan();
    UiDraw::DrawGauge(
        barX, panelY + layout.Scale(30.0f), innerWidth,
        layout.Scale(isDown || weakRate >= 0.8f ? 7.0f : 5.0f),
        isDown ? enemy.GetDownRemainingRate() : weakRate, weakColor,
        isDown || weakRate >= 0.8f
            ? 200 + static_cast<int>(55.0f * pulse)
            : 235,
        10);

    if (isLockedOn) {
        // ロック中だけ対象を囲い、通常の敵と区別する。
        const int bracketHalfWidth = panelWidth / 2 + layout.Scale(12.0f);
        const int bracketTop = panelY - layout.Scale(10.0f);
        const int bracketBottom = centerY + layout.Scale(34.0f);
        UiDraw::DrawCornerBrackets(
            centerX, (bracketTop + bracketBottom) / 2, bracketHalfWidth,
            (bracketBottom - bracketTop) / 2, layout.Scale(16.0f),
            UiDraw::ColorGold(), std::max(1.8f, 2.4f * scale), 240);
        const int diamondRadius =
            layout.Scale(6.0f) + static_cast<int>(2.0f * pulse * scale);
        UiDraw::DrawDiamond(centerX, bracketTop - layout.Scale(2.0f),
                            diamondRadius, UiDraw::ColorGold(), true, 1.6f,
                            220);
    }

    if (enemy.IsAttacking() && enemy.GetTelegraphStrength() > 0.01f) {
        // 予備動作の警告。判定が近づくほど大きくし、進行バーも添えて
        // 視界の端でも気付けて、避けるタイミングが読めるようにする。
        const float progress =
            std::clamp(enemy.GetAttackWindupProgress(), 0.0f, 1.0f);
        const int warningSize =
            layout.Scale(13.0f + 10.0f * progress) +
            static_cast<int>(3.0f * pulse * scale);
        const int warningY = std::max(
            layout.Scale(18.0f),
            panelY - layout.Scale(isLockedOn ? 44.0f : 30.0f));
        UiDraw::DrawWarningMarker(centerX, warningY, warningSize,
                                  200 + static_cast<int>(55.0f * pulse));
        const int gaugeWidth = layout.Scale(56.0f);
        UiDraw::DrawGauge(centerX - gaugeWidth / 2,
                          warningY + layout.Scale(20.0f), gaugeWidth,
                          layout.Scale(5.0f), progress,
                          progress > 0.82f ? GetColor(255, 240, 220)
                                           : UiDraw::ColorRed(),
                          245, 4);
    }
}


void DrawBossBar(const Enemy& enemy)
{
    if (enemy.IsDead() || enemy.GetType() != EnemyType::Boss) {
        return;
    }
    const UiDraw::Layout layout = UiDraw::GetLayout();
    const float scale = layout.scale;
    const int panelWidth =
        std::min(layout.Scale(640.0f), layout.screenWidth * 3 / 5);
    const int panelHeight = layout.Scale(58.0f);
    const int panelX = (layout.screenWidth - panelWidth) / 2;
    // ウェーブ表示の下へ置き、上部中央で重ならないようにする。
    const int panelY = layout.Scale(96.0f);
    const float pulse =
        0.5f + 0.5f * std::sin(static_cast<float>(GetNowCount()) * 0.012f);
    const bool isDown = enemy.IsDown();
    const unsigned int edgeColor =
        isDown ? UiDraw::ColorGold() : UiDraw::ColorMagenta();
    UiDraw::DrawSlantedPanel(panelX, panelY, panelWidth, panelHeight,
                             layout.Scale(10.0f), UiDraw::ColorPanel(), 185,
                             edgeColor,
                             isDown ? 190 + static_cast<int>(65.0f * pulse)
                                    : 220);
    const int padding = layout.Scale(14.0f);
    const int barX = panelX + padding;
    const int barWidth = panelWidth - padding * 2;
    UiDraw::DrawText(barX, panelY + layout.Scale(5.0f), "BOSS",
                     UiDraw::ColorMagenta(), UiDraw::FontRole::Heading,
                     scale, 255);
    if (isDown) {
        UiDraw::DrawTextFormat(panelX + panelWidth / 2,
                               panelY + layout.Scale(5.0f),
                               UiDraw::ColorGold(),
                               UiDraw::FontRole::Heading, scale,
                               190 + static_cast<int>(65.0f * pulse),
                               UiDraw::TextAlign::Center,
                               "DOWN! %.1f  追撃チャンス",
                               enemy.GetDownTimer());
    } else if (enemy.IsWeak()) {
        UiDraw::DrawText(panelX + panelWidth / 2,
                         panelY + layout.Scale(5.0f), "WEAK!",
                         UiDraw::ColorMagenta(), UiDraw::FontRole::Heading,
                         scale, 255, UiDraw::TextAlign::Center);
    } else if (enemy.IsAttacking()) {
        UiDraw::DrawText(panelX + panelWidth / 2,
                         panelY + layout.Scale(5.0f), "WARNING",
                         UiDraw::ColorRed(), UiDraw::FontRole::Heading,
                         scale, 200 + static_cast<int>(55.0f * pulse),
                         UiDraw::TextAlign::Center);
    }
    UiDraw::DrawTextFormat(panelX + panelWidth - padding,
                           panelY + layout.Scale(7.0f),
                           UiDraw::ColorMuted(), UiDraw::FontRole::Caption,
                           scale, 230, UiDraw::TextAlign::Right,
                           "%.0f / %.0f", enemy.GetHitPoints(),
                           enemy.GetMaxHitPoints());
    const float hitPointRate = enemy.GetMaxHitPoints() > 0.0f
                                   ? std::clamp(enemy.GetHitPoints() /
                                                    enemy.GetMaxHitPoints(),
                                                0.0f, 1.0f)
                                   : 0.0f;
    UiDraw::DrawGauge(barX, panelY + layout.Scale(30.0f), barWidth,
                      layout.Scale(12.0f), hitPointRate,
                      hitPointRate <= 0.3f ? UiDraw::ColorRed()
                                           : UiDraw::ColorMagenta(),
                      250, 12);
    const float hitFlashRate =
        std::clamp(enemy.GetHitFlashTimer() / 0.14f, 0.0f, 1.0f);
    if (hitFlashRate > 0.0f) {
        UiDraw::DrawSlantedQuad(barX, panelY + layout.Scale(30.0f),
                                barWidth, layout.Scale(12.0f),
                                layout.Scale(5.0f), GetColor(255, 255, 255),
                                static_cast<int>(130.0f * hitFlashRate));
    }
    const float weakRate =
        std::clamp(enemy.GetWeakGauge() / 100.0f, 0.0f, 1.0f);
    // 大ダウン中はWEAK蓄積ではなく残り時間を示す。
    UiDraw::DrawGauge(barX, panelY + layout.Scale(47.0f), barWidth,
                      layout.Scale(isDown ? 7.0f : 5.0f),
                      isDown ? enemy.GetDownRemainingRate() : weakRate,
                      isDown || weakRate >= 0.8f
                          ? UiDraw::ColorGold()
                          : UiDraw::ColorCyan(),
                      240, 10);
}

} // namespace EnemyHud
