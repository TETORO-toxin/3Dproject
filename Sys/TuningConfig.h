/// @file TuningConfig.h
/// @brief 外部ツールで調整するモデル・銃・カメラ等の設定。

#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <vector>

/// @brief 設定ファイル上の3次元オフセット。
/// @details 軸の意味は項目ごとに異なる。銃とコインでは
///          x=左右、y=上下、z=前後として扱う。
struct TuningVector3 {
    float x = 0.0f;
    float y = 0.0f;
    float z = 0.0f;
};

/// @brief 設定ファイル上のRGB色（各0〜255）。
struct TuningColor {
    int red = 255;
    int green = 255;
    int blue = 255;
};

/// @brief アニメーション1本分のファイルと再生時間。
struct AnimationTuning {
    std::string path; ///< ゲームが読む .mv1 パス。
    float durationSeconds = 1.0f;
    std::string sourcePath; ///< 元の .fbx パス。ゲームは読まない。
};


/// @brief 揺れものの衝突球1つ分。offsetとradiusはVRMのメートル単位。
struct SpringBoneColliderTuning {
    std::string bone; ///< 衝突球を取り付けるボーン名。
    TuningVector3 offset;
    float radius = 0.1f;
};

/// @brief 揺れものチェーン1本分の設定。
struct SpringBoneChainTuning {
    std::string name;
    std::vector<std::string> bones; ///< 根元から先端へのボーン名の並び。
    float stiffness = 1.0f;    ///< 硬さ。
    float dragPower = 0.4f;    ///< 減衰。
    float gravityPower = 1.0f; ///< 重力の強さ。
    TuningVector3 gravityDirection{0.0f, -1.0f, 0.0f};
    float hitRadius = 0.02f;   ///< 衝突判定の半径（メートル）。
    float angleLimitDegrees = 70.0f; ///< 元の向きからの最大角度。
    std::vector<SpringBoneColliderTuning> colliders;
};

/// @brief モデル1体分の揺れもの設定。チェーンが無ければ無効。
struct SpringBonesTuning {
    bool enabled = true;
    /// @brief VRMのメートルをモデル単位へ換算する倍率。
    /// @details FBX変換でセンチメートル単位になったモデルでは100。
    float unitScale = 100.0f;
    /// @brief 揺れの滑らかさ。速度の急な変化を均す割合。
    float motionSmoothness = 0.35f;
    /// @brief 先端の遅れ。先端ほど柔らかく遅れてついてくる割合。
    float tipFollow = 0.4f;
    std::vector<SpringBoneChainTuning> chains;
};

/// @brief プレイヤーモデルとアニメーションの設定。
struct PlayerTuning {
    std::string modelPath = "assets/models/mirai2.mv1";
    std::string modelSourcePath; ///< 元の .fbx パス。ゲームは読まない。
    /// @brief 後入れテクスチャの相対パス。順にテクスチャ枠へ差し替える。
    std::vector<std::string> texturePaths;
    float scale = 0.024f;
    TuningVector3 offset;
    float yawOffsetDegrees = 180.0f;
    AnimationTuning idle{"assets/models/mirai_Idle.mv1", 2.0f};
    AnimationTuning move{"assets/models/mirai_move2.mv1", 2.0f};
    AnimationTuning jump{"assets/models/mirai_jump.mv1", 0.65f};
    AnimationTuning dodge{"assets/models/mirai_dodge.mv1", 0.45f};
    AnimationTuning aim{"assets/models/mirai_Aim.mv1", 1.0f};
    AnimationTuning shoot{"", 0.35f};
    AnimationTuning coinThrow{"", 0.45f};
    AnimationTuning reload{"", 1.10f};
    AnimationTuning dash{"", 0.8f}; ///< 未設定時は移動へフォールバック。
    float moveSpeed = 9.6f;
    float aimingMoveSpeed = 8.6f;
    float jumpVelocity = 10.5f;
    float dashSpeedScale = 1.55f; ///< ダッシュ中の移動速度倍率。
    float aimUpperYawOffsetDegrees = 0.0f; ///< 構え上半身の正面ずれ補正（度）。
    float aimUpperPitchScale = 0.55f; ///< 照準上下へ上半身が追従する割合。
    float aimUpperTwistLimitDegrees = 60.0f; ///< 上半身ねじれ補正の上限（度）。
    float aimUpperPitchOffsetDegrees = 0.0f; ///< 構え上半身の上下ずれ補正（度）。
    float shootUpperYawOffsetDegrees = 0.0f; ///< 射撃モーション中の上半身の正面ずれ補正（度）。
    float shootUpperPitchOffsetDegrees = 0.0f; ///< 射撃モーション中の上半身の上下ずれ補正（度）。
    /// @brief 構え・射撃に共通のアームスペース位置ずれ（メートル）。
    /// @details x=左右、y=上下、z=前後。両腕の付け根へ同じだけ
    ///          ずらすため、手に付く銃モデルも一緒に動く。
    TuningVector3 armSpaceOffset;
    float armSpaceYawOffsetDegrees = 0.0f; ///< 共通アームスペースの左右回転（度）。
    float armSpacePitchOffsetDegrees = 0.0f; ///< 共通アームスペースの上下回転（度）。
    float armSpaceRollOffsetDegrees = 0.0f; ///< 共通アームスペースの傾き（度）。
    float maxHitPoints = 100.0f;
    float capsuleRadius = 0.42f; ///< 当たり判定カプセルの半径（メートル）。
    float capsuleHeight = 1.8f;  ///< 当たり判定カプセルの全高（メートル）。
    bool capsuleAutoFit = true;  ///< モデル実寸からカプセルを自動決定するか。
    SpringBonesTuning springBones;
};

/// @brief 敵1種類分のアニメーションスロット。
/// @details 空欄のスロットは敵共通アニメーションへフォールバックする
///          （被弾・ダウン・死亡は共通が無いため未設定なら演出なし）。
struct EnemyAnimationTuning {
    AnimationTuning idle{"", 0.0f};
    AnimationTuning move{"", 0.0f};
    AnimationTuning attack{"", 0.0f};
    AnimationTuning hit{"", 0.0f};   ///< 被弾リアクション。
    AnimationTuning down{"", 0.0f};  ///< WEAK・大ダウン中。
    AnimationTuning death{"", 0.0f}; ///< 死亡。再生中は少し残ってから消える。
};

/// @brief 敵の役割ごとの見た目・数値設定。
/// @details modelPath が空欄なら敵共通モデルを使う。種類別モデルを
///          入れた場合は yaw / pitch / rollOffsetDegrees と
///          animations も種類別に効く。
struct EnemyTypeTuning {
    float scale = 0.024f;
    TuningVector3 offset;
    float hitPoints = 70.0f;
    float moveSpeed = 4.7f;
    float attackDamage = 12.0f;
    float attackCooldownSeconds = 1.35f;
    float capsuleRadius = 0.45f; ///< 被弾カプセルの半径（メートル）。
    float capsuleHeight = 1.85f; ///< 被弾カプセルの全高（メートル）。
    bool capsuleAutoFit = true;  ///< モデル実寸からカプセルを自動決定するか。
    /// @brief 移動・押し出し・分離に使う半径（メートル）。0は自動。
    /// @details 被弾カプセル（頭まで含む実寸）とは分ける。実寸のまま
    ///          移動に使うと、壁・スロープ入口・敵同士で引っ掛かって
    ///          経路どおりに動けなくなる。0のときは種類ごとの上限で
    ///          自動決定し、値を入れるとその半径で固定する。
    float moveRadius = 0.0f;
    std::string modelPath;       ///< 種類別モデル。空欄は敵共通モデル。
    std::string modelSourcePath; ///< 元の .vrm / .fbx パス。ゲームは読まない。
    /// @brief 後入れテクスチャの相対パス。順にテクスチャ枠へ差し替える。
    std::vector<std::string> texturePaths;
    float yawOffsetDegrees = 0.0f; ///< 種類別モデルの正面ずれ補正（度）。
    /// @brief 種類別モデルの前後倒れ補正（度、-180〜180）。
    /// @details 横倒しモデルを起こすためのX軸回転。頭が奥（+Z）へ
    ///          倒れている場合は-90、頭が手前（-Z）なら+90が目安。
    ///          ヨーより先にモデル空間で回すため、敵が向きを変えても
    ///          倒れ方が変わらない。種類別モデルが空欄の敵には
    ///          敵共通の値が効く。
    float pitchOffsetDegrees = 0.0f;
    /// @brief 種類別モデルの左右倒れ補正（度、-180〜180）。
    /// @details 横倒しモデルを起こすためのZ軸回転。頭が右（+X）へ
    ///          倒れている場合は+90、頭が左（-X）なら-90が目安。
    float rollOffsetDegrees = 0.0f;
    float modelBrightness = 0.8f; ///< モデルの明るさ倍率。1で素材そのまま。
    /// @brief 死亡モーション中の接地補正（メートル）。
    /// @details 立ち姿勢に合わせてモデルを上へずらすと、倒れた姿勢では
    ///          その分だけ浮いて見えることがある。死亡アニメーションの
    ///          進行に合わせてこの分だけ上下へずらし、倒れ切った姿勢で
    ///          地面へ接するよう合わせる。負の値で沈ませる。
    float deathGroundOffset = 0.0f;
    /// @brief ダウン中の接地補正（メートル）。死亡時と同じ考え方で、
    /// @details ダウンの入りと終わりに滑らかに効かせ、倒れた姿勢で
    ///          地面へ接するよう合わせる。負の値で沈ませる。既定0。
    float downGroundOffset = 0.0f;
    /// @brief 攻撃判定が発生する位置（攻撃クリップ全体に対する割合）。
    /// @details 0.45ならクリップの45%地点で判定が1回だけ発生する。
    ///          振り下ろしや発射の見た目の瞬間に合わせるための値で、
    ///          クリップを差し替えたらここで合わせ直す。予備動作の
    ///          最低時間より早くはならない。
    float attackHitTimingRate = 0.45f;
    /// @brief 近接攻撃が当たる正面の半角（度）。0は自動。
    /// @details 70なら正面±70度だけ当たる。自動では近接・盾持ちが
    ///          70度、大型・ボスは衝撃波として全周（180度）になる。
    ///          予兆の扇も同じ角度で描く。
    float attackHalfAngleDegrees = 0.0f;
    /// @brief 旋回速度（ラジアン/秒）。0は自動。
    /// @details 自動では盾持ちだけ遅くし、背後を取る駆け引きが
    ///          成立するようにする。他の種類は従来どおり速い。
    float turnSpeed = 0.0f;
    /// @brief 近接攻撃の軌跡を出すか。射撃型には出さない。
    bool attackTrailEnabled = true;
    /// @brief 武器を持っているか。軌跡の先端を武器の先として扱う。
    /// @details 素手なら手（指先方向へ少し伸ばした位置）が先端になる。
    ///          武器持ちでは先端までの長さを長く取る前提で、
    ///          attackTrailReachMeters を武器の長さに合わせて調整する。
    bool attackTrailHasWeapon = false;
    /// @brief 軌跡を付ける部位。"auto" / "right" / "left"（手）か
    ///        "autoFoot" / "rightFoot" / "leftFoot"（足）。
    /// @details autoは右手優先で、右手が無ければ左手を使う。
    ///          right / leftはその手のボーン位置で軌跡を記録する
    ///          （その手が見つからなければ反対の手、手ボーン自体が
    ///          無ければ選んだ側へ寄せた代替位置を使う）。
    ///          武器持ちで武器フレームがある場合はそちらが優先で、
    ///          この選択は素手のとき（武器フレームが無いとき）に効く。
    std::string attackTrailHand = "auto";
    /// @brief 手から軌跡の先端までの長さ（メートル）。
    /// @details 素手は0.3前後、武器持ちは武器の長さ（0.8〜1.2程度）。
    ///          体格の大きい種類ではカプセル高さに比例して伸びる。
    float attackTrailReachMeters = 0.35f;
    /// @brief 軌跡の太さ倍率。先端までの伸びに掛かる。
    float attackTrailWidthScale = 1.0f;
    /// @brief 軌跡が残る時間（秒）。長いほど帯が長く残る。
    float attackTrailLifetimeSeconds = 0.22f;
    /// @brief 軌跡の濃さ。0で見えなくなる。
    float attackTrailOpacity = 0.55f;
    /// @brief 軌跡の色。
    TuningColor attackTrailColor{255, 120, 60};
    /// @brief 盾の濃さ（盾持ちのみ）。0で見えなくなる。
    /// @details 半透明のもや状に描く盾の不透明度。判定には影響しない。
    float shieldOpacity = 0.38f;
    /// @brief 盾の色1（盾持ちのみ）。
    /// @details 赤い予兆や金の縁と混ざらない青緑系を既定にする。
    TuningColor shieldColor{64, 224, 255};
    /// @brief 盾の色2（盾持ちのみ）。
    /// @details 色1と層・上下位置で混ざる。青緑と相性の良い
    ///          紫系を既定にし、もやの中で色が移って見える。
    TuningColor shieldColor2{160, 96, 255};
    /// @brief 盾の大きさ倍率（盾持ちのみ）。1で従来の大きさ。
    /// @details 見た目の幅・高さと、正面を受け止める角度の
    ///          両方に効くため、判定と見た目が食い違わない。
    float shieldSizeScale = 1.0f;
    /// @brief 盾の発光の強さ（盾持ちのみ）。0で発光しない。
    /// @details 盾はライティングを受けない発光として描くため、
    ///          この値がそのまま明るさになる。既定1.5で、
    ///          濃さが既定のままでももやがはっきり見える。
    float shieldGlowStrength = 1.5f;
    /// @brief 弾の発生位置を手ボーン基準にするか（射撃型）。
    /// @details falseなら従来どおり胸の位置が基準。trueなら手ボーン
    ///          （attackTrailHandの選択、自動は右手優先）の現在位置が
    ///          基準になり、モデル差し替えやモーションに追従する。
    ///          手ボーンが取れない場合は胸の位置へ戻る。
    bool shotOriginUseHand = false;
    /// @brief 弾の発生位置のずれ（メートル、射撃型）。
    /// @details 基準位置（胸、または手ボーン）からのずれ。
    ///          xは敵から見て右、yは上、zは敵の正面方向。
    ///          既定は0で、従来の発生位置のまま。
    TuningVector3 shotOriginOffset;
    EnemyAnimationTuning animations;
    SpringBonesTuning springBones; ///< チェーンが無ければ敵共通設定を使う。
};

/// @brief 敵モデルとアニメーションの設定。
/// @details アニメーションの再生時間が0の場合は、従来の再生速度を使う。
///          共通モデル・共通アニメーションは、種類別が未設定の敵の
///          フォールバックとして従来どおり使われる。
struct EnemyTuning {
    std::string modelPath = "assets/models/NX.mv1";
    std::string modelSourcePath; ///< 元の .fbx パス。ゲームは読まない。
    float yawOffsetDegrees = 0.0f; ///< 共通モデルの正面ずれ補正（度）。
    /// @brief 共通モデルの前後倒れ補正（度、-180〜180）。
    /// @details 種類別モデルが空欄の敵に効く。意味は種類別と同じ。
    float pitchOffsetDegrees = 0.0f;
    /// @brief 共通モデルの左右倒れ補正（度、-180〜180）。
    float rollOffsetDegrees = 0.0f;
    AnimationTuning idle{"assets/models/NX_idle.mv1", 0.0f};
    AnimationTuning move{"assets/models/NX_move2.mv1", 0.0f};
    AnimationTuning attack{"assets/models/NX_attack.mv1", 0.0f};
    AnimationTuning hit{"", 0.0f};
    AnimationTuning down{"", 0.0f};
    AnimationTuning death{"", 0.0f};
    EnemyTypeTuning melee{0.024f, TuningVector3{}, 70.0f, 4.7f, 12.0f, 1.35f, 0.45f, 1.85f};
    EnemyTypeTuning shooter{0.025f, TuningVector3{}, 85.0f, 3.4f, 10.0f, 2.2f, 0.45f, 1.85f};
    EnemyTypeTuning heavy{0.037f, TuningVector3{}, 280.0f, 2.3f, 26.0f, 2.0f, 0.75f, 2.7f};
    // 盾は近接、大型ボスは大型の数値を土台にする従来挙動を保つため、
    // 既定値はそれぞれと同じにする。種類別に変えれば独立して効く。
    EnemyTypeTuning shield{0.024f, TuningVector3{}, 70.0f, 4.7f, 12.0f, 1.35f, 0.45f, 1.85f};
    EnemyTypeTuning boss{0.037f, TuningVector3{}, 280.0f, 2.3f, 26.0f, 2.0f, 0.75f, 2.7f};
    int meleeAttackTokenLimit = 2;   ///< 同時に攻撃できる近接・大型の上限。
    int shooterAttackTokenLimit = 2; ///< 同時に攻撃できる射撃型の上限（別枠）。
    float playerSeparationGap = 0.35f; ///< プレイヤーと重ならないための隙間。
    float enemySeparationGap = 0.35f;  ///< 敵同士が重ならないための隙間。
    SpringBonesTuning springBones;
};

/// @brief 銃の設定。modelPathが空の場合はコード描画の銃を使う。
struct GunTuning {
    std::vector<std::string> texturePaths;
    std::string modelPath;
    std::string modelSourcePath; ///< 元の .fbx パス。ゲームは読まない。
    TuningVector3 offset;
    TuningVector3 rotationDegrees;
    float scale = 1.0f;
    TuningVector3 muzzleOffset;
    bool attachToHand = true; ///< 右手ボーンへ追従するか。
    std::string handBoneName; ///< 空欄なら候補名から自動で探す。
    TuningVector3 handOffset;
    TuningVector3 handRotationDegrees;
    // 手ボーン空間で指先が向く軸。0ベクトルなら指ボーンの位置から
    // 自動で求める。銃口は常にこの指先方向へ一致させる。
    TuningVector3 handFingertipAxis{0.0f, 0.0f, 0.0f};
    // 自動フィット: メッシュ範囲から実寸とグリップ位置を決め、
    // 銃口軸を指先方向へ一致させる。scaleは倍率として効く。
    bool autoFitToHand = true;
    float targetLengthMeters = 0.18f; ///< 銃の全長（メートル）。
    TuningVector3 modelMuzzleAxis{0.0f, 0.0f, 1.0f}; ///< モデル空間で銃口が向く軸。
    TuningVector3 modelUpAxis{0.0f, 1.0f, 0.0f};     ///< モデル空間で上が向く軸。
    // グリップ基準点の位置（範囲内の割合。X横 Y上下 Z前後）。
    TuningVector3 gripAnchorRates{0.5f, 0.35f, 0.18f};
    // 銃の向きの微調整（度）。基準は手の指先方向で、0ならそのまま。
    // ヨーは+で銃口が右、ピッチは+で銃口が上、ロールは+で右側が上。
    float orientationYawOffsetDegrees = 0.0f;
    float orientationPitchOffsetDegrees = 0.0f;
    float orientationRollOffsetDegrees = 0.0f;
    int magazineCapacity = 6;
    float reloadSeconds = 1.10f;
    float fireIntervalSeconds = 0.10f;
    float damage = 24.0f; ///< メイン攻撃。通常敵は銃だけで倒せる威力。
    float hipSpreadDegrees = 3.2f;
    float aimInitialSpreadDegrees = 1.6f;
    float aimMinimumSpreadDegrees = 0.12f;
    float spreadConvergencePerSecond = 2.8f;
    float spreadBloomPerShotDegrees = 0.55f;
    float moveSpreadDegrees = 1.4f;
    float recoilStrength = 1.0f;
};

/// @brief カメラ距離・視野角・感度の設定。
struct CameraTuning {
    float normalDistance = 9.5f;
    float normalHeight = 1.35f;
    float normalSideOffset = 0.0f;
    float normalFieldOfViewDegrees = 58.0f;
    float lockOnMinimumDistance = 6.5f;
    float lockOnMaximumDistance = 10.0f;
    float lockOnHeight = 2.2f;
    float lockOnSideOffset = 1.1f;
    float lockOnFieldOfViewDegrees = 56.0f;
    float mouseSensitivity = 0.0028f;
    float stickYawSpeed = 3.0f;
    float stickPitchSpeed = 2.3f;
    float pitchMinimumDegrees = -31.51267873219528f;
    float pitchMaximumDegrees = 54.4309905374282f;
    float aimDistance = 3.4f;
    float aimHeightOffset = 0.0f;
    float aimSideOffset = 0.0f;
    float aimFieldOfViewDegrees = 50.0f;
    float aimSensitivityScale = 0.55f;
    float aimMoveSpeedScale = 0.55f;
    float aimBlendSeconds = 0.14f;
    bool aimAutoShoulder = true;
    float aimShoulderSideScale = 1.0f;
    /// 障害物から離れた後、カメラ距離が戻る速さ（m/秒）。小さいほど
    /// 障害物の角で寄せと戻しが往復しにくく、大きいほど早く戻る。
    float collisionReleaseSpeed = 3.0f;
    /// カメラ専用判定で壁・柱から空ける距離（m）。判定形状をこの分だけ
    /// 膨らませるため、角をかすめたときの許容距離の跳びが小さくなる。
    float collisionClearance = 0.35f;
    /// 敵カプセルをカメラ判定で使う倍率。0で敵を無視し、1で実寸。
    /// 既定は小さめにし、敵に引っ掛かって距離が跳ばないようにする。
    float collisionEnemyScale = 0.55f;
    /// 寄せた直後に戻しを止める時間（秒）。角でレイが外れた瞬間に
    /// 戻し始めると寄せと戻しが往復するため、保持時間を置く。
    float collisionHoldSeconds = 0.22f;
};

/// @brief コインの見た目、投げ位置、連打入力とアクティブリロードの設定。
struct CoinTuning {
    // 武器ステータス（パラメータシート）。威力・最大枚数・スロー倍率は
    // ここに集約し、エディタのCoinインスペクタ先頭でまとめて調整する。
    int maxCount = 5;               ///< コインストック上限（2〜5枚）。
    float damage = 38.0f;           ///< コイン反射1回の基本ダメージ。
    float justDamageScale = 2.0f;   ///< ジャスト反射時のダメージ倍率。
    float slowTimescale = 0.30f;    ///< 空中コイン＋構え時の世界時間倍率。
    float radius = 0.34f;
    TuningVector3 throwOffset{0.55f, 1.55f, 1.2f};
    /// @brief 連打の受付時間（秒）。押すたびにこの時間だけ受付が延びる。
    float throwInputWindowSeconds = 0.28f;
    /// @brief まとめて投げたときの横方向の散らし幅（m/s、1枚ごとの段差）。
    float throwSpreadSpeed = 0.55f;
    /// @brief 投射角度の小さなランダム誤差（m/s）。
    float throwRandomSpreadSpeed = 0.12f;
    /// @brief 連鎖1枚ごとに増えるダメージ倍率の加算分。
    float chainDamageScalePerCoin = 0.35f;
    /// @brief 連鎖跳弾の弾道が次のコイン・敵へ移るまでの間隔（秒）。
    /// @details 0で全区間を同時表示。ダメージ判定は遅らせず、見え方だけずらす。
    float chainTracerDelaySeconds = 0.045f;
    /// @brief アクティブリロードのバーが片道を進む時間（秒）。
    float activeReloadSeconds = 0.80f;
    /// @brief アクティブリロードのジャストエリア中心（0.0〜1.0）。
    float activeReloadJustCenter = 0.72f;
    /// @brief アクティブリロードのジャストエリア半幅（0.0〜0.5）。
    float activeReloadJustHalfWidth = 0.085f;
    /// @brief アクティブリロード失敗時に回復する枚数。
    int activeReloadFailRecovery = 1;
    /// @brief コインの前方初速（m/s）。小さいほど手前に留まる。
    float forwardSpeed = 4.2f;
    /// @brief コインの上向き初速（m/s）。全枚そろえて頂点を一致させる。
    float upwardSpeed = 7.5f;
    /// @brief コイン専用の重力加速度（m/s^2）。小さいほど滞空が長い。
    float gravity = 9.5f;
    /// @brief コイン自体の時間倍率。小さいほどゆっくり落ちる。
    float timescale = 0.55f;
    /// @brief 構えスロー中にコインへ追加で掛ける倍率。
    float aimSlowTimescaleScale = 0.55f;
    /// @brief ジャスト判定になる垂直速度の絶対値上限（m/s）。
    float justVerticalSpeedThreshold = 1.2f;
    /// @brief ストックが1枚自動回復するまでの秒数。0で無効。
    float autoRecoverySeconds = 2.6f;
    /// @brief 空中コインを収めるため構え中に広げる画角（度）の上限。
    float autoZoomFieldOfViewDegrees = 10.0f;
    /// @brief 空中コインを収めるため構え中に引く距離（m）の上限。
    float autoZoomDistance = 1.2f;
    // 連鎖後の破片。コインが1枚ずつ砕け、真下へ扇状に降り注ぐ。
    int shardCount = 7;               ///< 1枚が砕けたときの破片数。
    int shardJustCount = 12;          ///< ジャスト時の破片数。
    float shardDamage = 16.0f;        ///< 破片が当たった敵へのダメージ（1枚分）。
    float shardJustDamageScale = 1.8f; ///< ジャスト時の破片ダメージ倍率。
    float shardRadius = 2.6f;         ///< 真下で破片が届く半径（m）。
    float shardDelaySeconds = 0.09f;  ///< 連鎖順に砕ける間隔（秒）。
    // 置きコイン。コイン投げ長押しで足元前方へ置き、撃つと範囲起爆する。
    float placedHoldSeconds = 0.35f;    ///< 長押しで置きコインになる秒数。
    float placedForwardDistance = 2.6f; ///< 置く位置の前方距離（m）。
    float placedLifetimeSeconds = 12.0f; ///< 置きコインが残る秒数。
    float placedExplosionRadius = 3.2f;  ///< 起爆の半径（m）。
    float placedExplosionDamage = 45.0f; ///< 起爆ダメージ。
    /// @brief 誘爆が次の置きコインへ移るまでの間隔（秒）。近い順にずらす。
    float chainDetonationDelaySeconds = 0.12f;
    /// @brief 爆発エフェクトの派手さ倍率。0で爆発の粒・閃光を出さない。
    float explosionEffectScale = 1.0f;
    // 弱点マーク。構えながら投げて直接当てた敵への銃撃がクリティカルになる。
    float weakMarkThrowSpeed = 26.0f;     ///< 弱点狙い投げの初速（m/s）。
    float weakMarkDurationSeconds = 6.0f; ///< マークの持続秒数。
    float weakMarkCriticalScale = 2.0f;   ///< マーク中の銃撃ダメージ倍率。
    /// @brief 飛行中コインが敵弾を跳ね返す距離（m）。
    float bulletReflectRadius = 0.9f;
    // コインで倒したい場面作りと、コイン撃破の返し。通常敵は銃だけでも
    // 倒せる前提のまま、固まった敵へコインを切ると少し得になる形にする。
    /// @brief 密集ウェーブで同じ出現地点へ固める敵の数。0〜1で従来どおり分散。
    int denseWavePackSize = 4;
    /// @brief 密集ウェーブで出現地点から敵を散らす半径（m）。
    /// @details 破片（既定2.6m）と置きコイン起爆（既定3.2m）の範囲へ
    ///          まとめて入る広さにし、連鎖・破片・誘爆が一気に効く場面を作る。
    float denseWavePackRadius = 2.2f;
    /// @brief コインで倒したときの追加スコア（1体分）。
    int coinKillBonusScore = 300;
    /// @brief コインで倒したときのHP回復量（1体分）。上限は超えない。
    float coinKillHeal = 3.0f;
    /// @brief コインで倒したときの追加スタイルポイント（1体分）。
    float coinKillStylePoints = 40.0f;
    /// @brief コインで倒したときに次の1枚までの自動回復を早める秒数。
    float coinKillRecoveryBoostSeconds = 0.8f;
};

/// @brief 音声ファイル1つ分の設定。空欄ならコード合成音を使う。
struct AudioFileTuning {
    std::string path;
    float volume = 1.0f;
};

/// @brief BGMと効果音の差し替え設定。
struct AudioTuning {
    AudioFileTuning titleMusic;
    AudioFileTuning battleMusic;
    AudioFileTuning shoot;
    AudioFileTuning coinThrow;
    AudioFileTuning coinHit;
    AudioFileTuning reflect;
    AudioFileTuning justReflect;
    AudioFileTuning enemyHit;
    AudioFileTuning enemyKill;
    AudioFileTuning playerHurt;
    AudioFileTuning dodge;
    AudioFileTuning jump;
    AudioFileTuning land;
    AudioFileTuning lockOn;
    AudioFileTuning waveStart;
    AudioFileTuning missionClear;
    AudioFileTuning gameOver;
    AudioFileTuning uiConfirm;
    AudioFileTuning enemyShoot;
    AudioFileTuning projectilePass;
    AudioFileTuning styleRankUp;
    AudioFileTuning aim;
    AudioFileTuning dryFire;
    AudioFileTuning reloadStart;
    AudioFileTuning reloadComplete;
    AudioFileTuning coinOmen1;
    AudioFileTuning coinOmen2;
    AudioFileTuning coinOmen3;
    AudioFileTuning coinOmen4;
    AudioFileTuning coinOmen5;
    AudioFileTuning titleIntroShoot;
    AudioFileTuning titleIntroReflect;
    AudioFileTuning titleLogoLand;
    AudioFileTuning menuMove;
    AudioFileTuning menuConfirm;
    AudioFileTuning menuCancel;
    AudioFileTuning modeSelect;
    AudioFileTuning loadingStart;
    AudioFileTuning loadingComplete;
    AudioFileTuning battleStart;
    AudioFileTuning justShot; ///< ジャスト発射音（重低音＋金属貫通）。
    AudioFileTuning coinReloadSuccess; ///< コイン専用リロード成功音。
    // コインの遊びを増やした分。空欄ならコード合成音を使う。
    AudioFileTuning coinShatter;        ///< コインが砕ける音。
    AudioFileTuning coinShardImpact;    ///< 破片が降り注ぐ着弾音。
    AudioFileTuning coinPlace;          ///< 置きコインを置く音。
    AudioFileTuning coinExplosion;      ///< 置きコイン起爆音。
    AudioFileTuning coinChainExplosion; ///< 誘爆音。
    AudioFileTuning weakMark;           ///< 弱点マーク付与音。
    AudioFileTuning bulletReflect;      ///< 敵弾を跳ね返す音。
    float slowLowPassStrength = 1.0f; ///< スロー時のBGMローパス近似の強さ。0で無効。
    bool omenTempoSyncEnabled = true; ///< 予兆音をBGMのビートへ量子化するか。
};

/// @brief Effekseerエフェクト1つ分の設定。空欄ならコード描画を使う。
struct EffectTuning {
    std::string path;
    float scale = 1.0f;
    TuningVector3 offset;
    TuningVector3 rotationDegrees;
    float speed = 1.0f;
};

/// @brief イベントごとのEffekseerエフェクト設定。
/// @brief ボイス1状況分の設定。
struct VoiceLineTuning {
    bool enabled = true;
    std::string path;
    float volume = 1.0f;
};

/// @brief 英語ボイスと日本語字幕の設定。
struct VoiceTuning {
    bool enabled = true;          ///< ボイス全体のオン／オフ。
    bool subtitlesEnabled = true; ///< 字幕のオン／オフ。
    float volume = 1.0f;          ///< ボイス音量（全体・SE音量に掛かる）。
    float subtitleScale = 1.0f;   ///< 字幕の大きさ倍率。
    float subtitleOffsetY = 0.0f; ///< 字幕位置の上下ずれ（基準解像度px）。
    float subtitleSecondsScale = 1.0f; ///< 字幕表示時間の倍率。
    float minIntervalSeconds = 0.35f;  ///< ボイス開始の最小間隔。
    bool positionalEnabled = true;     ///< 敵ボイスの位置音声。
    float panStrength = 1.0f;          ///< 左右パンの効き（0〜2）。
    float distanceAttenuation = 1.0f;  ///< 距離減衰の強さ（0〜3）。
    float enemyIntervalSeconds = 2.5f; ///< 敵ボイス全体の最小間隔。
    int maxSimultaneousVoices = 1;     ///< 同時に鳴らすボイス数（1〜2）。
    float pendingSeconds = 2.5f;       ///< 後回しボイスの保持時間。
    VoiceLineTuning coinThrow;
    VoiceLineTuning ricochet;
    VoiceLineTuning just;
    VoiceLineTuning placedDetonate;
    VoiceLineTuning weakMark;
    VoiceLineTuning bulletReflect;
    VoiceLineTuning hurt;
    VoiceLineTuning enemyDown;
    VoiceLineTuning meleeCharge;
    VoiceLineTuning shooterLock;
    VoiceLineTuning bruteShockwave;
    VoiceLineTuning shieldBlock;
    VoiceLineTuning shieldBreak;
    VoiceLineTuning bossDown;
    VoiceLineTuning bossRecover;

    VoiceTuning()
    {
        coinThrow.path = "assets/Audio/voice/coin_throw.mp3";
        ricochet.path = "assets/Audio/voice/ricochet.mp3";
        just.path = "assets/Audio/voice/just.mp3";
        placedDetonate.path = "assets/Audio/voice/placed_detonate.mp3";
        weakMark.path = "assets/Audio/voice/weak_mark.mp3";
        bulletReflect.path = "assets/Audio/voice/bullet_reflect.mp3";
        hurt.path = "assets/Audio/voice/hurt.mp3";
        enemyDown.path = "assets/Audio/voice/enemy_down.mp3";
        meleeCharge.path = "assets/Audio/voice/melee_charge.mp3";
        shooterLock.path = "assets/Audio/voice/shooter_lock.mp3";
        bruteShockwave.path = "assets/Audio/voice/brute_shockwave.mp3";
        shieldBlock.path = "assets/Audio/voice/shield_block.mp3";
        shieldBreak.path = "assets/Audio/voice/shield_break.mp3";
        bossDown.path = "assets/Audio/voice/boss_down.mp3";
        bossRecover.path = "assets/Audio/voice/boss_recover.mp3";
    }
};

struct EffectsTuning {
    EffectTuning muzzle;
    EffectTuning coinThrow;
    EffectTuning coinHit;
    EffectTuning reflect;
    EffectTuning justReflect;
    EffectTuning enemyHit;
    EffectTuning enemyKill;
    EffectTuning playerHurt;
    EffectTuning dodge;
    EffectTuning jump;
    EffectTuning land;
    EffectTuning lockOn;
    EffectTuning waveStart;
    EffectTuning missionClear;
    EffectTuning gameOver;
    EffectTuning enemyShoot;
};

/// @brief 柱・遮蔽物1つ分の配置。
struct ObstacleTuning {
    float x = 0.0f;
    float z = 0.0f;
    float halfWidth = 1.0f;
    float halfDepth = 1.0f;
    float height = 1.0f;
};

/// @brief アリーナ配置と色、霧の設定。
/// @details 柱と遮蔽物の既定配置は、中央と外周の動線、スロープ入口
///          まわりを空けるため壁際・外周寄りに置く。エディタで動かした
///          場合はその配置が優先される。
struct ArenaTuning {
    std::vector<ObstacleTuning> pillars{
        {-17.0f, -25.0f, 1.1f, 1.1f, 7.0f},
        {17.0f, -25.0f, 1.1f, 1.1f, 7.0f},
        {-16.0f, 17.0f, 1.1f, 1.1f, 7.0f}, {16.0f, 17.0f, 1.1f, 1.1f, 7.0f},
        {-16.5f, -12.0f, 0.85f, 0.85f, 6.0f},
        {16.5f, -12.0f, 0.85f, 0.85f, 6.0f},
        {-20.0f, 27.0f, 1.1f, 1.1f, 7.0f}, {20.0f, 27.0f, 1.1f, 1.1f, 7.0f},
    };
    std::vector<ObstacleTuning> covers{
        {-10.5f, -17.0f, 0.7f, 2.2f, 1.15f},
        {10.5f, -17.0f, 0.7f, 2.2f, 1.15f},
        {-24.0f, -26.0f, 3.0f, 0.7f, 1.1f}, {16.0f, 11.0f, 0.7f, 2.2f, 1.1f},
        {-11.0f, 21.5f, 2.0f, 0.7f, 1.1f}, {11.0f, 21.5f, 2.0f, 0.7f, 1.1f},
    };
    TuningColor floorColor{39, 37, 35};
    TuningColor wallColor{55, 50, 46};
    TuningColor neonCyanColor{0, 205, 180};
    TuningColor neonMagentaColor{255, 52, 32};
    TuningColor fogColor{20, 13, 11};
    float fogStart = 48.0f;
    float fogEnd = 150.0f;
    bool texturesEnabled = true; ///< 材質テクスチャ描画の有効・無効。
    float textureStrength = 0.88f; ///< 材質の濃さ。0で頂点色のみに近づく。
    float wetness = 0.65f; ///< 濡れた床の反射感の強さ。
    float materialReliefStrength = 1.0f; ///< 材質の凹凸陰影の強さ。
    float materialSpecularStrength = 1.0f; ///< 金属材質の反射光の強さ。
    int materialTextureSize = 512; ///< 生成する材質テクスチャの一辺。256／512／1024。
    float roughnessVariationStrength = 1.0f; ///< 材質内の粗さのむらの強さ。0で均一。
    /// チュートリアルを専用の練習場で行うか。無効なら本編アリーナ。
    bool tutorialStageEnabled = true;
    /// 練習場の境界壁までの半分の大きさ（m）。20〜30。
    float tutorialStageHalfSize = 24.0f;
};

/// @brief 環境光・方向光・ネオンの色設定。
struct LightsTuning {
    TuningColor ambientColor{255, 226, 205};
    float ambientIntensity = 0.96f;
    float directionalYawDegrees = -35.0f;
    float directionalPitchDegrees = 50.0f;
    TuningColor directionalColor{255, 190, 150};
    float directionalIntensity = 0.98f;
    TuningColor neonColor{255, 235, 220};
    float emergencyLightIntensity = 1.0f; ///< 非常灯・端末光の光だまりの強さ。
    float contactShadowStrength = 0.72f; ///< 接地影と壁際の暗がりの強さ。
    float bakedOcclusionStrength = 1.3f; ///< 壁際・隅・構造物の足元へ焼き込んだ遮蔽の濃さ。0で無効。
    bool dynamicLightingEnabled = true; ///< 方向光・点光源・影を使うか。
    bool shadowEnabled = true; ///< シャドウマップによる影を使うか。
    int shadowResolution = 2048; ///< シャドウマップ解像度。512〜4096。
    float shadowAreaSize = 44.0f; ///< 影を描く範囲の一辺（m）。注視点まわりへ絞り解像度を有効に使う。
    float pointLightIntensity = 0.85f; ///< 非常灯・端末・反応炉の点光源の強さ。
    float pointLightRange = 30.0f; ///< 点光源の有効距離（m）。
    float brightness = 1.15f; ///< 方向光・環境光・点光源へ掛ける全体の明るさ。
    float shadowStrength = 0.30f; ///< 影の濃さ。0で薄く、1で濃い。
    float shadowFloor = 0.45f; ///< 影の中でも残す最小の明るさ。テクスチャを塗りつぶさない下限。
    /// 自前の深度テクスチャ＋PCFによるソフトシャドウを使うか。
    /// コンパイル済みシェーダーが無い環境では従来シャドウマップへ戻る。
    bool softShadowEnabled = true;
    float softShadowRadiusTexels = 1.5f; ///< PCFカーネル半径（テクセル）。0で硬い影。
    int softShadowSampleCount = 9; ///< PCFサンプル数。4／9／16／25へ丸める。
    float softShadowDarkness = 0.5f; ///< ソフトシャドウの濃さ。0で影なし、0.9で最も濃い。
    float softShadowBiasTexels = 1.0f; ///< 縞と浮きの補正（テクセル）。大きいほど浮く。
    /// 床の平面反射と金属の環境反射を使うか。鏡像カメラで描いた
    /// 反射テクスチャを実際にサンプリングする。コンパイル済み
    /// シェーダーが無い環境では従来表示へ戻る。
    bool reflectionEnabled = true;
    float reflectionStrength = 0.85f; ///< 床の平面反射の強さ。濡れ具合（arena.wetness）と掛け合う。
    float reflectionMetalStrength = 0.35f; ///< 金属面・銃の環境反射の強さ。
    float reflectionRoughness = 0.35f; ///< 反射の粗さ。大きいほどぼける。
    float reflectionResolutionScale = 0.5f; ///< 反射テクスチャの解像度倍率。品質で上限が付く。
    /// 霧と光の滲み（ボリュメトリック）を使うか。視線方向へレイマーチ
    /// して散乱を積分し、指数霧の透過率と合わせて合成する。
    /// コンパイル済みシェーダーが無い環境では従来の距離霧へ戻る。
    bool volumetricEnabled = true;
    float volumetricDensity = 0.010f; ///< 霧の消散係数（1/m）。大きいほど濃い。
    float volumetricScatteringStrength = 1.0f; ///< 光源からの散乱（光の筋・滲み）の強さ。
    float volumetricAmbientStrength = 1.0f; ///< 霧色の環境散乱の強さ。遠景が霧色へ寄る量。
    float volumetricAnisotropy = 0.35f; ///< 散乱の前方寄り（-0.8〜0.8）。正で光源方向が明るい。
    float volumetricHeightScale = 7.0f; ///< 霧が薄くなる高さの目安（m）。低い所ほど濃い。
    float volumetricMaxDistance = 110.0f; ///< レイマーチする最大距離（m）。
    int volumetricStepCount = 32; ///< レイマーチ段数。品質で上限が付く。
    float volumetricResolutionScale = 0.5f; ///< 積分バッファの解像度倍率。品質で上限が付く。
    float modelRimLightStrength = 0.35f; ///< モデル輪郭光の強さ。0で無効。
    bool textureFilterEnabled = true; ///< バイリニア補間で質感を滑らかにする。
    float materialSpecularStrength = 0.45f; ///< 金属感の鏡面反射の強さ（PBR寄り近似）。
    float materialRoughness = 0.55f; ///< 粗さ。低いほど鋭いハイライトになる。
    bool shaderLightingEnabled = true; ///< ピクセル単位のシェーダーライティングを使うか。
    float hemisphereLightStrength = 0.55f; ///< 空と地面から回り込む環境光の強さ。
    float environmentReflectionStrength = 0.45f; ///< 環境反射の強さ。
    float materialMetalness = 0.35f; ///< 金属感。反射色へ素材色を混ぜる割合。
    bool toonEnabled = true; ///< プレイヤーと敵をトゥーン表示にするか。切ると従来表示。
    int toonSteps = 3; ///< 明暗の段階数。2で一番平たく、増えるほど滑らかへ寄る。
    float toonStrength = 0.75f; ///< トゥーンの強さ。0で従来表示。
    float toonOutlineWidth = 1.0f; ///< 輪郭線の太さ。0で輪郭線なし、3で太く。
    TuningColor toonOutlineColor{18, 16, 24}; ///< 輪郭線の色。
    /// 段階シェーディング用オリジナルシェーダーを使うか。
    /// コンパイル済み .vso / .pso が無い環境では自動で近似表示へ戻る。
    bool toonShaderEnabled = true;
    float toonShadeBrightness = 0.55f; ///< 影側の明るさ。素材色に対する割合。
    float toonMaxBrightness = 0.92f; ///< 明るい服が白く飛ばないための上限。
    float toonShadowSoftness = 0.08f; ///< 明暗の境目の柔らかさ。0で硬い境目。
    float hairHighlightStrength = 0.5f; ///< 髪マテリアルのハイライト帯。
    float clothSoftness = 0.5f; ///< 布マテリアルの柔らかさ。
    float eyeGlowStrength = 0.35f; ///< 目マテリアルの発光。0で無効。
    float skinWarmth = 0.3f; ///< 肌・顔マテリアルの暖かさ（頬の色寄せ）。
};

/// @brief ウェーブ1つ分の敵編成。
struct WaveTuning {
    int meleeCount = 0;
    int shooterCount = 0;
    int heavyCount = 0;
    // -1は旧設定向けの自動編成。0以上なら設定どおり出す。
    int shieldCount = -1;
    int bossCount = -1;
};

/// @brief ポストプロセス用ピクセルシェーダーの設定。
/// @details DxLibが読み込むのはコンパイル済み .pso で、.hlsl は編集用ソース。
///          既定では無効で、読み込みに失敗しても従来描画へ戻る。
struct ShaderTuning {
    bool isEnabled = true;
    std::string path = "shaders/postprocess.pso";
    std::string sourcePath = "shaders/postprocess.hlsl";
    float strength = 1.0f; ///< ポストプロセス全体の強さ。
    float threshold = 0.58f; ///< ブルームへ入れる明るさのしきい値。
    float vignette = 0.34f;
    TuningColor tintColor{255, 255, 255};
    int quality = 1; ///< 0=軽量、1=標準、2=高品質。
    float resolutionScale = 0.5f; ///< ブルーム用バッファの解像度倍率。
    bool autoQuality = true; ///< FPS低下時にブルーム段数を落とす。
    bool bloomEnabled = true;
    float bloomStrength = 0.65f;
    bool chromaticEnabled = true;
    float chromaticStrength = 0.35f; ///< 色収差のずれ量（ピクセル換算）。
    bool vignetteEnabled = true;
    bool gradeEnabled = true;
    float saturation = 1.05f;
    float contrast = 1.04f;
    float temperature = 0.14f; ///< 正で暖色、負で寒色へ寄せる。
    bool grainEnabled = true;
    float grainStrength = 0.05f;
    bool distortionEnabled = true;
    float distortionStrength = 0.35f; ///< 演出時の放射歪みの強さ。
    float eventStrength = 1.0f; ///< 演出連動全体の倍率。0で無効。
    float justEffectStrength = 1.0f;
    float slowMotionEffectStrength = 1.0f;
    float damageEffectStrength = 1.0f;
    float styleEffectStrength = 1.0f;
    float titleEffectStrength = 1.0f;
    float vfxAmount = 1.0f; ///< 自前VFX（火花・煙・衝撃波・塵）の量。0で無効。
    float vfxTrailStrength = 1.0f; ///< 火花と跳弾光の軌跡の長さ・濃さ。0で短く薄い。
    float wipeoutStrength = 1.0f; ///< ボス撃破時のWIPEOUT演出の強さ。0で無効。
    TuningColor wipeoutTextColor{255, 196, 24}; ///< WIPEOUT文字の色（色が満ちた後）。
    TuningColor wipeoutOutlineColor{24, 30, 30}; ///< WIPEOUT文字の輪郭とシルエットの色。
    float justInvertStrength = 1.0f; ///< ジャスト時の色反転の強さ。
    bool toneMappingEnabled = true; ///< 露出とトーンカーブの色調。
    float exposure = 1.0f; ///< 露出。1で標準、上げると明るく白飛びしにくい。
    bool depthOfFieldEnabled = true; ///< 構え時の被写界深度。
    float depthOfFieldStrength = 0.35f; ///< 背景ぼかしの強さ。0で無効。
    bool motionBlurEnabled = true; ///< 回避・高速移動時の残像。
    float motionBlurStrength = 0.5f; ///< 残像の強さ。0で無効。
    float sharpenStrength = 0.35f; ///< 輪郭の締まり（アンシャープ）。0で無効。
    float splitToneStrength = 0.35f; ///< 暗部を寒色・明部を暖色へ寄せる量。0で無効。
    int antiAliasingSamples = 4; ///< 世界描画先のマルチサンプル数。0で無効、2／4／8。
};

/// @brief UI要素1つ分の表示設定。位置は基準解像度でのピクセルオフセット。
struct UiElementTuning {
    bool isVisible = true;
    float offsetX = 0.0f;
    float offsetY = 0.0f;
    float scale = 1.0f;
    float opacity = 1.0f;
    TuningColor baseColor{18, 14, 13};
    TuningColor accentColor{0, 215, 190};
    std::string fontFamily; ///< 空欄なら全体／グループ設定を使う。
    float fontSizeScale = 1.0f;
};

/// @brief フォントのグループ別設定（見出し／HUD／数字／説明文）。
struct FontGroupTuning {
    std::string fontFamily; ///< 空欄なら全体設定を使う。
    float sizeScale = 1.0f;
    float thicknessScale = 1.0f;
    float outlineWidth = 0.0f;
    TuningColor outlineColor{8, 4, 3};
    bool hasShadow = true;
};

/// @brief リザルト画像1枚分の枠内表示位置。
/// @details offsetX／offsetYは切り取る中心の位置で、-1が左端／上端、
///          0が中央、1が右端／下端。既定は顔や上半身が写るよう上寄せ。
///          scaleは1で枠いっぱい、大きいほど拡大、小さいほど全体が入る。
struct ResultImageFraming {
    float offsetX = 0.0f;
    float offsetY = -0.7f;
    float scale = 1.0f;
};

/// @brief UI全体の設定。既定値は現在のUIと一致する。
struct UiTuning {
    float fontScale = 1.0f;
    float panelCornerCut = 1.0f; ///< パネル切り欠きの倍率。
    float panelEdgeStrength = 1.0f;
    float vignetteStrength = 1.0f;
    float lowHitPointEdgeStrength = 1.0f;
    std::string fontFamily; ///< 空欄なら既定フォント。
    std::string fontFilePath; ///< 取り込んだ .ttf / .otf。空欄なら未使用。
    std::string fontFileFamily; ///< フォントファイル内のファミリー名。
    /// キー表示画像。キーID（psCross、keyEnter、mouseClick等）から
    /// assets配下の相対パスへの対応。空欄なら文字表示へ戻る。
    std::map<std::string, std::string> keyIconPaths;
    float keyIconHeightScale = 1.0f; ///< キー表示画像の高さ倍率。
    /// チュートリアルの大きな案内を出す秒数。過ぎると隅の小さな表示へ引っ込む。
    float tutorialGuideSeconds = 3.0f;
    float tutorialGuideScale = 1.0f; ///< チュートリアル案内の大きさ倍率。
    /// コイン連打中に選択中の枚数を下端の細い帯で表示するか。
    bool showCoinThrowCount = true;
    float coinThrowCountScale = 1.0f; ///< 枚数表示の大きさ倍率。
    /// 障害物に隠れた敵・プレイヤーをシルエットで示すか。
    bool showOccludedOutline = true;
    float occludedOutlineStrength = 1.0f; ///< 隠れ表示の強さ。
    TuningColor occludedEnemyColor{255, 72, 40}; ///< 隠れた敵の色。
    TuningColor occludedPlayerColor{64, 224, 255}; ///< 隠れた自分の色。
    /// リザルト画面の画像。player／melee／shooter／heavy／shield／boss
    /// からassets配下の相対パスへの対応。空欄ならプレースホルダ表示。
    std::map<std::string, std::string> resultImagePaths;
    /// リザルト画像ごとの枠内表示位置。未設定の画像は既定値を使う。
    std::map<std::string, ResultImageFraming> resultImageFraming;
    FontGroupTuning headingFont;
    FontGroupTuning hudFont;
    FontGroupTuning numbersFont;
    FontGroupTuning captionFont;
    UiElementTuning hitPointBar;
    UiElementTuning coinStock;
    UiElementTuning waveDisplay;
    UiElementTuning enemyCount;
    UiElementTuning styleRank;
    UiElementTuning combo;
    UiElementTuning crosshair;
    UiElementTuning justDisplay;
    UiElementTuning waveBanner;
    UiElementTuning controlHint;
    UiElementTuning result;
    UiElementTuning title;

    UiTuning()
    {
        waveDisplay.accentColor = TuningColor{255, 72, 40};
        enemyCount.accentColor = TuningColor{255, 72, 40};
        styleRank.accentColor = TuningColor{255, 205, 70};
        combo.accentColor = TuningColor{255, 205, 70};
        justDisplay.accentColor = TuningColor{255, 205, 70};
        waveBanner.accentColor = TuningColor{255, 205, 70};
        result.accentColor = TuningColor{255, 205, 70};
    }
};

/// @brief ゲーム全体の調整値（スタイル・難易度・スコア・デバッグ表示）。
struct GameplayTuning {
    float stylePointScale = 1.0f;
    float enemyHitPointScale = 1.0f;
    float enemyDamageScale = 1.0f;
    float playerDamageScale = 1.0f;
    int scorePerDefeat = 1000;
    int scorePerJust = 500;
    int scorePerCombo = 100;
    float hitStopScale = 1.0f; ///< ヒットストップの長さ倍率。
    float shakeScale = 1.0f;   ///< 画面揺れの強さ倍率。
    /// @brief 跳弾・ジャスト・撃破の返しの強さ倍率。
    /// @details ヒットストップ、画面揺れ、画角の跳ね、火花と
    ///          光の軌跡、命中音の上がり方へまとめて掛かる。
    ///          1.0が従来の強さで、既定は一段だけ上。
    float impactFeedbackScale = 1.25f;
    /// @brief 命中で敵が吹き飛ぶ強さ倍率。0で吹き飛びなし。
    float knockbackScale = 1.0f;
    /// @brief 連続撃破として数える受付時間（秒）。
    float killChainWindowSeconds = 2.5f;
    float shootTriggerThreshold = 0.9f; ///< R2／RTの発射しきい値。ほぼ全押しで発射。
    float footstepVibrationScale = 0.5f; ///< 材質別足音振動の強さ倍率。0で無効。
    float coinThrowVibrationScale = 1.0f; ///< コイン投げ振動の強さ倍率。0で無効。
    float triggerStiffness = 1.6f; ///< アダプティブトリガーの硬さ。0〜3、0で抵抗なし、1.6が標準、3が最大。
    bool vibrationEnabled = true; ///< 振動全体のオン／オフ。
    float vibrationGain = 1.0f; ///< 振動全体のゲイン。個別倍率に掛かる。
    std::string vibrationPreset = "standard"; ///< 振動プリセット名（off/weak/standard/strong/custom）。
    bool showDebugHud = false; // Debugビルドでのみ表示する
    bool showFps = false;
    /// @brief 当たり判定の可視化。Debugビルドとエディタプレビューでのみ表示し、
    ///        Releaseの通常プレイでは設定によらず表示しない。
    bool showDebugColliders = true;
    /// @brief 敵の攻撃予兆とWEAK・ダウン表示の強さ。0で追加表示なし。
    /// @details 地面の危険範囲、体の警告色、頭上の進行表示と
    ///          ダウン残り時間の目立ち方をまとめて調整する。
    float enemyTelegraphStrength = 1.0f;
};

/// @brief タイトル画面の設定。既定値は現在の見た目と一致する。
struct TitleTuning {
    /// @brief 旧タイトル表示へ戻すか。既定は展示向けの新構成。
    /// @details 有効にすると、周回カメラ・中央のプレイヤー・枠付き
    ///          メニューという従来の見た目へ切り替わる。
    bool useClassicTitle = false;
    /// @brief 青緑の差し色と警告灯の光の強さ。0で追加の光なし。
    float accentLightStrength = 1.0f;
    /// @brief ロゴ下のサブタイトルを表示するか。既定は表示。
    bool showSubtitle = true;
    /// @brief ロゴ下のサブタイトルの文言。空欄なら表示しない。
    std::string subtitleText = "投げた運命を、撃ち抜け。";
    std::string logoPath; ///< 空欄なら埋め込みロゴを使う。
    /// @brief メニュー選択表示の画像。空欄なら埋め込み画像を使う。
    std::string selectionImagePath;
    float logoOffsetX = 0.0f;
    float logoOffsetY = 0.0f;
    float logoScale = 1.0f;
    float logoOpacity = 1.0f;
    float introSeconds = 2.2f;
    bool introSkippable = true;
    /// @brief 起動直後のロゴアニメーションを表示するか。
    /// @details 表示中は裏で初期化を段階的に進める。無効時は従来どおり
    ///          初期化を終えてからタイトル導入アニメーションを流す。
    bool bootLogoEnabled = false; ///< 起動ロゴは既定オフ。
    /// @brief 起動ロゴアニメーションの長さ（秒）。ロードが長引く場合は
    ///        終わった後もロゴを表示したまま待つ。
    float bootLogoSeconds = 2.0f;
    float cameraOrbitSpeed = 0.055f; ///< 周回速度（rad/秒）。
    float cameraDistanceScale = 1.0f;
    float cameraHeightScale = 1.0f;
    int particleCount = 160;
    float menuOffsetX = 0.0f;
    float menuOffsetY = 0.0f;
    float menuTextScale = 1.0f;
    TuningColor menuColor{190, 170, 155};
    TuningColor menuSelectedColor{255, 240, 225};
    float transitionSeconds = 0.45f;
    int rushWaveCount = 5;
    float rushEnemyScale = 1.0f;
    float rushTimeLimitSeconds = 240.0f;
    float rushScoreScale = 2.0f;
};

/// @brief ロード画面の設定。既定値は現在の見た目と挙動に一致する。
struct LoadingTuning {
    float progressOffsetX = 0.0f;
    float progressOffsetY = 0.0f;
    float progressWidthScale = 1.0f;
    float progressHeightScale = 1.0f;
    TuningColor progressColor{255, 205, 70};
    bool showTips = true;
    float minimumSeconds = 1.4f;
    float stallTimeoutSeconds = 4.0f;
    float itemTimeoutSeconds = 10.0f;
    float absoluteTimeoutSeconds = 15.0f;
};

/// @brief アニメーターのステート1つ分の再生設定。
struct AnimatorStateTuning {
    /// @brief 遷移ブレンド時間（秒）。0なら即座に切り替える。
    /// @details 既定値は従来のブレンド速度（7.2/秒）と同等。
    float blendSeconds = 0.139f;
    float playbackSpeed = 1.0f; ///< 再生速度倍率。
    bool isLooping = true;      ///< ループ再生するか。
    /// @brief ルートモーションを使うか。既定は無効（その場再生）。
    /// @details 有効にすると、アニメーションの腰の水平移動量で
    ///          キャラクター自体が動き、コード側の移動は止まる。
    bool isRootMotionEnabled = false;
    float rootMotionScale = 1.0f; ///< ルート移動量の倍率。
    /// @brief 上下動もルートモーションとして位置へ反映するか。
    /// @details 無効時は従来どおり腰高さ比で正規化した上下動を
    ///          見た目だけに残す。有効時は位置のYへ加算する。
    bool isRootMotionVertical = false;
};

/// @brief キャラクター1体分のアニメーター設定。
/// @details ビヘイビアツリーの優先順位は
///          回避＞ジャンプ＞攻撃＞空中保持＞ダッシュ＞移動＞待機で固定し、
///          ここでは遷移条件のしきい値・有効無効と再生設定を変える。
///          照準（Aim）は上半身レイヤーとして並行に評価する。
struct CharacterAnimatorTuning {
    float moveInputThreshold = 0.01f; ///< 移動ステートへ入る入力の大きさ。
    bool isDodgeEnabled = true;
    bool isJumpEnabled = true;
    bool isAimEnabled = true;
    bool isAttackEnabled = true;
    bool isMoveEnabled = true;
    bool isDashEnabled = true;
    bool isHitEnabled = true;   ///< 被弾リアクション（敵）。
    bool isDownEnabled = true;  ///< ダウン（敵）。
    bool isDeathEnabled = true; ///< 死亡（敵）。
    AnimatorStateTuning idle;
    AnimatorStateTuning move;
    AnimatorStateTuning jump{0.139f, 1.0f, false};
    AnimatorStateTuning dodge{0.139f, 1.0f, false};
    AnimatorStateTuning aim{0.139f, 1.0f, false};
    AnimatorStateTuning attack{0.139f, 1.0f, false};
    AnimatorStateTuning shoot{0.05f, 1.0f, false};
    AnimatorStateTuning coinThrow{0.08f, 1.0f, false};
    AnimatorStateTuning reload{0.12f, 1.0f, false};
    AnimatorStateTuning dash{0.12f, 1.0f, true};
    AnimatorStateTuning hit{0.08f, 1.0f, false};
    AnimatorStateTuning down{0.18f, 1.0f, true};
    AnimatorStateTuning death{0.12f, 1.0f, false};
};

/// @brief エディタからブレンド遷移を確認するためのプレビュー指定。
/// @details アニメーションプレビュー起動中だけ有効で、本編の遷移には
///          影響しない。遷移元・遷移先とブレンド率をエディタの
///          スライダーで変えると、自動保存と実行中反映でモデルへ出る。
struct BlendPreviewTuning {
    bool isEnabled = false;          ///< ブレンド確認を有効にするか。
    /// @brief "player" / "enemy" / "enemy:melee" 等の種類別指定。
    std::string target = "player";
    std::string fromState = "idle";  ///< 遷移元ステート名。
    std::string toState = "move";    ///< 遷移先ステート名。
    float blendRate = 0.5f;          ///< 手動確認用のブレンド率（0〜1）。
    bool isPlayTransition = false;   ///< 遷移を繰り返し再生するか。
};

/// @brief プレイヤーと敵のアニメーター設定。
/// @details 敵は従来ブレンド無しで切り替えていたため、既定の
///          ブレンド時間は0にして見た目を変えない。
struct AnimatorTuning {
    CharacterAnimatorTuning player;
    CharacterAnimatorTuning enemy; ///< 敵共通（種類別が無い設定の土台）。
    // 敵の種類別アニメーター。設定ファイルに無い場合は敵共通を継ぐ。
    CharacterAnimatorTuning enemyMelee;
    CharacterAnimatorTuning enemyShooter;
    CharacterAnimatorTuning enemyHeavy;
    CharacterAnimatorTuning enemyShield;
    CharacterAnimatorTuning enemyBoss;
    BlendPreviewTuning blendPreview;

    AnimatorTuning()
    {
        // 敵は従来ブレンド無しで切り替えていたため、既定の
        // ブレンド時間は0にして見た目を変えない。
        CharacterAnimatorTuning* enemies[] = {
            &enemy, &enemyMelee, &enemyShooter,
            &enemyHeavy, &enemyShield, &enemyBoss,
        };
        for (CharacterAnimatorTuning* character : enemies) {
            AnimatorStateTuning* states[] = {
                &character->idle, &character->move, &character->jump,
                &character->dodge, &character->aim, &character->attack,
                &character->shoot, &character->coinThrow,
                &character->reload, &character->dash,
                &character->hit, &character->down, &character->death,
            };
            for (AnimatorStateTuning* state : states) {
                state->blendSeconds = 0.0f;
            }
        }
    }
};

/// @brief ゲーム中オプションで変える音量とキーコンフィグ。
/// @details キー名は "Space" "Shift" "F" 等、パッドはDualSenseの
///          ボタン番号（0 □、1 ×、2 ○、3 △、4 L1、5 R1、10 L3、11 R3）。
struct OptionsTuning {
    float masterVolume = 0.8f;
    float bgmVolume = 1.0f;
    float seVolume = 1.0f;
    std::string keyJump = "Space";
    std::string keyDash = "Shift";
    std::string keyCoinThrow = "F";
    std::string keyReload = "R";
    std::string keyCoinReload = "G";
    std::string keyLockOn = "Q";
    int padJump = 1;
    int padDash = 2;
    int padCoinThrow = 4;
    int padReload = 0;
    int padCoinReload = 5;
    int padLockOn = 3;
};

/// @brief 設定ファイル全体。既定値は従来の見た目・挙動と一致する。
struct TuningValues {
    PlayerTuning player;
    EnemyTuning enemy;
    GunTuning gun;
    CameraTuning camera;
    CoinTuning coin;
    AudioTuning audio;
    VoiceTuning voice;
    EffectsTuning effects;
    ArenaTuning arena;
    LightsTuning lights;
    std::vector<TuningVector3> spawnPoints{
        {0.0f, 0.8f, 31.0f}, {25.5f, 2.4f, 14.0f}, {-24.0f, 1.6f, 4.0f},
        {30.0f, 0.0f, -28.0f}, {-30.0f, 0.0f, -14.0f}, {-28.0f, 0.0f, 28.0f},
        {28.0f, 0.0f, 28.0f}, {0.0f, 0.45f, -31.0f},
    };
    std::vector<WaveTuning> waves{{4, 1, 0, 0, 0}, {2, 2, 0, 2, 0},
                                  {2, 1, 1, 1, 1}};
    ShaderTuning shader;
    UiTuning ui;
    TitleTuning title;
    LoadingTuning loading;
    GameplayTuning gameplay;
    AnimatorTuning animator;
    OptionsTuning options;
};

/// @brief `config/tuning.json` の読み込みと実行中の再読み込み。
/// @details ファイルが無い、読めない、壊れている場合は既定値で動く。
///          数値項目は実行中に反映される。モデルとアニメーションの
///          差し替えは、読み込み済みハンドルを保つため再起動で反映する。
class TuningConfig {
public:
    TuningConfig() = default;

    /// @brief 設定ファイルを探して読み込む。見つからなければ既定値のまま。
    void Load();

    /// @brief 一定間隔で設定ファイルの更新を確認し、数値を反映する。
    /// @param deltaTime 実時間の経過秒。
    void UpdateHotReload(float deltaTime);

    /// @brief 現在の設定値。
    const TuningValues& GetValues() const { return values_; }

    /// @brief ゲーム中オプションが値を書き換えるための参照。
    TuningValues& GetMutableValues() { return values_; }

    /// @brief オプションで変えた値を config/options.json へ保存する。
    /// @details tuning.json はエディタが管理するため上書きせず、
    ///          同じキー名の options.json を読み込み時に上へ重ねる。
    void SaveOptions() const;

    /// @brief 相対パスを設定ファイルのある場所基準で解決する。
    /// @details 実行フォルダが違っても、エディタで取り込んだ
    ///          assets/ 配下のファイルを読めるようにする。
    ///          解決できない場合は元のパスをそのまま返す。
    std::string ResolveAssetPath(const std::string& path) const;

    /// @brief 読み込んだ設定ファイルのパス。無ければ空文字列。
    std::string GetConfigPathString() const
    {
        return hasConfigPath_ ? configPath_.string() : std::string{};
    }

private:
    bool ReloadFromDisk();
    std::filesystem::path FindConfigPath() const;

    TuningValues values_;
    std::filesystem::path configPath_;
    std::filesystem::file_time_type lastWriteTime_{};
    bool hasConfigPath_ = false;
    bool hasWriteTime_ = false;
    float reloadTimerSeconds_ = 0.0f;
};
