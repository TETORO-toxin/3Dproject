/// @file SceneLighting.h
/// @brief 方向光・点光源・シャドウマップによるシーンライティング。

#pragma once

#include <utility>
#include <vector>

#include "DxLib.h"

struct TuningValues;

/// @brief DxLibのライトとシャドウマップをまとめて管理する。
/// @details 同時に有効化できるライトは標準ライトを含めて3つまでのため、
///          標準ライトを方向光とし、点光源は注視点に近い2つだけを
///          ハンドルへ割り当てる。シャドウマップの作成や描画に失敗した
///          場合は影なしの従来描画へ戻し、ゲームを止めない。
namespace SceneLighting {

/// @brief 設定から方向光・環境光・点光源を適用する。
/// @param tuning 現在の設定値。
/// @param focusPosition 点光源の選択基準になる位置（通常はプレイヤー）。
/// @param elapsedSeconds 非常灯の明滅に使う経過秒。
void Apply(const TuningValues& tuning, const VECTOR& focusPosition,
           float elapsedSeconds);

/// @brief シャドウマップへの描画を開始する。
/// @details 成功したら呼び出し側が影を落とす物だけを描き、
///          EndShadowPass を呼ぶ。描画先とカメラが切り替わるため、
///          終了後は描画先を戻し、カメラを設定し直すこと。
/// @return 開始できたら true。無効・失敗時は false で、従来描画になる。
bool BeginShadowPass(const TuningValues& tuning,
                     const VECTOR& focusPosition);

/// @brief シャドウマップへの描画を終了する。
void EndShadowPass();

/// @brief ソフトシャドウ（自前深度＋PCF）が現在有効か。
/// @details 有効時は影パスで深度テクスチャへ描き、受影は
///          DrawSoftShadowOverlay 系の乗算描画で行う。無効時は
///          DxLib標準シャドウマップの従来描画になる。
bool IsSoftShadowActive();

/// @brief ソフトシャドウの深度パス中か。
/// @details 深度テクスチャへは影を落とす物だけを描くため、
///          発光や線などの描画を止める判定に使う。
bool IsInSoftShadowDepthPass();

/// @brief ステージ等の頂点列をソフトシャドウの深度へ描く。
/// @details 深度パス中だけ呼ぶこと。頂点形式の変換と分割は
///          内部で行う。
void DrawSoftShadowCasterGeometry(const VERTEX3D* vertices,
                                  int triangleCount);

/// @brief モデル本体を影パスへ描く。
/// @details ソフトシャドウ時は深度シェーダーで描き、頂点形式が
///          混在するモデルは影を落とさない（色を深度へ書くと
///          影が壊れるため）。従来時はそのまま MV1DrawModel する。
void DrawShadowCasterModel(int modelHandle);

/// @brief ステージ不透明面へソフトシャドウの乗算描画を重ねる。
/// @details 本体を描いた直後、同じ頂点列で呼ぶ。ソフトシャドウが
///          無効なときは何もしない。ブレンドと深度書き込みは戻す。
void DrawSoftShadowOverlayGeometry(const VERTEX3D* vertices,
                                   int triangleCount);

/// @brief モデル本体へソフトシャドウの乗算描画を重ねる。
/// @param alpha 本体の不透明度（0〜255）。フェード中は影も薄くする。
/// @details 本体を描いた直後に呼ぶ。頂点形式が混在するモデルと
///          ソフトシャドウ無効時は何もしない。
void DrawSoftShadowOverlayModel(int modelHandle, int alpha);

/// @brief 床の平面反射用に、鏡像カメラでの描画を開始する。
/// @details 床面（y=0）でカメラを鏡像化し、ステージ・プレイヤー・
///          敵を反射テクスチャへ描く。呼び出し側はこの間に反射へ
///          映す物だけを描き、EndReflectionPass を呼ぶこと。描画先と
///          カメラが切り替わるため、終了後は描画先を戻し、カメラを
///          設定し直すこと。無効・シェーダー未コンパイル・描画先を
///          作れない場合は false で、従来表示のままになる。
/// @param cameraPosition 本描画のカメラ位置。
/// @param cameraTarget 本描画の注視点。
/// @param fieldOfViewRadians 本描画の画角（ラジアン）。
bool BeginReflectionPass(const TuningValues& tuning,
                         const VECTOR& cameraPosition,
                         const VECTOR& cameraTarget,
                         float fieldOfViewRadians);

/// @brief 鏡像カメラでの描画を終了し、反射テクスチャを使える状態にする。
void EndReflectionPass();

/// @brief 鏡像カメラでの描画中か。
/// @details 反射へ映さない物（遮蔽シルエット・攻撃軌跡・足元リング・
///          デバッグ表示など）を止める判定に使う。
bool IsInReflectionPass();

/// @brief 今フレームの反射テクスチャが使えるか。
bool IsReflectionReady();

/// @brief 反射テクスチャを無効にする。
/// @details 反射パスを描かない画面（プレビュー等）で、前の画面の
///          反射が残らないようにするために呼ぶ。
void InvalidateReflection();

/// @brief ボリュメトリック用に、カメラから見た深度の描画を開始する。
/// @details 呼び出し側はこの間にステージ不透明形状とモデル本体だけを
///          描き、EndVolumetricDepthPass を呼ぶこと（影パスと同じ描き方）。
///          深度はカメラからの実距離として浮動小数点テクスチャへ書く。
///          無効・シェーダー未コンパイル・描画先を作れない場合は false
///          で、従来の距離霧のままになる。描画先とカメラが切り替わる
///          ため、終了後は描画先を戻し、カメラを設定し直すこと。
/// @param cameraPosition 本描画のカメラ位置。
/// @param cameraTarget 本描画の注視点。
/// @param fieldOfViewRadians 本描画の画角（ラジアン）。
bool BeginVolumetricDepthPass(const TuningValues& tuning,
                              const VECTOR& cameraPosition,
                              const VECTOR& cameraTarget,
                              float fieldOfViewRadians);

/// @brief カメラ深度の描画を終了し、積分に使える状態にする。
void EndVolumetricDepthPass();

/// @brief カメラ深度パス中か。
/// @details 発光や線などの描画を止める判定に使う。モデル本体は
///          DrawShadowCasterModel 経由で深度として描かれる。
bool IsInVolumetricDepthPass();

/// @brief 今フレームのカメラ深度が使えるか。
/// @details 使える間は指数霧が距離の減衰を担うため、ステージ側は
///          従来の距離霧を切って二重に霧を掛けない。
bool IsVolumetricReady();

/// @brief ボリュメトリックを無効にする。
/// @details 深度パスを描かない画面（プレビュー等）で、前の画面の
///          深度が残って霧が消えたままにならないように呼ぶ。
void InvalidateVolumetric();

/// @brief ステージ等の頂点列をカメラ深度へ描く。深度パス中だけ呼ぶ。
void DrawVolumetricCasterGeometry(const VERTEX3D* vertices,
                                  int triangleCount);

/// @brief 霧と光の滲みを現在の描画先（世界像）へ合成する。
/// @details 視線方向へレイマーチして散乱を積分し、指数霧の透過率で
///          世界像を減衰させてから散乱光を加える。方向光の遮蔽は
///          ソフトシャドウの深度で判定し、光の筋を作る。ポストプロセス
///          合成の前に呼ぶこと。UIは合成の後に描くため影響を受けない。
/// @param densityScale 濃さの倍率。WIPEOUT中など演出で薄める場合に使う。
/// @param isMonochrome 散乱光をモノクロにするか（WIPEOUT用）。
void DrawVolumetricOverlay(const TuningValues& tuning,
                           float densityScale, bool isMonochrome);

/// @brief ステージ等の頂点列へ反射を重ねる。
/// @param isMetal false は床の平面反射（投影サンプリング）、
///        true は金属の環境反射（法線と視線の反射方向でサンプリング）。
/// @param strengthScale 材質ごとの強さ倍率。
/// @param roughnessScale 材質ごとの粗さ倍率。
/// @details 本体を描いた直後、同じ頂点列で呼ぶ。反射が使えない
///          ときは何もしない。ブレンドと深度書き込みは戻す。
void DrawReflectionOverlayGeometry(const VERTEX3D* vertices,
                                   int triangleCount, bool isMetal,
                                   float strengthScale,
                                   float roughnessScale);

/// @brief 金属モデル（銃等）へ環境反射を重ねる。
/// @param alpha 本体の不透明度（0〜255）。
/// @details 本体を描いた直後に呼ぶ。頂点形式が混在するモデルと
///          反射が使えないときは何もしない。
void DrawReflectionOverlayModel(int modelHandle, int alpha);

/// @brief モデルのマテリアル環境光へ下限を付け、影の中でも質感を残す。
/// @details VRM等から変換したモデルはマテリアルの環境光が黒いことが
///          多く、そのままだと影で拡散光が消えた部分が真っ黒になって
///          テクスチャを塗りつぶしてしまう。元の環境光が下限より
///          明るいマテリアルはそのまま使う。
/// @param modelHandle 対象のモデルハンドル。
/// @param tuning 現在の設定値（lights.shadowFloor を使う）。
/// @param brightnessScale マテリアル色へ掛ける明るさ倍率。1で素材そのまま。
/// @details 拡散光・環境光・自己発光・鏡面反射を元の値から倍率で
///          作り直すため、倍率を下げても影の中の下限ごと暗くなり、
///          テクスチャの明暗は残る。敵モデルが浮いて明るい場合に使う。
void ApplyModelShadowFloor(int modelHandle, const TuningValues& tuning,
                           float brightnessScale = 1.0f);

/// @brief モデルを白黒映画のようなモノクロで描くための一時差し替え。
/// @details テクスチャは彩度だけを落とした複製へ差し替え、マテリアル色は
///          輝度を保った灰色へ寄せる。単色で塗りつぶさないため、テクスチャの
///          明暗とライティングの陰影・階調はそのまま残る。破棄時に元の
///          テクスチャとマテリアル色へ必ず戻すので、演出をスキップしても
///          色が残らない。複製テクスチャは初回だけ作って使い回す。
/// @brief モノクロ用テクスチャ複製を先に作っておく。
/// @details 複製は初回だけだが、大きなモデルでは演出開始の瞬間に
///          まとめて作ると固まって見える。モデル読み込み直後に
///          呼んでおき、WIPEOUT中は差し替えだけにする。
void PrewarmMonochromeTextures(int modelHandle);

/// @brief 画面モード変更後にシャドウマップとモノクロ複製を作り直させる。
/// @details どちらも描画先として作るハンドルで、画面モード変更で
///          復元されないことがある。解放しておき、次に使うときに
///          現在の画面で確保し直す。
void OnScreenModeChanged();

class ScopedModelMonochrome {
public:
    explicit ScopedModelMonochrome(int modelHandle);
    ~ScopedModelMonochrome();

    ScopedModelMonochrome(const ScopedModelMonochrome&) = delete;
    ScopedModelMonochrome& operator=(const ScopedModelMonochrome&) = delete;

private:
    struct MaterialColors {
        COLOR_F diffuse;
        COLOR_F ambient;
        COLOR_F specular;
        COLOR_F emissive;
    };

    int modelHandle_ = -1;
    std::vector<MaterialColors> originalMaterials_;
    // テクスチャ番号と元のグラフィックハンドルの組。
    std::vector<std::pair<int, int>> originalTextures_;
};

/// @brief トゥーン表示の輪郭線を描く拡大倍率。1なら輪郭線なし。
/// @details 本体よりわずかに拡大した像を輪郭色で先に描き、本体で
///          内側を覆うことでシルエットの縁だけを残す。拡大は呼び出し側が
///          モデルの倍率へ掛ける（プレイヤーと敵で倍率の付け方が違うため）。
float ToonOutlineScaleFactor(const TuningValues& tuning);

/// @brief 輪郭線描画の開始。輪郭色・不透明度・深度書き込み無効を設定する。
/// @param alpha 輪郭線の不透明度（0〜255）。本体のフェードに合わせる。
/// @details 深度を書かないため、後から描く本体が内側を覆える。
///          ライティングも切って輪郭色そのままで描く。
void BeginToonOutline(const TuningValues& tuning, int alpha);

/// @brief 輪郭線描画の終了。明るさ・ブレンド・深度・受け側を戻す。
void EndToonOutline();

/// @brief 段階シェーディングのオリジナルシェーダーがこのモデルで使えるか。
/// @details コンパイル済みシェーダーが無い、モデル内の頂点形式が
///          混在する、設定で切っている場合は false で、近似表示になる。
bool IsToonShaderAvailable(int modelHandle, const TuningValues& tuning);

/// @brief プレイヤー・敵の本体を描く。使えれば段階シェーディング、
///        使えなければ従来のマテリアル近似トゥーンで描く。
/// @param brightnessScale 種類別明るさ等の倍率。シェーダー側へも渡す。
/// @param alpha 本体の不透明度（0〜255）。カメラ接近フェードに合わせる。
/// @details 影パス・WIPEOUT中は呼び出し側で使わず、従来描画にすること。
///          描画後はシェーダー・ブレンド・深度・受け側を必ず戻す。
void DrawToonModel(int modelHandle, const TuningValues& tuning,
                   float brightnessScale, int alpha);

/// @brief 法線方向へ広げた輪郭線をオリジナルシェーダーで描く。
/// @return 描けたら true。false の場合は呼び出し側が拡大像で描く。
/// @details 現在のモデル変換のまま描くため、呼び出し側で倍率を
///          変える必要はない。深度は書かず、本体が内側を覆う。
bool DrawToonOutlineModel(int modelHandle, const TuningValues& tuning,
                          int alpha);

/// @brief 影を受ける描画の開始・終了。モデルとステージ不透明面で使う。
/// @details 有効時はライティング計算とシャドウマップ適用を入れ、
///          無効時はどちらも切って従来の頂点色描画へ戻す。
void SetReceiverEnabled(bool isEnabled);

/// @brief 動的ライティングが現在有効か。
bool IsDynamicLightingActive();

/// @brief シャドウマップが作成でき、影が実際に使える状態か。
bool IsShadowActive();

/// @brief シャドウマップへの描画中か。
/// @details 影パスではモデル本体だけを描き、輪郭光・盾・予兆・
///          軌跡などの発光や半透明を描かないために使う。
bool IsInShadowPass();

} // namespace SceneLighting
