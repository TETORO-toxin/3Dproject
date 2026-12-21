/// @file AnimationAttach.cpp
/// @brief アニメーションのボーン照合とルート移動の正規化。

#include "AnimationAttach.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <map>
#include <string>
#include <vector>

#include "ModelBounds.h"

namespace {

/// @brief 主要ボーンの候補名。Mixamo、VRM、一般的な英語名、MMD名を含む。
/// @details アニメーション側に見つかった名前が本体にもあるかで照合する。
///          別リグ（例: mixamorig:Hips と J_Bip_C_Hips）では名前が
///          一致しないため、一致数が少なくなる。
constexpr const char* kBoneNameCandidates[] = {
    // 腰・背骨・胸・首・頭
    "mixamorig:Hips", "Hips", "J_Bip_C_Hips", "Pelvis", "腰",
    "mixamorig:Spine", "Spine", "J_Bip_C_Spine", "上半身",
    "mixamorig:Spine1", "Spine1", "Chest", "J_Bip_C_Chest", "上半身2",
    "mixamorig:Spine2", "Spine2", "UpperChest", "J_Bip_C_UpperChest",
    "mixamorig:Neck", "Neck", "J_Bip_C_Neck", "首",
    "mixamorig:Head", "Head", "J_Bip_C_Head", "頭",
    // 肩・腕・手（左）
    "mixamorig:LeftShoulder", "LeftShoulder", "J_Bip_L_Shoulder", "左肩",
    "mixamorig:LeftArm", "LeftArm", "LeftUpperArm", "J_Bip_L_UpperArm",
    "左腕",
    "mixamorig:LeftForeArm", "LeftForeArm", "LeftLowerArm",
    "J_Bip_L_LowerArm", "左ひじ",
    "mixamorig:LeftHand", "LeftHand", "J_Bip_L_Hand", "左手首",
    // 肩・腕・手（右）
    "mixamorig:RightShoulder", "RightShoulder", "J_Bip_R_Shoulder", "右肩",
    "mixamorig:RightArm", "RightArm", "RightUpperArm", "J_Bip_R_UpperArm",
    "右腕",
    "mixamorig:RightForeArm", "RightForeArm", "RightLowerArm",
    "J_Bip_R_LowerArm", "右ひじ",
    "mixamorig:RightHand", "RightHand", "J_Bip_R_Hand", "右手首",
    // 脚・足（左）
    "mixamorig:LeftUpLeg", "LeftUpLeg", "LeftUpperLeg", "LeftThigh",
    "J_Bip_L_UpperLeg", "左足",
    "mixamorig:LeftLeg", "LeftLeg", "LeftLowerLeg", "LeftShin",
    "J_Bip_L_LowerLeg", "左ひざ",
    "mixamorig:LeftFoot", "LeftFoot", "J_Bip_L_Foot", "左足首",
    "mixamorig:LeftToeBase", "LeftToeBase", "LeftToe", "J_Bip_L_ToeBase",
    "左つま先",
    // 脚・足（右）
    "mixamorig:RightUpLeg", "RightUpLeg", "RightUpperLeg", "RightThigh",
    "J_Bip_R_UpperLeg", "右足",
    "mixamorig:RightLeg", "RightLeg", "RightLowerLeg", "RightShin",
    "J_Bip_R_LowerLeg", "右ひざ",
    "mixamorig:RightFoot", "RightFoot", "J_Bip_R_Foot", "右足首",
    "mixamorig:RightToeBase", "RightToeBase", "RightToe", "J_Bip_R_ToeBase",
    "右つま先",
};

/// @brief 腰ボーンの候補名。先に見つかったものを腰として使う。
constexpr const char* kHipsNameCandidates[] = {
    "mixamorig:Hips", "Hips", "J_Bip_C_Hips", "Pelvis", "腰",
    "mixamorig:Spine", "Spine", "J_Bip_C_Spine",
};

/// @brief フレームのローカル行列から平行移動成分を取り出す。
VECTOR FrameLocalPosition(int modelHandle, int frameIndex)
{
    const MATRIX matrix = MV1GetFrameLocalMatrix(modelHandle, frameIndex);
    return VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
}

/// @brief 腰フレームを探し、その静止位置を返す。無ければ-1。
int FindHipsFrame(int modelHandle, VECTOR& restPosition)
{
    for (const char* name : kHipsNameCandidates) {
        const int frameIndex = MV1SearchFrame(modelHandle, name);
        if (frameIndex != -1) {
            restPosition = FrameLocalPosition(modelHandle, frameIndex);
            return frameIndex;
        }
    }
    return -1;
}

/// @brief フレームのモデル空間行列を親をたどって合成する。
/// @details MV1GetFrameLocalWorldMatrixはモデル自体の位置・拡大率を
///          含む場合があるため、単位比の測定には使わない。親の
///          ローカル行列だけを合成し、モデル空間の姿勢を取り出す。
MATRIX FrameModelSpaceMatrix(int modelHandle, int frameIndex)
{
    MATRIX matrix = MV1GetFrameLocalMatrix(modelHandle, frameIndex);
    int parentIndex = MV1GetFrameParent(modelHandle, frameIndex);
    // 壊れた階層で無限にたどらないよう深さに上限を付ける。
    for (int depth = 0; parentIndex != -1 && depth < 64; ++depth) {
        matrix = MMult(matrix,
                       MV1GetFrameLocalMatrix(modelHandle, parentIndex));
        parentIndex = MV1GetFrameParent(modelHandle, parentIndex);
    }
    return matrix;
}

/// @brief フレーム名を対応付け用に正規化する。
/// @details 接頭辞（mixamorig: 等のコロンより前）、区切り文字、
///          大文字小文字を取り除き、腕・脚まわりの言い換え
///          （UpperArm→Arm、ForeArm→LowerArm 等）をそろえる。
///          本体とアニメーションで表記が違っても同じ骨を結べる
///          ようにするためのもので、左右は区別したままにする。
std::string NormalizeFrameName(const char* name)
{
    if (name == nullptr) {
        return "";
    }
    std::string text = name;
    const size_t colon = text.rfind(':');
    if (colon != std::string::npos) {
        text = text.substr(colon + 1);
    }
    std::string normalized;
    for (const unsigned char ch : text) {
        if (std::isalnum(ch)) {
            normalized.push_back(
                static_cast<char>(std::tolower(ch)));
        }
    }
    const auto replaceAll = [&normalized](const char* from,
                                          const char* to) {
        const std::string fromText = from;
        size_t position = 0;
        while ((position = normalized.find(fromText, position)) !=
               std::string::npos) {
            normalized.replace(position, fromText.size(), to);
            position += std::string(to).size();
        }
    };
    replaceAll("upperarm", "arm");
    replaceAll("forearm", "lowerarm");
    replaceAll("upleg", "upperleg");
    replaceAll("shin", "lowerleg");
    // 接頭辞として残る rig 名を取り除く。
    for (const char* prefix :
         {"ccbase", "bip001", "bip01", "jbip", "mixamorig",
          "armature", "bip"}) {
        const std::string prefixText = prefix;
        if (normalized.rfind(prefixText, 0) == 0 &&
            normalized.size() > prefixText.size()) {
            normalized = normalized.substr(prefixText.size());
            break;
        }
    }
    return normalized;
}


/// @brief 正規化名から主要関節の分類を求める。添字は
///        kJointCandidates と同順。分からなければ-1。
/// @details CC_Base_L_Upperarm、Bip001 L UpperArm、DEF-upper_arm.L
///          のような表記でも同じ関節として扱う。完全一致の候補名
///          では拾えない大容量モデルのリグ向けで、完全一致で
///          見つかる関節の扱いは変えない。
int ClassifyJointFrame(const std::string& normalizedInput)
{
    std::string name = normalizedInput;
    for (const char* prefix :
         {"ccbase", "bip001", "bip01", "mixamorig", "armature",
          "metarig", "def", "rig", "character"}) {
        const std::string prefixText = prefix;
        if (name.rfind(prefixText, 0) == 0 &&
            name.size() > prefixText.size()) {
            const std::string rest = name.substr(prefixText.size());
            // "right" の先頭 "rig" のような通常の単語の一部を
            // 接頭辞として切り取らない。残りが左右・体幹の
            // 始まりの場合だけ接頭辞として扱う。
            if (rest.front() == 'l' || rest.front() == 'r' ||
                rest.rfind("hips", 0) == 0 ||
                rest.rfind("pelvis", 0) == 0 ||
                rest.rfind("spine", 0) == 0 ||
                rest.rfind("chest", 0) == 0 ||
                rest.rfind("neck", 0) == 0 ||
                rest.rfind("head", 0) == 0) {
                name = rest;
                break;
            }
        }
    }
    const auto contains = [&name](const char* part) {
        return name.find(part) != std::string::npos;
    };
    const bool isLeft =
        contains("left") ||
        (name.size() > 1 && name.front() == 'l' &&
         name.rfind("lower", 0) != 0 && name.rfind("leg", 0) != 0) ||
        (name.size() > 1 && name.back() == 'l');
    const bool isRight = contains("right") ||
                         (name.size() > 1 && name.front() == 'r') ||
                         (name.size() > 1 && name.back() == 'r');
    if (contains("hips") || contains("pelvis") ||
        contains("waist") || name == "root" || name == "hip") {
        return 0;
    }
    if (contains("upperchest") || contains("spine1") ||
        contains("spine2") || contains("chest")) {
        return 2;
    }
    if (contains("spine") || contains("torso") || name == "body") {
        return 1;
    }
    if (contains("neck")) {
        return 3;
    }
    if (contains("head") && !contains("headtop")) {
        return 4;
    }
    if (!isLeft && !isRight) {
        return -1;
    }
    const int side = isLeft ? 0 : 1;
    if (contains("shoulder") || contains("clavicle")) {
        return side == 0 ? 5 : 9;
    }
    if (contains("forearm") || contains("lowerarm") ||
        contains("elbow") || contains("arm2")) {
        return side == 0 ? 7 : 11;
    }
    if (contains("upperarm") || contains("arm")) {
        return side == 0 ? 6 : 10;
    }
    if ((contains("hand") || contains("wrist")) &&
        !contains("finger") && !contains("thumb")) {
        return side == 0 ? 8 : 12;
    }
    if (contains("upleg") || contains("upperleg") ||
        contains("thigh") || contains("leg1")) {
        return side == 0 ? 13 : 16;
    }
    if (contains("lowerleg") || contains("shin") ||
        contains("calf") || contains("leg2") || contains("leg")) {
        return side == 0 ? 14 : 17;
    }
    if ((contains("foot") || contains("ankle")) &&
        !contains("toe")) {
        return side == 0 ? 15 : 18;
    }
    return -1;
}

/// @brief 関節分類に合う最初のフレームを探す。無ければ-1。
int FindClassifiedJointFrame(int modelHandle, int jointIndex)
{
    const int frameCount = MV1GetFrameNum(modelHandle);
    for (int i = 0; i < frameCount; ++i) {
        const char* name = MV1GetFrameName(modelHandle, i);
        if (ClassifyJointFrame(NormalizeFrameName(name)) ==
            jointIndex) {
            return i;
        }
    }
    return -1;
}

/// @brief 骨区間の測定に使う関節の候補名。
/// @details 本体とアニメーションの両方に同じ名前がある関節だけを
///          使う。腰が原点付近にあるモデルでも、骨の長さそのもの
///          から大きさを測れるため、腰までの距離だけで測るより
///          異常値になりにくい。
struct JointCandidates {
    const char* names[5];
};

constexpr JointCandidates kJointCandidates[] = {
    {{"mixamorig:Hips", "Hips", "J_Bip_C_Hips", "Pelvis", "腰"}},
    {{"mixamorig:Spine", "Spine", "J_Bip_C_Spine", "上半身", nullptr}},
    {{"mixamorig:Spine1", "Spine1", "Chest", "J_Bip_C_Chest", "上半身2"}},
    {{"mixamorig:Neck", "Neck", "J_Bip_C_Neck", "首", nullptr}},
    {{"mixamorig:Head", "Head", "J_Bip_C_Head", "頭", nullptr}},
    {{"mixamorig:LeftShoulder", "LeftShoulder", "J_Bip_L_Shoulder",
      "左肩", nullptr}},
    {{"mixamorig:LeftArm", "LeftArm", "LeftUpperArm", "J_Bip_L_UpperArm",
      "左腕"}},
    {{"mixamorig:LeftForeArm", "LeftForeArm", "LeftLowerArm",
      "J_Bip_L_LowerArm", "左ひじ"}},
    {{"mixamorig:LeftHand", "LeftHand", "J_Bip_L_Hand", "左手首", nullptr}},
    {{"mixamorig:RightShoulder", "RightShoulder", "J_Bip_R_Shoulder",
      "右肩", nullptr}},
    {{"mixamorig:RightArm", "RightArm", "RightUpperArm",
      "J_Bip_R_UpperArm", "右腕"}},
    {{"mixamorig:RightForeArm", "RightForeArm", "RightLowerArm",
      "J_Bip_R_LowerArm", "右ひじ"}},
    {{"mixamorig:RightHand", "RightHand", "J_Bip_R_Hand", "右手首",
      nullptr}},
    {{"mixamorig:LeftUpLeg", "LeftUpLeg", "LeftUpperLeg", "LeftThigh",
      "J_Bip_L_UpperLeg"}},
    {{"mixamorig:LeftLeg", "LeftLeg", "LeftLowerLeg", "LeftShin",
      "J_Bip_L_LowerLeg"}},
    {{"mixamorig:LeftFoot", "LeftFoot", "J_Bip_L_Foot", "左足首", nullptr}},
    {{"mixamorig:RightUpLeg", "RightUpLeg", "RightUpperLeg", "RightThigh",
      "J_Bip_R_UpperLeg"}},
    {{"mixamorig:RightLeg", "RightLeg", "RightLowerLeg", "RightShin",
      "J_Bip_R_LowerLeg"}},
    {{"mixamorig:RightFoot", "RightFoot", "J_Bip_R_Foot", "右足首",
      nullptr}},
};

/// @brief 骨区間（関節の組）。添字は kJointCandidates に対応する。
constexpr int kJointPairs[][2] = {
    {0, 1},  {1, 2},  {2, 3},  {3, 4},   // 腰から頭
    {2, 5},  {5, 6},  {6, 7},  {7, 8},   // 左腕
    {2, 9},  {9, 10}, {10, 11}, {11, 12}, // 右腕
    {0, 13}, {13, 14}, {14, 15},         // 左脚
    {0, 16}, {16, 17}, {17, 18},         // 右脚
};

/// @brief 両モデルに同名で存在する関節のモデル空間位置を求める。
bool FindJointPositions(int baseModelHandle, int animationModelHandle,
                        const JointCandidates& candidates, int jointIndex,
                        VECTOR& basePosition, VECTOR& animationPosition)
{
    for (const char* name : candidates.names) {
        if (name == nullptr) {
            continue;
        }
        const int baseFrame = MV1SearchFrame(baseModelHandle, name);
        const int animationFrame =
            MV1SearchFrame(animationModelHandle, name);
        if (baseFrame == -1 || animationFrame == -1) {
            continue;
        }
        const MATRIX baseMatrix =
            FrameModelSpaceMatrix(baseModelHandle, baseFrame);
        const MATRIX animationMatrix =
            FrameModelSpaceMatrix(animationModelHandle, animationFrame);
        basePosition =
            VGet(baseMatrix.m[3][0], baseMatrix.m[3][1], baseMatrix.m[3][2]);
        animationPosition = VGet(animationMatrix.m[3][0],
                                 animationMatrix.m[3][1],
                                 animationMatrix.m[3][2]);
        return std::isfinite(basePosition.x) &&
               std::isfinite(basePosition.y) &&
               std::isfinite(basePosition.z) &&
               std::isfinite(animationPosition.x) &&
               std::isfinite(animationPosition.y) &&
               std::isfinite(animationPosition.z);
    }
    // 完全一致が無い関節は、正規化した分類で両モデルから探す。
    const int baseFrame =
        FindClassifiedJointFrame(baseModelHandle, jointIndex);
    const int animationFrame =
        FindClassifiedJointFrame(animationModelHandle, jointIndex);
    if (baseFrame == -1 || animationFrame == -1) {
        return false;
    }
    const MATRIX baseMatrix =
        FrameModelSpaceMatrix(baseModelHandle, baseFrame);
    const MATRIX animationMatrix =
        FrameModelSpaceMatrix(animationModelHandle, animationFrame);
    basePosition =
        VGet(baseMatrix.m[3][0], baseMatrix.m[3][1], baseMatrix.m[3][2]);
    animationPosition = VGet(animationMatrix.m[3][0],
                             animationMatrix.m[3][1],
                             animationMatrix.m[3][2]);
    return std::isfinite(basePosition.x) &&
           std::isfinite(basePosition.y) &&
           std::isfinite(basePosition.z) &&
           std::isfinite(animationPosition.x) &&
           std::isfinite(animationPosition.y) &&
           std::isfinite(animationPosition.z);
}

float MedianOf(std::vector<float> values)
{
    if (values.empty()) {
        return 0.0f;
    }
    std::sort(values.begin(), values.end());
    const size_t middle = values.size() / 2;
    if (values.size() % 2 == 1) {
        return values[middle];
    }
    return (values[middle - 1] + values[middle]) * 0.5f;
}

/// @brief 骨区間の長さからスケルトンの大きさ比を測る。
/// @details 区間ごとの比の中央値を使うため、1つの骨だけ単位や
///          位置が異常でも全体へ波及しない。中央値から2倍以上
///          離れた区間は測定から外し、残りが半数未満なら測定
///          できなかったものとして補正しない（極小化・巨大化で
///          見えなくなるより、従来表示のままにする）。
/// @return 測定できた区間数。0なら測定できていない。
int MeasureSkeletonSizeRatio(int baseModelHandle,
                             int animationModelHandle,
                             float& baseSkeletonSize,
                             float& animationSkeletonSize, float& ratio)
{
    constexpr int kJointCount =
        static_cast<int>(sizeof(kJointCandidates) /
                         sizeof(kJointCandidates[0]));
    VECTOR basePositions[kJointCount]{};
    VECTOR animationPositions[kJointCount]{};
    bool jointFound[kJointCount]{};
    for (int i = 0; i < kJointCount; ++i) {
        jointFound[i] = FindJointPositions(baseModelHandle,
                                           animationModelHandle,
                                           kJointCandidates[i], i,
                                           basePositions[i],
                                           animationPositions[i]);
    }
    std::vector<float> baseLengths;
    std::vector<float> animationLengths;
    std::vector<float> ratios;
    for (const auto& pair : kJointPairs) {
        if (!jointFound[pair[0]] || !jointFound[pair[1]]) {
            continue;
        }
        const float baseLength =
            VSize(VSub(basePositions[pair[0]], basePositions[pair[1]]));
        const float animationLength = VSize(
            VSub(animationPositions[pair[0]], animationPositions[pair[1]]));
        // 長さがほぼ0の区間（関節が重なっている等）は比が暴れる
        // ため使わない。
        if (!std::isfinite(baseLength) ||
            !std::isfinite(animationLength) || baseLength < 0.001f ||
            animationLength < 0.001f) {
            continue;
        }
        const float segmentRatio = baseLength / animationLength;
        if (!std::isfinite(segmentRatio) || segmentRatio < 0.0001f ||
            segmentRatio > 10000.0f) {
            continue;
        }
        baseLengths.push_back(baseLength);
        animationLengths.push_back(animationLength);
        ratios.push_back(segmentRatio);
    }
    if (ratios.size() < 2) {
        return 0;
    }
    const float medianRatio = MedianOf(ratios);
    std::vector<float> consistentBase;
    std::vector<float> consistentAnimation;
    std::vector<float> consistentRatios;
    for (size_t i = 0; i < ratios.size(); ++i) {
        if (ratios[i] >= medianRatio * 0.5f &&
            ratios[i] <= medianRatio * 2.0f) {
            consistentBase.push_back(baseLengths[i]);
            consistentAnimation.push_back(animationLengths[i]);
            consistentRatios.push_back(ratios[i]);
        }
    }
    if (consistentRatios.size() < 2 ||
        consistentRatios.size() * 2 < ratios.size()) {
        return 0;
    }
    baseSkeletonSize = MedianOf(consistentBase);
    animationSkeletonSize = MedianOf(consistentAnimation);
    ratio = MedianOf(consistentRatios);
    return static_cast<int>(consistentRatios.size());
}

/// @brief 原点から腰までの距離で大きさの目安を求める（予備測定）。
/// @details 骨区間が測れないモデル向け。腰が原点付近にある場合は
///          距離が異常に小さくなり補正が暴れるため、十分な距離が
///          ある場合だけ使う。
float SkeletonSizeEstimate(int modelHandle, int hipsFrameIndex)
{
    const MATRIX matrix =
        FrameModelSpaceMatrix(modelHandle, hipsFrameIndex);
    const VECTOR translation =
        VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
    const float distance = VSize(translation);
    if (std::isfinite(distance) && distance > 0.05f) {
        return distance;
    }
    return 0.0f;
}

/// @brief 姿勢の実測値。装着前後の比較に使う。
struct PoseMeasurement {
    bool isMeasured = false;
    VECTOR hipsPosition = VGet(0.0f, 0.0f, 0.0f);
    float boneSpread = 0.0f;
    float frameScale = 0.0f;
    // 主要関節ごとのモデル空間位置（kJointCandidatesと同順）。
    // 装着前後で骨が実際に動いたかを測るために残す。
    std::vector<VECTOR> jointPositions;
    std::vector<char> jointFound;
};

/// @brief 主要関節のモデル空間位置から腰位置・広がり・骨スケールを測る。
PoseMeasurement MeasurePose(int modelHandle)
{
    PoseMeasurement result;
    VECTOR minimum = VGet(0.0f, 0.0f, 0.0f);
    VECTOR maximum = VGet(0.0f, 0.0f, 0.0f);
    std::vector<float> frameScales;
    int jointCount = 0;
    const int candidateCount =
        static_cast<int>(sizeof(kJointCandidates) /
                         sizeof(kJointCandidates[0]));
    result.jointPositions.assign(candidateCount, VGet(0.0f, 0.0f, 0.0f));
    result.jointFound.assign(candidateCount, 0);
    int candidateIndex = 0;
    for (const JointCandidates& candidates : kJointCandidates) {
        const int currentCandidateIndex = candidateIndex++;
        int frameIndex = -1;
        for (const char* name : candidates.names) {
            if (name == nullptr) {
                continue;
            }
            frameIndex = MV1SearchFrame(modelHandle, name);
            if (frameIndex != -1) {
                break;
            }
        }
        if (frameIndex == -1) {
            frameIndex = FindClassifiedJointFrame(
                modelHandle, currentCandidateIndex);
        }
        if (frameIndex == -1) {
            continue;
        }
        const MATRIX matrix =
            FrameModelSpaceMatrix(modelHandle, frameIndex);
        const VECTOR position =
            VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            // 1つでもNaNなら姿勢全体が壊れている。測定値として
            // 異常を返し、呼び出し側で無効化させる。
            result.isMeasured = true;
            result.boneSpread = -1.0f;
            return result;
        }
        result.jointPositions[currentCandidateIndex] = position;
        result.jointFound[currentCandidateIndex] = 1;
        if (jointCount == 0) {
            minimum = position;
            maximum = position;
            result.hipsPosition = position;
        } else {
            minimum.x = std::min(minimum.x, position.x);
            minimum.y = std::min(minimum.y, position.y);
            minimum.z = std::min(minimum.z, position.z);
            maximum.x = std::max(maximum.x, position.x);
            maximum.y = std::max(maximum.y, position.y);
            maximum.z = std::max(maximum.z, position.z);
        }
        // 骨行列の基底の長さ。位置が正常でもスケールが0や100倍
        // ならメッシュだけ潰れる／膨らむため、合わせて見る。
        const float scaleX = VSize(VGet(matrix.m[0][0], matrix.m[0][1],
                                        matrix.m[0][2]));
        const float scaleY = VSize(VGet(matrix.m[1][0], matrix.m[1][1],
                                        matrix.m[1][2]));
        const float scaleZ = VSize(VGet(matrix.m[2][0], matrix.m[2][1],
                                        matrix.m[2][2]));
        const float frameScale = (scaleX + scaleY + scaleZ) / 3.0f;
        if (std::isfinite(frameScale) && frameScale > 0.0f) {
            frameScales.push_back(frameScale);
        }
        ++jointCount;
    }
    // 関節が少なすぎるモデルは判定できないため測定できなかった
    // ものとして扱い、従来どおり使う。
    if (jointCount < 4) {
        return result;
    }
    result.isMeasured = true;
    result.boneSpread = VSize(VSub(maximum, minimum));
    result.frameScale = MedianOf(frameScales);
    return result;
}

/// @brief 全フレームの位置から広がりを測る（関節名が分からない場合）。
/// @details 盾・ボスの共通モデルのように主要関節名が見つからない
///          モデルでは、骨の広がり比を測れず、見た目の身長計算で
///          骨の拡大分を落として「小さすぎ」と誤判定していた。
///          全フレームのモデル空間位置の広がりで代用する。姿勢の
///          有効・無効判定には使わず、拡大倍率の実測だけに使う。
PoseMeasurement MeasurePoseAllFrames(int modelHandle)
{
    PoseMeasurement result;
    const int frameCount = MV1GetFrameNum(modelHandle);
    if (frameCount < 4) {
        return result;
    }
    VECTOR minimum = VGet(0.0f, 0.0f, 0.0f);
    VECTOR maximum = VGet(0.0f, 0.0f, 0.0f);
    std::vector<float> frameScales;
    int measuredCount = 0;
    for (int i = 0; i < frameCount; ++i) {
        const MATRIX matrix = FrameModelSpaceMatrix(modelHandle, i);
        const VECTOR position =
            VGet(matrix.m[3][0], matrix.m[3][1], matrix.m[3][2]);
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            !std::isfinite(position.z)) {
            continue;
        }
        if (measuredCount == 0) {
            minimum = position;
            maximum = position;
            result.hipsPosition = position;
        } else {
            minimum.x = std::min(minimum.x, position.x);
            minimum.y = std::min(minimum.y, position.y);
            minimum.z = std::min(minimum.z, position.z);
            maximum.x = std::max(maximum.x, position.x);
            maximum.y = std::max(maximum.y, position.y);
            maximum.z = std::max(maximum.z, position.z);
        }
        const float scaleX = VSize(VGet(matrix.m[0][0], matrix.m[0][1],
                                        matrix.m[0][2]));
        const float scaleY = VSize(VGet(matrix.m[1][0], matrix.m[1][1],
                                        matrix.m[1][2]));
        const float scaleZ = VSize(VGet(matrix.m[2][0], matrix.m[2][1],
                                        matrix.m[2][2]));
        const float frameScale = (scaleX + scaleY + scaleZ) / 3.0f;
        if (std::isfinite(frameScale) && frameScale > 0.0f) {
            frameScales.push_back(frameScale);
        }
        ++measuredCount;
    }
    if (measuredCount < 4) {
        return result;
    }
    result.isMeasured = true;
    result.boneSpread = VSize(VSub(maximum, minimum));
    result.frameScale = MedianOf(frameScales);
    return result;
}


/// @brief 正規化名が腕まわり（肩・腕・肘・手・指）かどうか。
bool IsArmFrameName(const std::string& normalized)
{
    return normalized.find("shoulder") != std::string::npos ||
           normalized.find("arm") != std::string::npos ||
           normalized.find("elbow") != std::string::npos ||
           normalized.find("wrist") != std::string::npos ||
           normalized.find("hand") != std::string::npos ||
           normalized.find("finger") != std::string::npos ||
           normalized.find("thumb") != std::string::npos;
}

/// @brief 腕フレームの対応表と、対応が付かなかった名前一覧を作る。
void BuildArmFrameMappings(int baseModelHandle,
                           int animationModelHandle,
                           AnimationBoneMatch& match)
{
    std::map<std::string, int> animationFrames;
    std::map<std::string, std::string> animationNames;
    const int animationFrameCount = MV1GetFrameNum(animationModelHandle);
    for (int i = 0; i < animationFrameCount; ++i) {
        const char* name = MV1GetFrameName(animationModelHandle, i);
        const std::string normalized = NormalizeFrameName(name);
        if (!IsArmFrameName(normalized)) {
            continue;
        }
        // 同じ正規化名が複数ある場合は曖昧なため対応付けない。
        if (animationFrames.count(normalized) != 0) {
            animationFrames[normalized] = -1;
            continue;
        }
        animationFrames[normalized] = i;
        animationNames[normalized] = name != nullptr ? name : "";
    }
    std::map<std::string, bool> usedAnimation;
    const auto appendUnmatched = [](std::string& list,
                                    const std::string& name) {
        if (list.size() > 240) {
            return;
        }
        if (!list.empty()) {
            list += ",";
        }
        list += name;
    };
    const int baseFrameCount = MV1GetFrameNum(baseModelHandle);
    for (int i = 0; i < baseFrameCount; ++i) {
        const char* name = MV1GetFrameName(baseModelHandle, i);
        const std::string normalized = NormalizeFrameName(name);
        if (!IsArmFrameName(normalized)) {
            continue;
        }
        const auto found = animationFrames.find(normalized);
        if (found == animationFrames.end() || found->second == -1 ||
            usedAnimation[normalized]) {
            appendUnmatched(match.unmatchedBaseArmFrames,
                            name != nullptr ? name : "");
            continue;
        }
        usedAnimation[normalized] = true;
        ArmFrameMapping mapping;
        mapping.baseFrameIndex = i;
        mapping.animationFrameIndex = found->second;
        mapping.baseRestLocalMatrix =
            MV1GetFrameLocalMatrix(baseModelHandle, i);
        match.armFrameMappings.push_back(mapping);
    }
    for (const auto& entry : animationFrames) {
        if (!usedAnimation[entry.first]) {
            appendUnmatched(match.unmatchedAnimationArmFrames,
                            animationNames[entry.first]);
        }
    }
}

/// @brief 2つの骨の向きの角度差（度）。長さが無い場合は0。
float SegmentAngleDegrees(const VECTOR& restFrom, const VECTOR& restTo,
                          const VECTOR& attachedFrom,
                          const VECTOR& attachedTo)
{
    const VECTOR restDirection = VSub(restTo, restFrom);
    const VECTOR attachedDirection = VSub(attachedTo, attachedFrom);
    const float restLength = VSize(restDirection);
    const float attachedLength = VSize(attachedDirection);
    if (restLength < 0.0001f || attachedLength < 0.0001f ||
        !std::isfinite(restLength) || !std::isfinite(attachedLength)) {
        return 0.0f;
    }
    const float cosine = std::clamp(
        VDot(restDirection, attachedDirection) /
            (restLength * attachedLength),
        -1.0f, 1.0f);
    return std::acos(cosine) * 180.0f / DX_PI_F;
}

/// @brief 補正量の上限（m）。異常な値でモデルが飛ばないようにする。
constexpr float kMaxCorrection = 2.5f;

float ClampCorrection(float value)
{
    if (!std::isfinite(value)) {
        return 0.0f;
    }
    return std::clamp(value, -kMaxCorrection, kMaxCorrection);
}

} // namespace

AnimationBoneMatch EvaluateAnimationBoneMatch(int baseModelHandle,
                                              int animationModelHandle)
{
    AnimationBoneMatch match;
    if (baseModelHandle == -1 || animationModelHandle == -1) {
        match.isUsable = false;
        return match;
    }
    for (const char* name : kBoneNameCandidates) {
        if (MV1SearchFrame(animationModelHandle, name) == -1) {
            continue;
        }
        ++match.totalCount;
        if (MV1SearchFrame(baseModelHandle, name) != -1) {
            ++match.matchedCount;
        }
    }
    // 主要ボーンが4つ以上見つかり、半数未満しか一致しない場合は
    // 別リグとみなす。名前が分からないモデル（totalCountが小さい）は
    // 従来どおり使い、既存アニメーションを壊さない。
    match.isUsable = match.totalCount < 4 ||
                     match.matchedCount * 2 >= match.totalCount;
    match.isLowNameMatch = !match.isUsable;
    match.baseFrameCount = MV1GetFrameNum(baseModelHandle);
    match.animationFrameCount = MV1GetFrameNum(animationModelHandle);
    {
        constexpr int kJointCount =
            static_cast<int>(sizeof(kJointCandidates) /
                             sizeof(kJointCandidates[0]));
        for (int i = 0; i < kJointCount; ++i) {
            if (FindClassifiedJointFrame(animationModelHandle, i) ==
                -1) {
                continue;
            }
            ++match.normalizedTotalCount;
            if (FindClassifiedJointFrame(baseModelHandle, i) != -1) {
                ++match.normalizedMatchedCount;
            }
        }
        // 表記違いだけで関節自体はそろっている場合は、検証へ
        // 進める。実際に骨が駆動されるかは姿勢検証で実測し、
        // 名前照合で動かなければ番号順へ切り替える。
        if (!match.isUsable && match.normalizedTotalCount >= 4 &&
            match.normalizedMatchedCount * 2 >=
                match.normalizedTotalCount) {
            match.isUsable = true;
        }
    }

    VECTOR animationHipsRestPosition = VGet(0.0f, 0.0f, 0.0f);
    match.baseHipsFrameIndex =
        FindHipsFrame(baseModelHandle, match.baseHipsRestPosition);
    const int animationHipsFrameIndex =
        FindHipsFrame(animationModelHandle, animationHipsRestPosition);
    // 実際のフレーム名を残す。名前の部分一致検索では合って見えても、
    // 接頭辞違いで名前照合アタッチが骨を駆動しないことがあるため、
    // ログで本体とアニメーションの表記を比べられるようにする。
    if (match.baseHipsFrameIndex != -1) {
        const char* name =
            MV1GetFrameName(baseModelHandle, match.baseHipsFrameIndex);
        match.baseHipsFrameName = name != nullptr ? name : "";
    }
    if (animationHipsFrameIndex != -1) {
        const char* name =
            MV1GetFrameName(animationModelHandle, animationHipsFrameIndex);
        match.animationHipsFrameName = name != nullptr ? name : "";
    }
    if (match.baseHipsFrameIndex != -1 && animationHipsFrameIndex != -1 &&
        std::abs(animationHipsRestPosition.y) > 0.01f &&
        std::abs(match.baseHipsRestPosition.y) > 0.01f) {
        match.hipsHeightRatio = std::clamp(
            match.baseHipsRestPosition.y / animationHipsRestPosition.y,
            0.001f, 1000.0f);
    }
    // アニメーション側スケルトンの単位が本体と大きく違う場合、
    // アタッチしただけで骨の長さがその倍率で置き換わり、Scale
    // 設定に関わらずモデルが巨大化（または極小化）する。装着前と
    // 同じ大きさで描けるよう、単位比の逆数を補正として持つ。
    // 体格差程度の比では既存の見た目を変えないため補正しない。
    match.animationHipsRestPosition = animationHipsRestPosition;
    {
        // 骨区間の長さの中央値で測る。腰までの距離だけで測ると、
        // 腰が原点付近にあるモデル（待機モーション等）で比が
        // 異常になり、補正で極小化して見えなくなることがあった。
        float ratio = 1.0f;
        match.measuredSegmentCount = MeasureSkeletonSizeRatio(
            baseModelHandle, animationModelHandle, match.baseSkeletonSize,
            match.animationSkeletonSize, ratio);
        if (match.measuredSegmentCount == 0 &&
            match.baseHipsFrameIndex != -1 &&
            animationHipsFrameIndex != -1) {
            // 骨区間が測れない場合は腰までの距離で予備測定する。
            // どちらかが原点付近なら測定できなかったものとし、
            // 補正しない（従来表示を保つ）。
            match.baseSkeletonSize = SkeletonSizeEstimate(
                baseModelHandle, match.baseHipsFrameIndex);
            match.animationSkeletonSize = SkeletonSizeEstimate(
                animationModelHandle, animationHipsFrameIndex);
            if (match.baseSkeletonSize > 0.0f &&
                match.animationSkeletonSize > 0.0f) {
                ratio = match.baseSkeletonSize /
                        match.animationSkeletonSize;
                match.measuredSegmentCount = 1;
            }
        }
        BuildArmFrameMappings(baseModelHandle, animationModelHandle,
                              match);
        if (match.measuredSegmentCount > 0 && std::isfinite(ratio)) {
            match.skeletonSizeRatio = ratio;
            if (ratio < 0.25f || ratio > 4.0f) {
                // cmとmの100倍違いまでは打ち消せる範囲に収め、
                // それを超える異常値では極小・巨大にならないよう
                // 安全範囲で止める。
                match.animationScaleCorrection =
                    std::clamp(ratio, 0.001f, 1000.0f);
            }
        }
    }
    return match;
}

bool ValidateAnimationPose(int baseModelHandle,
                           int animationModelHandle, bool nameCheck,
                           AnimationBoneMatch& match)
{
    if (baseModelHandle == -1 || animationModelHandle == -1) {
        return false;
    }
    // 完全一致が半数未満でも、ここで即座に無効化しない。表記違い
    // のリグでは名前照合・番号順のどちらかで骨が駆動されることが
    // あり、実測で動いて正常範囲に収まれば使えるものとして戻す。
    const bool wasUsable = match.isUsable;
    match.attachWithNameCheck = nameCheck;
    match.animationCount = MV1GetAnimNum(animationModelHandle);
    PoseMeasurement rest = MeasurePose(baseModelHandle);
    const bool isJointMeasured =
        rest.isMeasured && rest.boneSpread > 0.0f;
    if (!isJointMeasured) {
        // 主要関節名が見つからないモデルは姿勢判定できないため
        // 従来どおり使う。ただし骨の拡大倍率だけは全フレームで
        // 実測し、見た目の身長計算へ渡す（盾・ボスの誤判定防止）。
        rest = MeasurePoseAllFrames(baseModelHandle);
        if (!rest.isMeasured || rest.boneSpread <= 0.0f) {
            return true;
        }
    }
    match.restHipsModelPosition = rest.hipsPosition;
    match.restBoneSpread = rest.boneSpread;

    struct CheckMeasurement {
        PoseMeasurement attached;
        float rawSpreadRatio = 1.0f;
        float rawFrameScaleRatio = 1.0f;
        float poseChangeRate = 0.0f;
        float armAngleChangeDegrees = 0.0f;
    };
    // 指定したアタッチ方式で一時アタッチし、開始・中間・終了付近の
    // 姿勢を測る。アタッチ成功でも骨が駆動されない場合（フレーム名
    // の接頭辞違い等）は、どの時刻でも静止ポーズと同一になる。
    const auto measureChecks = [&](bool useNameCheck, float& totalTimeOut,
                                   bool& attachFailedOut) {
        std::vector<CheckMeasurement> result;
        totalTimeOut = 0.0f;
        attachFailedOut = false;
        const int attachedIndex =
            MV1AttachAnim(baseModelHandle, 0, animationModelHandle,
                          useNameCheck ? TRUE : FALSE);
        if (attachedIndex == -1) {
            attachFailedOut = true;
            return result;
        }
        totalTimeOut =
            MV1GetAttachAnimTotalTime(baseModelHandle, attachedIndex);
        const float checkTimes[] = {0.0f, totalTimeOut * 0.5f,
                                    totalTimeOut * 0.95f};
        for (const float checkTime : checkTimes) {
            MV1SetAttachAnimTime(baseModelHandle, attachedIndex, checkTime);
            MV1SetAttachAnimBlendRate(baseModelHandle, attachedIndex, 1.0f);
            const PoseMeasurement attached =
                isJointMeasured ? MeasurePose(baseModelHandle)
                                : MeasurePoseAllFrames(baseModelHandle);
            if (!attached.isMeasured) {
                continue;
            }
            CheckMeasurement check;
            check.attached = attached;
            check.rawSpreadRatio = attached.boneSpread / rest.boneSpread;
            check.rawFrameScaleRatio =
                rest.frameScale > 0.0f && attached.frameScale > 0.0f
                    ? attached.frameScale / rest.frameScale
                    : 1.0f;
            if (!isJointMeasured) {
                check.poseChangeRate =
                    (std::abs(attached.boneSpread - rest.boneSpread) +
                     VSize(VSub(attached.hipsPosition,
                                rest.hipsPosition))) /
                    rest.boneSpread;
            }
            if (isJointMeasured &&
                attached.jointPositions.size() ==
                    rest.jointPositions.size()) {
                float maxChange = 0.0f;
                for (size_t i = 0; i < rest.jointPositions.size(); ++i) {
                    if (!rest.jointFound[i] || !attached.jointFound[i]) {
                        continue;
                    }
                    maxChange = std::max(
                        maxChange,
                        VSize(VSub(attached.jointPositions[i],
                                   rest.jointPositions[i])));
                }
                check.poseChangeRate = maxChange / rest.boneSpread;
                // 上腕（肩側→肘）と前腕（肘→手首）の向きの変化。
                // 体が動いても腕がTポーズのままなら、ここだけ
                // ほぼ0になる。添字は kJointCandidates に対応する。
                constexpr int kArmSegments[][2] = {
                    {6, 7}, {7, 8}, {10, 11}, {11, 12}};
                for (const auto& segment : kArmSegments) {
                    if (!rest.jointFound[segment[0]] ||
                        !rest.jointFound[segment[1]] ||
                        !attached.jointFound[segment[0]] ||
                        !attached.jointFound[segment[1]]) {
                        continue;
                    }
                    check.armAngleChangeDegrees = std::max(
                        check.armAngleChangeDegrees,
                        SegmentAngleDegrees(
                            rest.jointPositions[segment[0]],
                            rest.jointPositions[segment[1]],
                            attached.jointPositions[segment[0]],
                            attached.jointPositions[segment[1]]));
                }
            }
            result.push_back(check);
        }
        MV1DetachAnim(baseModelHandle, attachedIndex);
        return result;
    };

    float totalTime = 0.0f;
    bool attachFailed = false;
    std::vector<CheckMeasurement> checks =
        measureChecks(nameCheck, totalTime, attachFailed);
    match.animationTotalTime = totalTime;
    if (checks.empty()) {
        if (attachFailed && isJointMeasured) {
            match.isPoseChecked = true;
            match.isUsable = false;
            match.isPoseValid = false;
            return false;
        }
        return true;
    }

    // 測定結果を照合結果へ反映する。拡大倍率は検証時刻の大きい方を
    // 使う（開始時刻が静止ポーズと同一のクリップで身長を過小に
    // 見積もらないため）。
    const auto applyChecks = [&match](
                                 const std::vector<CheckMeasurement>& cs) {
        match.attachedBoneExpansion = cs.front().rawSpreadRatio;
        match.poseChangeRate = 0.0f;
        match.armAngleChangeDegrees = 0.0f;
        for (const CheckMeasurement& check : cs) {
            match.armAngleChangeDegrees = std::max(
                match.armAngleChangeDegrees,
                check.armAngleChangeDegrees);
            match.attachedBoneExpansion =
                std::max(match.attachedBoneExpansion, check.rawSpreadRatio);
            match.poseChangeRate =
                std::max(match.poseChangeRate, check.poseChangeRate);
        }
        match.isExpansionMeasured =
            std::isfinite(match.attachedBoneExpansion) &&
            match.attachedBoneExpansion > 0.0f;
        match.attachedHipsModelPosition = cs.front().attached.hipsPosition;
        match.attachedBoneSpread = cs.front().attached.boneSpread;
        match.rawSpreadRatioAtStart = cs.front().rawSpreadRatio;
        match.rawFrameScaleRatioAtStart = cs.front().rawFrameScaleRatio;
        const CheckMeasurement& middle =
            cs[std::min<size_t>(1, cs.size() - 1)];
        match.rawSpreadRatioAtMiddle = middle.rawSpreadRatio;
        match.rawFrameScaleRatioAtMiddle = middle.rawFrameScaleRatio;
    };
    applyChecks(checks);
    if (!isJointMeasured) {
        // 姿勢判定はせず、拡大倍率の実測だけ残して従来どおり使う。
        // 名前一致が低く無効化されていた場合だけ、全フレームの
        // 広がり・腰位置が実際に変化した場合に使えるものへ戻す。
        if (!wasUsable && match.poseChangeRate > 0.002f) {
            match.isUsable = true;
        }
        return match.isUsable;
    }
    match.isPoseChecked = true;

    // 補正の要否は骨区間の単位比ではなく、装着後の実測で決める。
    // 近接・射撃は装着で骨が約80倍に拡大するため補正0.01が正しく
    // ステージに合う大きさになる。一方、大型Idleは骨区間の単位比
    // が0.01でも装着後の広がりが静止ポーズと同一（拡大なし）で、
    // 補正を掛けると逆に極小化し、姿勢検証でも異常判定していた。
    // 候補は「骨区間比からの補正」と「補正なし」の2つで、実測の
    // 広がり・骨スケール・腰ずれが正常範囲に収まる方を採用する。
    const float skeletonCorrection =
        SanitizeAnimationScaleCorrection(match.animationScaleCorrection);
    const auto isValidWith = [&rest](const CheckMeasurement& check,
                                     float correction) {
        const float spreadRatio = check.rawSpreadRatio * correction;
        const float frameScaleRatio =
            check.rawFrameScaleRatio * correction;
        const float hipsOffsetRate =
            VSize(VSub(VScale(check.attached.hipsPosition, correction),
                       rest.hipsPosition)) /
            rest.boneSpread;
        // 正常な姿勢変化（しゃがむ・倒れる・跳ぶ・突進）では
        // 広がりは半分〜1.5倍程度、腰の移動も身長未満に収まる。
        return check.attached.boneSpread > 0.0f &&
               std::isfinite(spreadRatio) && spreadRatio >= 0.2f &&
               spreadRatio <= 5.0f && std::isfinite(frameScaleRatio) &&
               frameScaleRatio >= 0.2f && frameScaleRatio <= 5.0f &&
               std::isfinite(hipsOffsetRate) && hipsOffsetRate <= 1.5f;
    };
    // 開始時刻の姿勢が静止ポーズとほぼ同一（バインドポーズから
    // 始まるクリップ）で、中間時刻だけ骨が拡大するクリップがある。
    // その場合、開始側は補正なしで正常・中間側は補正ありで正常と
    // なり、両時刻に同じ補正を要求するとどちらでも異常判定して
    // アタッチ自体を止めてしまう。静止ポーズと同一の時刻は補正
    // 要否の判定から外し、実際に姿勢が付いた時刻で決める。
    const auto isIdentityCheck = [&rest](const CheckMeasurement& check) {
        const float hipsOffsetRate =
            VSize(VSub(check.attached.hipsPosition, rest.hipsPosition)) /
            rest.boneSpread;
        return check.rawSpreadRatio >= 0.8f &&
               check.rawSpreadRatio <= 1.25f &&
               check.rawFrameScaleRatio >= 0.8f &&
               check.rawFrameScaleRatio <= 1.25f &&
               std::isfinite(hipsOffsetRate) && hipsOffsetRate <= 0.05f;
    };
    const auto evaluateChecks =
        [&](const std::vector<CheckMeasurement>& cs,
            float& chosenCorrectionOut) {
            bool hasIdentityCheck = false;
            bool hasNonIdentityCheck = false;
            for (const CheckMeasurement& check : cs) {
                if (isIdentityCheck(check)) {
                    hasIdentityCheck = true;
                } else {
                    hasNonIdentityCheck = true;
                }
            }
            const auto isDecisiveValidWith = [&](float correction) {
                for (const CheckMeasurement& check : cs) {
                    if (hasIdentityCheck && hasNonIdentityCheck &&
                        isIdentityCheck(check)) {
                        continue;
                    }
                    if (!isValidWith(check, correction)) {
                        return false;
                    }
                }
                return true;
            };
            chosenCorrectionOut = skeletonCorrection;
            if (isDecisiveValidWith(skeletonCorrection)) {
                return true;
            }
            if (isDecisiveValidWith(1.0f)) {
                // 装着しても拡大していないクリップ。単位補正は不要で
                // あり、掛けると極小化して見えなくなるため外す。
                chosenCorrectionOut = 1.0f;
                return true;
            }
            return false;
        };

    float chosenCorrection = skeletonCorrection;
    bool isValid = evaluateChecks(checks, chosenCorrection);

    // 名前照合アタッチでどの時刻も姿勢が変化しない場合は、フレーム
    // 名が本体と合っておらず骨が駆動されていない可能性が高い
    // （接頭辞違い等。名前の部分一致検索では合って見える）。
    // フレーム番号順アタッチで姿勢が付き、正常範囲に収まる場合だけ
    // そちらへ切り替える。近接・射撃のように名前照合で動いている
    // クリップはこの経路に入らないため、大きさも動きも変わらない。
    constexpr float kStaticPoseChangeRate = 0.002f;
    constexpr float kStaticArmAngleDegrees = 2.0f;
    const bool isArmStatic =
        match.armAngleChangeDegrees <= kStaticArmAngleDegrees;
    if (nameCheck &&
        (match.poseChangeRate <= kStaticPoseChangeRate || isArmStatic)) {
        float retryTotalTime = 0.0f;
        bool retryAttachFailed = false;
        std::vector<CheckMeasurement> retryChecks =
            measureChecks(false, retryTotalTime, retryAttachFailed);
        if (!retryChecks.empty()) {
            float retryPoseChangeRate = 0.0f;
            float retryArmAngleDegrees = 0.0f;
            for (const CheckMeasurement& check : retryChecks) {
                retryPoseChangeRate =
                    std::max(retryPoseChangeRate, check.poseChangeRate);
                retryArmAngleDegrees = std::max(
                    retryArmAngleDegrees, check.armAngleChangeDegrees);
            }
            float retryCorrection = skeletonCorrection;
            const bool isRetryValid =
                evaluateChecks(retryChecks, retryCorrection);
            // 番号順で腕まで動く場合、または名前照合では全く
            // 動かず番号順で体が動く場合に切り替える。体だけ
            // 動いて腕が止まる場合は、後段の腕直接駆動で補う。
            const bool isRetryBetter =
                retryArmAngleDegrees > kStaticArmAngleDegrees ||
                match.poseChangeRate <= kStaticPoseChangeRate;
            if (retryPoseChangeRate > 0.01f && isRetryValid &&
                isRetryBetter) {
                checks = retryChecks;
                chosenCorrection = retryCorrection;
                isValid = true;
                match.attachWithNameCheck = false;
                if (retryTotalTime > 0.0f) {
                    match.animationTotalTime = retryTotalTime;
                }
                applyChecks(checks);
            }
        }
    }
    // それでも姿勢が変化しないクリップは、無効化して静止ポーズへ
    // 倒すのではなく、その事実を記録して従来どおり使う。クリップ
    // 自体が静止している場合は、取り込み直しが必要になる。
    match.isPoseStatic = match.poseChangeRate <= kStaticPoseChangeRate;
    // 体は動くのに腕だけTポーズのままのクリップは、対応表で
    // 腕フレームを直接駆動する。対応が付いた腕フレームが
    // 両腕分（上腕・前腕で4つ以上）ある場合だけ有効にする。
    match.needsArmDrive =
        isValid && !match.isPoseStatic &&
        match.armAngleChangeDegrees <= kStaticArmAngleDegrees &&
        match.armFrameMappings.size() >= 4;

    match.animationScaleCorrection = chosenCorrection;
    const CheckMeasurement& front = checks.front();
    match.boneSpreadRatio = front.rawSpreadRatio * chosenCorrection;
    match.frameScaleRatio = front.rawFrameScaleRatio * chosenCorrection;
    match.hipsOffsetRate =
        VSize(VSub(VScale(front.attached.hipsPosition, chosenCorrection),
                   rest.hipsPosition)) /
        rest.boneSpread;
    match.isPoseValid = isValid;
    if (!isValid) {
        match.isUsable = false;
    } else if (!wasUsable &&
               match.poseChangeRate > kStaticPoseChangeRate) {
        // 表記違いで完全一致が低くても、実測で姿勢が付いて
        // 正常範囲に収まったクリップは使える。
        match.isUsable = true;
    }
    return isValid && match.isUsable;
}


void ApplyArmFrameDrive(int baseModelHandle, int animationModelHandle,
                        const AnimationBoneMatch& match,
                        float animationTime, float blendRate)
{
    if (baseModelHandle == -1 || animationModelHandle == -1 ||
        match.armFrameMappings.empty()) {
        return;
    }
    // アニメーション側モデルに自身のモーションを付けて、その
    // 時刻の腕行列を読む。共有ハンドルだが、読んだ直後に外す
    // ため他の敵の再生には残らない。
    const int attachedIndex = MV1AttachAnim(
        animationModelHandle, 0, animationModelHandle, FALSE);
    if (attachedIndex == -1) {
        return;
    }
    MV1SetAttachAnimTime(animationModelHandle, attachedIndex,
                         animationTime);
    MV1SetAttachAnimBlendRate(animationModelHandle, attachedIndex, 1.0f);
    const float rate = std::isfinite(blendRate)
                           ? std::clamp(blendRate, 0.0f, 1.0f)
                           : 1.0f;
    for (const ArmFrameMapping& mapping : match.armFrameMappings) {
        const MATRIX animationLocal = MV1GetFrameLocalMatrix(
            animationModelHandle, mapping.animationFrameIndex);
        const MATRIX currentLocal = MV1GetFrameLocalMatrix(
            baseModelHandle, mapping.baseFrameIndex);
        MATRIX target = mapping.baseRestLocalMatrix;
        // 回転はアニメーション側、平行移動と基底の長さは本体側を
        // 保つ。単位違い（cmとm等）で腕の付け根が飛ばない。
        for (int row = 0; row < 3; ++row) {
            const VECTOR animationAxis = VGet(animationLocal.m[row][0],
                                              animationLocal.m[row][1],
                                              animationLocal.m[row][2]);
            const float animationLength = VSize(animationAxis);
            const VECTOR restAxis =
                VGet(mapping.baseRestLocalMatrix.m[row][0],
                     mapping.baseRestLocalMatrix.m[row][1],
                     mapping.baseRestLocalMatrix.m[row][2]);
            const float restLength = VSize(restAxis);
            if (animationLength < 0.0001f || restLength < 0.0001f ||
                !std::isfinite(animationLength) ||
                !std::isfinite(restLength)) {
                continue;
            }
            const VECTOR targetAxis =
                VScale(animationAxis, restLength / animationLength);
            const VECTOR currentAxis = VGet(currentLocal.m[row][0],
                                            currentLocal.m[row][1],
                                            currentLocal.m[row][2]);
            const VECTOR blendedAxis = VAdd(
                VScale(currentAxis, 1.0f - rate), VScale(targetAxis, rate));
            target.m[row][0] = blendedAxis.x;
            target.m[row][1] = blendedAxis.y;
            target.m[row][2] = blendedAxis.z;
        }
        MV1SetFrameUserLocalMatrix(baseModelHandle,
                                   mapping.baseFrameIndex, target);
    }
    MV1DetachAnim(animationModelHandle, attachedIndex);
}

void ResetArmFrameDrive(int baseModelHandle,
                        const AnimationBoneMatch& match)
{
    if (baseModelHandle == -1) {
        return;
    }
    for (const ArmFrameMapping& mapping : match.armFrameMappings) {
        MV1ResetFrameUserLocalMatrix(baseModelHandle,
                                     mapping.baseFrameIndex);
    }
}

float SanitizeAnimationScaleCorrection(float correction)
{
    if (!std::isfinite(correction) || correction <= 0.0f) {
        return 1.0f;
    }
    return std::clamp(correction, 0.001f, 1000.0f);
}

float BlendAnimationScaleCorrection(float previousCorrection,
                                    float currentCorrection,
                                    float easedBlendRate)
{
    // 異常値は下限へ丸めず補正なしとして扱う。下限0.001へ丸めると
    // 逆数が1000になり、遷移中だけモデルが極小化して見えなくなる。
    const float previous =
        SanitizeAnimationScaleCorrection(previousCorrection);
    const float current =
        SanitizeAnimationScaleCorrection(currentCorrection);
    const float rate = std::isfinite(easedBlendRate)
                           ? std::clamp(easedBlendRate, 0.0f, 1.0f)
                           : 1.0f;
    // 骨の平行移動は線形に混ざるため、スケルトンの大きさは
    // 「本体に対する比」＝補正の逆数を線形に混ぜたものになる。
    // その逆数を描画倍率へ掛ければ、遷移中も大きさが一定になる。
    const float blendedSkeletonRate =
        (1.0f - rate) / previous + rate / current;
    if (!std::isfinite(blendedSkeletonRate) ||
        blendedSkeletonRate <= 0.0f) {
        return current;
    }
    return SanitizeAnimationScaleCorrection(1.0f / blendedSkeletonRate);
}

namespace {

/// @brief 腰のずれを、単位違いを打ち消した形でも求める。
/// @details modelScaleは描画倍率（設定Scale×単位補正）。腰の
///          ローカル位置がアニメーション側の単位（cm等）のまま
///          返るモデルでは、そのまま本体の静止位置と比べると
///          ずれが巨大になり、補正でモデルが地下へ沈んで見え
///          なくなる。逆に親フレームのスケールで吸収されている
///          モデルでは、単位補正を掛けるとずれが巨大になる。
///          どちらの取り方かはモデル次第のため、両方求めて
///          補正量の小さい方を採用する。
/// @param deviation 本体静止位置からのずれ（未変換）。
/// @param normalizedDeviation 単位補正を掛けて本体単位へ直したずれ。
/// @param hipsHeightRatio 未変換側の腰高さ比。
/// @param normalizedHipsHeightRatio 変換側の腰高さ比。
/// @param modelScale 描画倍率（設定Scale×単位補正）。
/// @param correction 単位補正倍率。
/// @param makeLocal ずれと腰高さ比から補正量（倍率適用前）を作る。
template <typename MakeLocal>
VECTOR ChooseSmallerCorrection(const VECTOR& deviation,
                               const VECTOR& normalizedDeviation,
                               float hipsHeightRatio,
                               float normalizedHipsHeightRatio,
                               float modelScale, float correction,
                               MakeLocal makeLocal)
{
    VECTOR result = VScale(makeLocal(deviation, hipsHeightRatio),
                           modelScale);
    if (correction > 0.0f && std::abs(correction - 1.0f) > 0.001f) {
        // 本体単位へ直したずれには、設定Scaleだけを掛ける。
        const VECTOR normalized = VScale(
            makeLocal(normalizedDeviation, normalizedHipsHeightRatio),
            modelScale / correction);
        if (std::isfinite(normalized.x) && std::isfinite(normalized.y) &&
            std::isfinite(normalized.z) &&
            VSize(normalized) < VSize(result)) {
            result = normalized;
        }
    }
    return result;
}

/// @brief 現在の腰位置から、未変換と単位変換済みのずれを求める。
void HipsDeviations(const VECTOR& currentPosition,
                    const AnimationBoneMatch& match, VECTOR& deviation,
                    VECTOR& normalizedDeviation,
                    float& normalizedHipsHeightRatio)
{
    deviation = VSub(currentPosition, match.baseHipsRestPosition);
    const float correction = match.animationScaleCorrection;
    normalizedDeviation =
        VSub(VScale(currentPosition, correction),
             match.baseHipsRestPosition);
    const float normalizedAnimationHipsY =
        match.animationHipsRestPosition.y * correction;
    normalizedHipsHeightRatio =
        std::abs(normalizedAnimationHipsY) > 0.01f &&
                std::abs(match.baseHipsRestPosition.y) > 0.01f
            ? std::clamp(match.baseHipsRestPosition.y /
                             normalizedAnimationHipsY,
                         0.001f, 1000.0f)
            : 1.0f;
}

} // namespace

VECTOR CalculateRootMotionRawDeviation(int baseModelHandle,
                                       const AnimationBoneMatch& match,
                                       float modelScale,
                                       float modelYawRadians,
                                       float modelPitchRadians,
                                       float modelRollRadians)
{
    if (baseModelHandle == -1 || match.baseHipsFrameIndex == -1 ||
        modelScale <= 0.0f) {
        return VGet(0.0f, 0.0f, 0.0f);
    }
    const VECTOR currentPosition =
        FrameLocalPosition(baseModelHandle, match.baseHipsFrameIndex);
    VECTOR deviation;
    VECTOR normalizedDeviation;
    float normalizedHipsHeightRatio = 1.0f;
    HipsDeviations(currentPosition, match, deviation, normalizedDeviation,
                   normalizedHipsHeightRatio);
    VECTOR rawLocal = ChooseSmallerCorrection(
        deviation, normalizedDeviation, match.hipsHeightRatio,
        normalizedHipsHeightRatio, modelScale,
        match.animationScaleCorrection,
        [](const VECTOR& value, float hipsHeightRatio) {
            return VGet(value.x, value.y * hipsHeightRatio, value.z);
        });
    // 横倒し補正でモデル空間の軸が入れ替わるため、ヨーの前に回す。
    rawLocal = ModelBounds::RotateCorrectionPoint(
        rawLocal, modelPitchRadians, modelRollRadians);
    const float cosine = std::cos(modelYawRadians);
    const float sine = std::sin(modelYawRadians);
    return VGet(ClampCorrection(rawLocal.x * cosine +
                                rawLocal.z * sine),
                ClampCorrection(rawLocal.y),
                ClampCorrection(-rawLocal.x * sine +
                                rawLocal.z * cosine));
}

VECTOR CalculateRootMotionCorrection(int baseModelHandle,
                                     const AnimationBoneMatch& match,
                                     float modelScale,
                                     float modelYawRadians,
                                     bool isVerticalRootMotion,
                                     float modelPitchRadians,
                                     float modelRollRadians)
{
    if (baseModelHandle == -1 || match.baseHipsFrameIndex == -1 ||
        modelScale <= 0.0f) {
        return VGet(0.0f, 0.0f, 0.0f);
    }
    const VECTOR currentPosition =
        FrameLocalPosition(baseModelHandle, match.baseHipsFrameIndex);
    VECTOR deviation;
    VECTOR normalizedDeviation;
    float normalizedHipsHeightRatio = 1.0f;
    HipsDeviations(currentPosition, match, deviation, normalizedDeviation,
                   normalizedHipsHeightRatio);
    // 上下動は腰高さ比で正規化した分だけ残し、残りを打ち消す。
    // 垂直ルートモーション有効時は位置側で動かすため全て打ち消す。
    // 水平移動は描画から全て差し引く（位置側で加算する分と相殺）。
    VECTOR correctionLocal = ChooseSmallerCorrection(
        deviation, normalizedDeviation, match.hipsHeightRatio,
        normalizedHipsHeightRatio, modelScale,
        match.animationScaleCorrection,
        [isVerticalRootMotion](const VECTOR& value,
                               float hipsHeightRatio) {
            return VGet(-value.x,
                        isVerticalRootMotion
                            ? -value.y
                            : value.y * hipsHeightRatio - value.y,
                        -value.z);
        });
    // 横倒し補正でモデル空間の軸が入れ替わるため、ヨーの前に回す。
    correctionLocal = ModelBounds::RotateCorrectionPoint(
        correctionLocal, modelPitchRadians, modelRollRadians);
    // モデルのヨー回転に合わせてワールド座標へ回す。
    const float cosine = std::cos(modelYawRadians);
    const float sine = std::sin(modelYawRadians);
    // 上下の補正は接地合わせの範囲に留める。単位違いの取り違えで
    // 大きな値になっても、モデルが地下へ沈んで見えなくならない。
    const float correctionY =
        std::isfinite(correctionLocal.y)
            ? std::clamp(correctionLocal.y, -0.6f, 0.6f)
            : 0.0f;
    return VGet(ClampCorrection(correctionLocal.x * cosine +
                                correctionLocal.z * sine),
                correctionY,
                ClampCorrection(-correctionLocal.x * sine +
                                correctionLocal.z * cosine));
}

VECTOR SmoothRootMotionCorrection(const VECTOR& current,
                                  const VECTOR& target,
                                  float deltaTime)
{
    // 1フレームで飛ばないよう指数追従にし、小さな揺れは切り捨てる。
    const float rate = std::clamp(deltaTime * 12.0f, 0.0f, 1.0f);
    VECTOR result = VAdd(current, VScale(VSub(target, current), rate));
    const auto applyDeadband = [](float value, float targetValue) {
        return std::abs(value - targetValue) < 0.0005f ? targetValue : value;
    };
    result.x = applyDeadband(result.x, target.x);
    result.y = applyDeadband(result.y, target.y);
    result.z = applyDeadband(result.z, target.z);
    return result;
}

void RootMotionTracker::Reset()
{
    hasPrevious_ = false;
    previousRaw_ = VGet(0.0f, 0.0f, 0.0f);
    loopStartRaw_ = VGet(0.0f, 0.0f, 0.0f);
    lastRawDelta_ = VGet(0.0f, 0.0f, 0.0f);
    previousClipTimeSeconds_ = 0.0f;
    lastDelta_ = VGet(0.0f, 0.0f, 0.0f);
    totalDelta_ = VGet(0.0f, 0.0f, 0.0f);
    isEnabled_ = false;
}

VECTOR RootMotionTracker::Update(const VECTOR& rawDeviation,
                                 float clipTimeSeconds, bool isLooping,
                                 float blendRate, bool isEnabled,
                                 bool isVerticalEnabled, float scale)
{
    lastDelta_ = VGet(0.0f, 0.0f, 0.0f);
    isEnabled_ = isEnabled;
    const bool isFirstFrame = !hasPrevious_;
    const bool isBlending = blendRate < 0.999f;
    if (isFirstFrame || !isEnabled || isBlending) {
        // 無効・ブレンド中は基準だけ追従させる。途中で有効化したり
        // 遷移が終わったりした瞬間に、溜まった分が飛ばない。
        // ブレンド中の腰位置は2クリップの混ざり物であり、その差分を
        // 位置へ入れると遷移のたびに前後へずれるため使わない。
        if (isFirstFrame ||
            (isLooping && clipTimeSeconds < previousClipTimeSeconds_)) {
            loopStartRaw_ = rawDeviation;
        }
        previousRaw_ = rawDeviation;
        previousClipTimeSeconds_ = clipTimeSeconds;
        lastRawDelta_ = VGet(0.0f, 0.0f, 0.0f);
        hasPrevious_ = true;
        return lastDelta_;
    }

    VECTOR delta = VSub(rawDeviation, previousRaw_);
    const bool isLoopWrap =
        isLooping && clipTimeSeconds < previousClipTimeSeconds_ - 0.0001f;
    if (isLoopWrap) {
        // 巻き戻しで開始位置へ戻る跳びは移動ではない。前フレームから
        // ループ末尾までの分を直近の差分で推定し、開始位置から
        // 今フレームまでの分と合わせて数える。
        delta = VAdd(lastRawDelta_, VSub(rawDeviation, loopStartRaw_));
    }
    lastRawDelta_ = isLoopWrap ? lastRawDelta_ : delta;
    previousRaw_ = rawDeviation;
    previousClipTimeSeconds_ = clipTimeSeconds;

    // 単位違いやモデル差し替え等で差分が異常に大きい場合は、
    // 飛ばさずに基準を取り直す。
    constexpr float kMaxDeltaPerFrame = 1.5f;
    if (!std::isfinite(delta.x) || !std::isfinite(delta.y) ||
        !std::isfinite(delta.z) ||
        std::abs(delta.x) > kMaxDeltaPerFrame ||
        std::abs(delta.y) > kMaxDeltaPerFrame ||
        std::abs(delta.z) > kMaxDeltaPerFrame) {
        return lastDelta_;
    }
    if (!isVerticalEnabled) {
        delta.y = 0.0f;
    }
    delta = VScale(delta, std::clamp(scale, 0.0f, 5.0f));
    lastDelta_ = delta;
    totalDelta_ = VAdd(totalDelta_, delta);
    return delta;
}
