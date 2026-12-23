/// @file TuningConfig.cpp
/// @brief 設定JSONの最小パーサーと、壊れた設定へのフォールバック。

#include "TuningConfig.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <map>
#include <sstream>
#include <utility>
#include <vector>

#ifdef _WIN32
#include <Windows.h>
#endif

#include "DebugLog.h"

namespace {

/// @brief JSONの値。必要な型だけを保持する小さな木構造。
struct JsonValue {
    enum class Type {
        Null,
        Boolean,
        Number,
        String,
        Array,
        Object,
    };

    Type type = Type::Null;
    bool boolean = false;
    double number = 0.0;
    std::string string;
    std::vector<JsonValue> array;
    std::map<std::string, JsonValue> object;
};

/// @brief JSONテキストを再帰下降で読む。失敗時はfalseを返す。
class JsonParser {
public:
    explicit JsonParser(const std::string& text) : text_(text) {}

    bool Parse(JsonValue& value)
    {
        SkipWhitespace();
        if (!ParseValue(value, 0)) {
            return false;
        }
        SkipWhitespace();
        return position_ == text_.size();
    }

private:
    static constexpr int kMaximumDepth = 32;

    void SkipWhitespace()
    {
        while (position_ < text_.size() &&
               std::isspace(static_cast<unsigned char>(text_[position_])) != 0) {
            ++position_;
        }
    }

    bool Consume(char expected)
    {
        SkipWhitespace();
        if (position_ < text_.size() && text_[position_] == expected) {
            ++position_;
            return true;
        }
        return false;
    }

    bool ConsumeLiteral(const char* literal)
    {
        const size_t length = std::char_traits<char>::length(literal);
        if (text_.compare(position_, length, literal) != 0) {
            return false;
        }
        position_ += length;
        return true;
    }

    bool ParseValue(JsonValue& value, int depth)
    {
        if (depth > kMaximumDepth) {
            return false;
        }
        SkipWhitespace();
        if (position_ >= text_.size()) {
            return false;
        }
        const char first = text_[position_];
        if (first == '{') {
            return ParseObject(value, depth);
        }
        if (first == '[') {
            return ParseArray(value, depth);
        }
        if (first == '"') {
            value.type = JsonValue::Type::String;
            return ParseString(value.string);
        }
        if (ConsumeLiteral("true")) {
            value.type = JsonValue::Type::Boolean;
            value.boolean = true;
            return true;
        }
        if (ConsumeLiteral("false")) {
            value.type = JsonValue::Type::Boolean;
            value.boolean = false;
            return true;
        }
        if (ConsumeLiteral("null")) {
            value.type = JsonValue::Type::Null;
            return true;
        }
        return ParseNumber(value);
    }

    bool ParseObject(JsonValue& value, int depth)
    {
        value.type = JsonValue::Type::Object;
        ++position_; // '{'
        SkipWhitespace();
        if (Consume('}')) {
            return true;
        }
        while (true) {
            SkipWhitespace();
            std::string key;
            if (!ParseString(key) || !Consume(':')) {
                return false;
            }
            JsonValue child;
            if (!ParseValue(child, depth + 1)) {
                return false;
            }
            value.object[std::move(key)] = std::move(child);
            if (Consume('}')) {
                return true;
            }
            if (!Consume(',')) {
                return false;
            }
        }
    }

    bool ParseArray(JsonValue& value, int depth)
    {
        value.type = JsonValue::Type::Array;
        ++position_; // '['
        SkipWhitespace();
        if (Consume(']')) {
            return true;
        }
        while (true) {
            JsonValue child;
            if (!ParseValue(child, depth + 1)) {
                return false;
            }
            value.array.push_back(std::move(child));
            if (Consume(']')) {
                return true;
            }
            if (!Consume(',')) {
                return false;
            }
        }
    }

    static void AppendUtf8(std::string& output, unsigned int codePoint)
    {
        if (codePoint <= 0x7F) {
            output.push_back(static_cast<char>(codePoint));
        } else if (codePoint <= 0x7FF) {
            output.push_back(static_cast<char>(0xC0 | (codePoint >> 6)));
            output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else if (codePoint <= 0xFFFF) {
            output.push_back(static_cast<char>(0xE0 | (codePoint >> 12)));
            output.push_back(
                static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        } else {
            output.push_back(static_cast<char>(0xF0 | (codePoint >> 18)));
            output.push_back(
                static_cast<char>(0x80 | ((codePoint >> 12) & 0x3F)));
            output.push_back(
                static_cast<char>(0x80 | ((codePoint >> 6) & 0x3F)));
            output.push_back(static_cast<char>(0x80 | (codePoint & 0x3F)));
        }
    }

    bool ParseHex4(unsigned int& value)
    {
        if (position_ + 4 > text_.size()) {
            return false;
        }
        value = 0;
        for (int i = 0; i < 4; ++i) {
            const char c = text_[position_++];
            value <<= 4;
            if (c >= '0' && c <= '9') {
                value |= static_cast<unsigned int>(c - '0');
            } else if (c >= 'a' && c <= 'f') {
                value |= static_cast<unsigned int>(c - 'a' + 10);
            } else if (c >= 'A' && c <= 'F') {
                value |= static_cast<unsigned int>(c - 'A' + 10);
            } else {
                return false;
            }
        }
        return true;
    }

    bool ParseString(std::string& output)
    {
        SkipWhitespace();
        if (position_ >= text_.size() || text_[position_] != '"') {
            return false;
        }
        ++position_;
        output.clear();
        while (position_ < text_.size()) {
            const char c = text_[position_++];
            if (c == '"') {
                return true;
            }
            if (static_cast<unsigned char>(c) < 0x20) {
                return false;
            }
            if (c != '\\') {
                output.push_back(c);
                continue;
            }
            if (position_ >= text_.size()) {
                return false;
            }
            const char escaped = text_[position_++];
            switch (escaped) {
            case '"': output.push_back('"'); break;
            case '\\': output.push_back('\\'); break;
            case '/': output.push_back('/'); break;
            case 'b': output.push_back('\b'); break;
            case 'f': output.push_back('\f'); break;
            case 'n': output.push_back('\n'); break;
            case 'r': output.push_back('\r'); break;
            case 't': output.push_back('\t'); break;
            case 'u': {
                unsigned int codePoint = 0;
                if (!ParseHex4(codePoint)) {
                    return false;
                }
                // サロゲートペアは1つの文字へ戻す。単独の場合は置換文字にする。
                if (codePoint >= 0xD800 && codePoint <= 0xDBFF) {
                    const size_t savedPosition = position_;
                    unsigned int low = 0;
                    if (position_ + 1 < text_.size() &&
                        text_[position_] == '\\' && text_[position_ + 1] == 'u') {
                        position_ += 2;
                        if (ParseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                            codePoint = 0x10000 +
                                        ((codePoint - 0xD800) << 10) +
                                        (low - 0xDC00);
                        } else {
                            position_ = savedPosition;
                            codePoint = 0xFFFD;
                        }
                    } else {
                        codePoint = 0xFFFD;
                    }
                } else if (codePoint >= 0xDC00 && codePoint <= 0xDFFF) {
                    codePoint = 0xFFFD;
                }
                AppendUtf8(output, codePoint);
                break;
            }
            default:
                return false;
            }
        }
        return false;
    }

    bool ParseNumber(JsonValue& value)
    {
        const size_t start = position_;
        if (position_ < text_.size() && text_[position_] == '-') {
            ++position_;
        }
        if (position_ >= text_.size() ||
            std::isdigit(static_cast<unsigned char>(text_[position_])) == 0) {
            return false;
        }
        if (text_[position_] == '0') {
            ++position_;
        } else {
            while (position_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[position_])) != 0) {
                ++position_;
            }
        }
        if (position_ < text_.size() && text_[position_] == '.') {
            ++position_;
            if (position_ >= text_.size() ||
                std::isdigit(static_cast<unsigned char>(text_[position_])) == 0) {
                return false;
            }
            while (position_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[position_])) != 0) {
                ++position_;
            }
        }
        if (position_ < text_.size() &&
            (text_[position_] == 'e' || text_[position_] == 'E')) {
            ++position_;
            if (position_ < text_.size() &&
                (text_[position_] == '+' || text_[position_] == '-')) {
                ++position_;
            }
            if (position_ >= text_.size() ||
                std::isdigit(static_cast<unsigned char>(text_[position_])) == 0) {
                return false;
            }
            while (position_ < text_.size() &&
                   std::isdigit(static_cast<unsigned char>(text_[position_])) != 0) {
                ++position_;
            }
        }
        const std::string token = text_.substr(start, position_ - start);
        char* end = nullptr;
        const double number = std::strtod(token.c_str(), &end);
        if (end == token.c_str() || *end != '\0' || !std::isfinite(number)) {
            return false;
        }
        value.type = JsonValue::Type::Number;
        value.number = number;
        return true;
    }

    const std::string& text_;
    size_t position_ = 0;
};

const JsonValue* FindChild(const JsonValue* parent, const char* key)
{
    if (parent == nullptr || parent->type != JsonValue::Type::Object) {
        return nullptr;
    }
    const auto iterator = parent->object.find(key);
    return iterator == parent->object.end() ? nullptr : &iterator->second;
}

float ReadNumber(const JsonValue* parent, const char* key, float fallback,
                 float minimum, float maximum)
{
    const JsonValue* child = FindChild(parent, key);
    if (child == nullptr || child->type != JsonValue::Type::Number ||
        !std::isfinite(child->number)) {
        return fallback;
    }
    return std::clamp(static_cast<float>(child->number), minimum, maximum);
}

std::string ReadString(const JsonValue* parent, const char* key,
                       const std::string& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    if (child == nullptr || child->type != JsonValue::Type::String) {
        return fallback;
    }
    return child->string;
}

std::vector<std::string> ReadStringArray(const JsonValue* parent,
                                         const char* key)
{
    std::vector<std::string> result;
    const JsonValue* child = FindChild(parent, key);
    if (child == nullptr || child->type != JsonValue::Type::Array) {
        return result;
    }
    for (const JsonValue& item : child->array) {
        if (item.type == JsonValue::Type::String && !item.string.empty()) {
            result.push_back(item.string);
        }
    }
    return result;
}

bool ReadBool(const JsonValue* parent, const char* key, bool fallback)
{
    const JsonValue* child = FindChild(parent, key);
    return child != nullptr && child->type == JsonValue::Type::Boolean
               ? child->boolean
               : fallback;
}

VoiceLineTuning ReadVoiceLine(const JsonValue* parent, const char* key,
                              const VoiceLineTuning& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    VoiceLineTuning result = fallback;
    result.enabled = ReadBool(child, "enabled", fallback.enabled);
    result.path = ReadString(child, "path", fallback.path);
    result.volume = ReadNumber(child, "volume", fallback.volume, 0.0f, 2.0f);
    return result;
}

TuningVector3 ReadVector(const JsonValue* parent, const char* key,
                         const TuningVector3& fallback, float limit)
{
    const JsonValue* child = FindChild(parent, key);
    TuningVector3 result = fallback;
    result.x = ReadNumber(child, "x", fallback.x, -limit, limit);
    result.y = ReadNumber(child, "y", fallback.y, -limit, limit);
    result.z = ReadNumber(child, "z", fallback.z, -limit, limit);
    return result;
}

AnimationTuning ReadAnimation(const JsonValue* parent, const char* key,
                              const AnimationTuning& fallback,
                              float minimumDuration)
{
    const JsonValue* child = FindChild(parent, key);
    AnimationTuning result = fallback;
    result.path = ReadString(child, "path", fallback.path);
    result.durationSeconds = ReadNumber(child, "durationSeconds",
                                        fallback.durationSeconds,
                                        minimumDuration, 30.0f);
    result.sourcePath =
        ReadString(child, "sourcePath", fallback.sourcePath);
    return result;
}

SpringBonesTuning ReadSpringBones(const JsonValue* parent);
TuningColor ReadColor(const JsonValue* parent, const char* key,
                      const TuningColor& fallback);

EnemyTypeTuning ReadEnemyType(const JsonValue* parent, const char* key,
                              const EnemyTypeTuning& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    EnemyTypeTuning result = fallback;
    // 単位の大きいモデルでも小さくできるよう、下限はエディタと揃える。
    result.scale = ReadNumber(child, "scale", fallback.scale, 0.00001f, 2.0f);
    result.offset = ReadVector(child, "offset", fallback.offset, 10.0f);
    result.hitPoints =
        ReadNumber(child, "hitPoints", fallback.hitPoints, 1.0f, 100000.0f);
    result.moveSpeed =
        ReadNumber(child, "moveSpeed", fallback.moveSpeed, 0.0f, 50.0f);
    result.attackDamage = ReadNumber(child, "attackDamage",
                                     fallback.attackDamage, 0.0f, 10000.0f);
    result.attackCooldownSeconds = ReadNumber(
        child, "attackCooldownSeconds", fallback.attackCooldownSeconds,
        0.05f, 30.0f);
    result.capsuleRadius = ReadNumber(
        child, "capsuleRadius", fallback.capsuleRadius, 0.05f, 3.0f);
    result.capsuleHeight = ReadNumber(
        child, "capsuleHeight", fallback.capsuleHeight, 0.1f, 6.0f);
    // 高さが直径より小さいとカプセルが球より潰れるため下限をそろえる。
    result.capsuleHeight =
        std::max(result.capsuleHeight, result.capsuleRadius * 2.0f);
    result.moveRadius = ReadNumber(child, "moveRadius",
                                   fallback.moveRadius, 0.0f, 1.5f);
    if (FindChild(child, "capsuleAutoFit") != nullptr) {
        result.capsuleAutoFit =
            ReadBool(child, "capsuleAutoFit", fallback.capsuleAutoFit);
    } else {
        // 旧設定には自動決定の項目が無い。手で変えた半径・高さは
        // 手動指定として尊重し、既定値のままなら自動決定へ移す。
        result.capsuleAutoFit =
            std::abs(result.capsuleRadius - fallback.capsuleRadius) < 0.001f &&
            std::abs(result.capsuleHeight - fallback.capsuleHeight) < 0.001f;
    }
    // 種類別モデルとアニメーション。旧設定には無いため空欄のままとなり、
    // 敵共通モデル・共通アニメーションへフォールバックする。
    result.modelPath = ReadString(child, "modelPath", fallback.modelPath);
    result.modelSourcePath =
        ReadString(child, "modelSourcePath", fallback.modelSourcePath);
    result.texturePaths = ReadStringArray(child, "texturePaths");
    result.yawOffsetDegrees = ReadNumber(
        child, "yawOffsetDegrees", fallback.yawOffsetDegrees,
        -360.0f, 360.0f);
    result.pitchOffsetDegrees = ReadNumber(
        child, "pitchOffsetDegrees", fallback.pitchOffsetDegrees,
        -180.0f, 180.0f);
    result.rollOffsetDegrees = ReadNumber(
        child, "rollOffsetDegrees", fallback.rollOffsetDegrees,
        -180.0f, 180.0f);
    result.modelBrightness = ReadNumber(
        child, "modelBrightness", fallback.modelBrightness, 0.05f, 2.0f);
    result.deathGroundOffset = ReadNumber(
        child, "deathGroundOffset", fallback.deathGroundOffset, -2.0f, 2.0f);
    result.downGroundOffset = ReadNumber(
        child, "downGroundOffset", fallback.downGroundOffset, -2.0f, 2.0f);
    result.attackHitTimingRate = ReadNumber(
        child, "attackHitTimingRate", fallback.attackHitTimingRate,
        0.05f, 0.95f);
    result.attackHalfAngleDegrees = ReadNumber(
        child, "attackHalfAngleDegrees", fallback.attackHalfAngleDegrees,
        0.0f, 180.0f);
    result.turnSpeed = ReadNumber(child, "turnSpeed", fallback.turnSpeed,
                                  0.0f, 16.0f);
    result.attackTrailEnabled = ReadBool(
        child, "attackTrailEnabled", fallback.attackTrailEnabled);
    result.attackTrailHasWeapon = ReadBool(
        child, "attackTrailHasWeapon", fallback.attackTrailHasWeapon);
    result.attackTrailHand = ReadString(
        child, "attackTrailHand", fallback.attackTrailHand);
    if (result.attackTrailHand != "right" &&
        result.attackTrailHand != "left" &&
        result.attackTrailHand != "autoFoot" &&
        result.attackTrailHand != "rightFoot" &&
        result.attackTrailHand != "leftFoot") {
        // 未知の値は自動（右手優先）へ戻す。
        result.attackTrailHand = "auto";
    }
    result.attackTrailReachMeters = ReadNumber(
        child, "attackTrailReachMeters",
        fallback.attackTrailReachMeters, 0.05f, 3.0f);
    result.attackTrailWidthScale = ReadNumber(
        child, "attackTrailWidthScale", fallback.attackTrailWidthScale,
        0.1f, 3.0f);
    result.attackTrailLifetimeSeconds = ReadNumber(
        child, "attackTrailLifetimeSeconds",
        fallback.attackTrailLifetimeSeconds, 0.05f, 1.0f);
    result.attackTrailOpacity = ReadNumber(
        child, "attackTrailOpacity", fallback.attackTrailOpacity, 0.0f,
        1.5f);
    result.attackTrailColor = ReadColor(
        child, "attackTrailColor", fallback.attackTrailColor);
    result.shieldOpacity = ReadNumber(
        child, "shieldOpacity", fallback.shieldOpacity, 0.0f, 1.0f);
    result.shieldColor = ReadColor(
        child, "shieldColor", fallback.shieldColor);
    result.shieldColor2 = ReadColor(
        child, "shieldColor2", fallback.shieldColor2);
    result.shieldSizeScale = ReadNumber(
        child, "shieldSizeScale", fallback.shieldSizeScale, 0.2f, 3.0f);
    result.shieldGlowStrength = ReadNumber(
        child, "shieldGlowStrength", fallback.shieldGlowStrength, 0.0f,
        3.0f);
    result.shotOriginUseHand = ReadBool(
        child, "shotOriginUseHand", fallback.shotOriginUseHand);
    result.shotOriginOffset = ReadVector(
        child, "shotOriginOffset", fallback.shotOriginOffset, 3.0f);
    const JsonValue* animations = FindChild(child, "animations");
    result.animations.idle = ReadAnimation(
        animations, "idle", fallback.animations.idle, 0.0f);
    result.animations.move = ReadAnimation(
        animations, "move", fallback.animations.move, 0.0f);
    result.animations.attack = ReadAnimation(
        animations, "attack", fallback.animations.attack, 0.0f);
    result.animations.hit = ReadAnimation(
        animations, "hit", fallback.animations.hit, 0.0f);
    result.animations.down = ReadAnimation(
        animations, "down", fallback.animations.down, 0.0f);
    result.animations.death = ReadAnimation(
        animations, "death", fallback.animations.death, 0.0f);
    result.springBones = ReadSpringBones(child);
    return result;
}

TuningColor ReadColor(const JsonValue* parent, const char* key,
                      const TuningColor& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    TuningColor result = fallback;
    result.red = static_cast<int>(
        ReadNumber(child, "red", static_cast<float>(fallback.red), 0.0f, 255.0f));
    result.green = static_cast<int>(ReadNumber(
        child, "green", static_cast<float>(fallback.green), 0.0f, 255.0f));
    result.blue = static_cast<int>(ReadNumber(
        child, "blue", static_cast<float>(fallback.blue), 0.0f, 255.0f));
    return result;
}

std::vector<ObstacleTuning> ReadObstacles(
    const JsonValue* parent, const char* key,
    const std::vector<ObstacleTuning>& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    if (child == nullptr || child->type != JsonValue::Type::Array) {
        return fallback;
    }
    std::vector<ObstacleTuning> result;
    for (const JsonValue& item : child->array) {
        if (result.size() >= 64 || item.type != JsonValue::Type::Object) {
            continue;
        }
        ObstacleTuning obstacle;
        obstacle.x = ReadNumber(&item, "x", 0.0f, -60.0f, 60.0f);
        obstacle.z = ReadNumber(&item, "z", 0.0f, -60.0f, 60.0f);
        obstacle.halfWidth =
            ReadNumber(&item, "halfWidth", 1.0f, 0.05f, 20.0f);
        obstacle.halfDepth =
            ReadNumber(&item, "halfDepth", 1.0f, 0.05f, 20.0f);
        obstacle.height = ReadNumber(&item, "height", 1.0f, 0.05f, 40.0f);
        result.push_back(obstacle);
    }
    return result;
}

AudioFileTuning ReadAudioFile(const JsonValue* parent, const char* key,
                              const AudioFileTuning& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    AudioFileTuning result = fallback;
    result.path = ReadString(child, "path", fallback.path);
    result.volume = ReadNumber(child, "volume", fallback.volume, 0.0f, 2.0f);
    return result;
}

EffectTuning ReadEffect(const JsonValue* parent, const char* key,
                        const EffectTuning& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    EffectTuning result = fallback;
    result.path = ReadString(child, "path", fallback.path);
    result.scale = ReadNumber(child, "scale", fallback.scale, 0.0001f, 100.0f);
    result.offset = ReadVector(child, "offset", fallback.offset, 20.0f);
    result.rotationDegrees =
        ReadVector(child, "rotationDegrees", fallback.rotationDegrees, 360.0f);
    result.speed = ReadNumber(child, "speed", fallback.speed, 0.01f, 10.0f);
    return result;
}


/// @brief 揺れもの設定を読む。チェーン数・ボーン数・衝突球数に上限を設ける。
SpringBonesTuning ReadSpringBones(const JsonValue* parent)
{
    SpringBonesTuning result;
    const JsonValue* child = FindChild(parent, "springBones");
    if (child == nullptr || child->type != JsonValue::Type::Object) {
        return result;
    }
    result.enabled = ReadBool(child, "enabled", result.enabled);
    result.motionSmoothness = ReadNumber(
        child, "motionSmoothness", result.motionSmoothness, 0.0f, 1.0f);
    result.tipFollow =
        ReadNumber(child, "tipFollow", result.tipFollow, 0.0f, 1.0f);
    result.unitScale =
        ReadNumber(child, "unitScale", result.unitScale, 0.001f, 10000.0f);
    const JsonValue* chains = FindChild(child, "chains");
    if (chains == nullptr || chains->type != JsonValue::Type::Array) {
        return result;
    }
    for (const JsonValue& item : chains->array) {
        if (result.chains.size() >= 64 ||
            item.type != JsonValue::Type::Object) {
            continue;
        }
        SpringBoneChainTuning chain;
        chain.name = ReadString(&item, "name", chain.name);
        const JsonValue* bones = FindChild(&item, "bones");
        if (bones != nullptr && bones->type == JsonValue::Type::Array) {
            for (const JsonValue& bone : bones->array) {
                if (chain.bones.size() >= 32 ||
                    bone.type != JsonValue::Type::String ||
                    bone.string.empty()) {
                    continue;
                }
                chain.bones.push_back(bone.string);
            }
        }
        if (chain.bones.empty()) {
            continue;
        }
        chain.stiffness =
            ReadNumber(&item, "stiffness", chain.stiffness, 0.0f, 10.0f);
        chain.dragPower =
            ReadNumber(&item, "dragPower", chain.dragPower, 0.0f, 0.95f);
        chain.gravityPower = ReadNumber(
            &item, "gravityPower", chain.gravityPower, 0.0f, 10.0f);
        chain.gravityDirection = ReadVector(
            &item, "gravityDirection", chain.gravityDirection, 10.0f);
        chain.hitRadius =
            ReadNumber(&item, "hitRadius", chain.hitRadius, 0.0f, 1.0f);
        chain.angleLimitDegrees = ReadNumber(
            &item, "angleLimitDegrees", chain.angleLimitDegrees, 1.0f, 179.0f);
        const JsonValue* colliders = FindChild(&item, "colliders");
        if (colliders != nullptr &&
            colliders->type == JsonValue::Type::Array) {
            for (const JsonValue& colliderItem : colliders->array) {
                if (chain.colliders.size() >= 16 ||
                    colliderItem.type != JsonValue::Type::Object) {
                    continue;
                }
                SpringBoneColliderTuning collider;
                collider.bone =
                    ReadString(&colliderItem, "bone", collider.bone);
                if (collider.bone.empty()) {
                    continue;
                }
                collider.offset = ReadVector(
                    &colliderItem, "offset", collider.offset, 10.0f);
                collider.radius = ReadNumber(
                    &colliderItem, "radius", collider.radius, 0.001f, 2.0f);
                chain.colliders.push_back(collider);
            }
        }
        result.chains.push_back(chain);
    }
    return result;
}

/// @brief アニメーターのステート1つ分の再生設定を読む。
AnimatorStateTuning ReadAnimatorState(const JsonValue* parent,
                                      const char* key,
                                      const AnimatorStateTuning& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    AnimatorStateTuning result = fallback;
    result.blendSeconds = ReadNumber(
        child, "blendSeconds", fallback.blendSeconds, 0.0f, 2.0f);
    result.playbackSpeed = ReadNumber(
        child, "playbackSpeed", fallback.playbackSpeed, 0.01f, 10.0f);
    result.isLooping = ReadBool(child, "loop", fallback.isLooping);
    result.isRootMotionEnabled =
        ReadBool(child, "rootMotion", fallback.isRootMotionEnabled);
    result.rootMotionScale = ReadNumber(
        child, "rootMotionScale", fallback.rootMotionScale, 0.0f, 5.0f);
    result.isRootMotionVertical = ReadBool(
        child, "rootMotionVertical", fallback.isRootMotionVertical);
    return result;
}

/// @brief キャラクター1体分のアニメーター設定を読む。
CharacterAnimatorTuning ReadCharacterAnimator(
    const JsonValue* parent, const char* key,
    const CharacterAnimatorTuning& fallback)
{
    const JsonValue* child = FindChild(parent, key);
    CharacterAnimatorTuning result = fallback;
    result.moveInputThreshold = ReadNumber(
        child, "moveInputThreshold", fallback.moveInputThreshold,
        0.0f, 1.0f);
    result.isDodgeEnabled =
        ReadBool(child, "dodgeEnabled", fallback.isDodgeEnabled);
    result.isJumpEnabled =
        ReadBool(child, "jumpEnabled", fallback.isJumpEnabled);
    result.isAimEnabled =
        ReadBool(child, "aimEnabled", fallback.isAimEnabled);
    result.isAttackEnabled =
        ReadBool(child, "attackEnabled", fallback.isAttackEnabled);
    result.isMoveEnabled =
        ReadBool(child, "moveEnabled", fallback.isMoveEnabled);
    result.isDashEnabled =
        ReadBool(child, "dashEnabled", fallback.isDashEnabled);
    result.isHitEnabled =
        ReadBool(child, "hitEnabled", fallback.isHitEnabled);
    result.isDownEnabled =
        ReadBool(child, "downEnabled", fallback.isDownEnabled);
    result.isDeathEnabled =
        ReadBool(child, "deathEnabled", fallback.isDeathEnabled);
    const JsonValue* states = FindChild(child, "states");
    result.idle = ReadAnimatorState(states, "idle", fallback.idle);
    result.move = ReadAnimatorState(states, "move", fallback.move);
    result.jump = ReadAnimatorState(states, "jump", fallback.jump);
    result.dodge = ReadAnimatorState(states, "dodge", fallback.dodge);
    result.aim = ReadAnimatorState(states, "aim", fallback.aim);
    result.attack = ReadAnimatorState(states, "attack", fallback.attack);
    result.shoot = ReadAnimatorState(states, "shoot", fallback.shoot);
    result.coinThrow =
        ReadAnimatorState(states, "coinThrow", fallback.coinThrow);
    result.reload = ReadAnimatorState(states, "reload", fallback.reload);
    result.dash = ReadAnimatorState(states, "dash", fallback.dash);
    result.hit = ReadAnimatorState(states, "hit", fallback.hit);
    result.down = ReadAnimatorState(states, "down", fallback.down);
    result.death = ReadAnimatorState(states, "death", fallback.death);
    return result;
}

/// @brief JSONの木から設定値を取り出す。欠けた項目は既定値のままにする。
TuningValues ValuesFromJson(const JsonValue& root)
{
    TuningValues values;
    const JsonValue* player = FindChild(&root, "player");
    values.player.modelPath =
        ReadString(player, "modelPath", values.player.modelPath);
    values.player.modelSourcePath =
        ReadString(player, "modelSourcePath", values.player.modelSourcePath);
    values.player.scale =
        ReadNumber(player, "scale", values.player.scale, 0.00001f, 2.0f);
    values.player.offset =
        ReadVector(player, "offset", values.player.offset, 10.0f);
    values.player.yawOffsetDegrees = ReadNumber(
        player, "yawOffsetDegrees", values.player.yawOffsetDegrees, -360.0f, 360.0f);
    values.player.moveSpeed = ReadNumber(
        player, "moveSpeed", values.player.moveSpeed, 0.0f, 50.0f);
    values.player.aimingMoveSpeed = ReadNumber(
        player, "aimingMoveSpeed", values.player.aimingMoveSpeed, 0.0f, 50.0f);
    values.player.jumpVelocity = ReadNumber(
        player, "jumpVelocity", values.player.jumpVelocity, 0.0f, 50.0f);
    values.player.dashSpeedScale = ReadNumber(
        player, "dashSpeedScale", values.player.dashSpeedScale, 1.0f, 3.0f);
    values.player.aimUpperYawOffsetDegrees = ReadNumber(
        player, "aimUpperYawOffsetDegrees",
        values.player.aimUpperYawOffsetDegrees, -90.0f, 90.0f);
    values.player.aimUpperPitchOffsetDegrees = ReadNumber(
        player, "aimUpperPitchOffsetDegrees",
        values.player.aimUpperPitchOffsetDegrees, -90.0f, 90.0f);
    values.player.aimUpperPitchScale = ReadNumber(
        player, "aimUpperPitchScale", values.player.aimUpperPitchScale,
        0.0f, 1.0f);
    values.player.aimUpperTwistLimitDegrees = ReadNumber(
        player, "aimUpperTwistLimitDegrees",
        values.player.aimUpperTwistLimitDegrees, 0.0f, 90.0f);
    values.player.shootUpperYawOffsetDegrees = ReadNumber(
        player, "shootUpperYawOffsetDegrees",
        values.player.shootUpperYawOffsetDegrees, -90.0f, 90.0f);
    values.player.shootUpperPitchOffsetDegrees = ReadNumber(
        player, "shootUpperPitchOffsetDegrees",
        values.player.shootUpperPitchOffsetDegrees, -90.0f, 90.0f);
    values.player.armSpaceOffset = ReadVector(
        player, "armSpaceOffset", values.player.armSpaceOffset, 1.0f);
    values.player.armSpaceYawOffsetDegrees = ReadNumber(
        player, "armSpaceYawOffsetDegrees",
        values.player.armSpaceYawOffsetDegrees, -90.0f, 90.0f);
    values.player.armSpacePitchOffsetDegrees = ReadNumber(
        player, "armSpacePitchOffsetDegrees",
        values.player.armSpacePitchOffsetDegrees, -90.0f, 90.0f);
    values.player.armSpaceRollOffsetDegrees = ReadNumber(
        player, "armSpaceRollOffsetDegrees",
        values.player.armSpaceRollOffsetDegrees, -90.0f, 90.0f);
    values.player.maxHitPoints = ReadNumber(
        player, "maxHitPoints", values.player.maxHitPoints, 1.0f, 100000.0f);
    values.player.capsuleRadius = ReadNumber(
        player, "capsuleRadius", values.player.capsuleRadius, 0.05f, 3.0f);
    values.player.capsuleHeight = ReadNumber(
        player, "capsuleHeight", values.player.capsuleHeight, 0.1f, 6.0f);
    values.player.capsuleHeight =
        std::max(values.player.capsuleHeight,
                 values.player.capsuleRadius * 2.0f);
    values.player.capsuleAutoFit =
        ReadBool(player, "capsuleAutoFit", values.player.capsuleAutoFit);
    const JsonValue* playerAnimations = FindChild(player, "animations");
    values.player.idle =
        ReadAnimation(playerAnimations, "idle", values.player.idle, 0.05f);
    values.player.move =
        ReadAnimation(playerAnimations, "move", values.player.move, 0.05f);
    values.player.jump =
        ReadAnimation(playerAnimations, "jump", values.player.jump, 0.05f);
    values.player.dodge =
        ReadAnimation(playerAnimations, "dodge", values.player.dodge, 0.05f);
    values.player.aim =
        ReadAnimation(playerAnimations, "aim", values.player.aim, 0.05f);
    values.player.shoot =
        ReadAnimation(playerAnimations, "shoot", values.player.shoot, 0.05f);
    values.player.coinThrow = ReadAnimation(
        playerAnimations, "coinThrow", values.player.coinThrow, 0.05f);
    values.player.reload =
        ReadAnimation(playerAnimations, "reload", values.player.reload, 0.05f);
    values.player.dash =
        ReadAnimation(playerAnimations, "dash", values.player.dash, 0.05f);
    values.player.springBones = ReadSpringBones(player);

    const JsonValue* enemy = FindChild(&root, "enemy");
    values.enemy.modelPath =
        ReadString(enemy, "modelPath", values.enemy.modelPath);
    values.enemy.modelSourcePath =
        ReadString(enemy, "modelSourcePath", values.enemy.modelSourcePath);
    values.enemy.yawOffsetDegrees = ReadNumber(
        enemy, "yawOffsetDegrees", values.enemy.yawOffsetDegrees,
        -360.0f, 360.0f);
    values.enemy.pitchOffsetDegrees = ReadNumber(
        enemy, "pitchOffsetDegrees", values.enemy.pitchOffsetDegrees,
        -180.0f, 180.0f);
    values.enemy.rollOffsetDegrees = ReadNumber(
        enemy, "rollOffsetDegrees", values.enemy.rollOffsetDegrees,
        -180.0f, 180.0f);
    const JsonValue* enemyAnimations = FindChild(enemy, "animations");
    values.enemy.idle =
        ReadAnimation(enemyAnimations, "idle", values.enemy.idle, 0.0f);
    values.enemy.move =
        ReadAnimation(enemyAnimations, "move", values.enemy.move, 0.0f);
    values.enemy.attack =
        ReadAnimation(enemyAnimations, "attack", values.enemy.attack, 0.0f);
    values.enemy.hit =
        ReadAnimation(enemyAnimations, "hit", values.enemy.hit, 0.0f);
    values.enemy.down =
        ReadAnimation(enemyAnimations, "down", values.enemy.down, 0.0f);
    values.enemy.death =
        ReadAnimation(enemyAnimations, "death", values.enemy.death, 0.0f);
    const JsonValue* enemyTypes = FindChild(enemy, "types");
    values.enemy.melee = ReadEnemyType(enemyTypes, "melee", values.enemy.melee);
    values.enemy.shooter =
        ReadEnemyType(enemyTypes, "shooter", values.enemy.shooter);
    values.enemy.heavy = ReadEnemyType(enemyTypes, "heavy", values.enemy.heavy);
    // 盾・ボスは従来、近接・大型の設定をそのまま使っていた。種類別の
    // 項目が無い旧設定では、読み込んだ近接・大型を土台にして移行する
    // （モデル欄だけは空欄に戻し、共通モデルへのフォールバックを保つ）。
    {
        EnemyTypeTuning shieldFallback = values.enemy.melee;
        shieldFallback.modelPath.clear();
        shieldFallback.modelSourcePath.clear();
        shieldFallback.texturePaths.clear();
        shieldFallback.animations = EnemyAnimationTuning{};
        shieldFallback.springBones = SpringBonesTuning{};
        values.enemy.shield =
            ReadEnemyType(enemyTypes, "shield", shieldFallback);
        EnemyTypeTuning bossFallback = values.enemy.heavy;
        bossFallback.modelPath.clear();
        bossFallback.modelSourcePath.clear();
        bossFallback.texturePaths.clear();
        bossFallback.animations = EnemyAnimationTuning{};
        bossFallback.springBones = SpringBonesTuning{};
        values.enemy.boss =
            ReadEnemyType(enemyTypes, "boss", bossFallback);
    }
    values.enemy.meleeAttackTokenLimit = static_cast<int>(ReadNumber(
        enemy, "meleeAttackTokenLimit",
        static_cast<float>(values.enemy.meleeAttackTokenLimit), 1.0f, 16.0f));
    values.enemy.shooterAttackTokenLimit = static_cast<int>(ReadNumber(
        enemy, "shooterAttackTokenLimit",
        static_cast<float>(values.enemy.shooterAttackTokenLimit), 1.0f,
        16.0f));
    values.enemy.playerSeparationGap = ReadNumber(
        enemy, "playerSeparationGap", values.enemy.playerSeparationGap,
        0.0f, 2.0f);
    values.enemy.enemySeparationGap = ReadNumber(
        enemy, "enemySeparationGap", values.enemy.enemySeparationGap, 0.0f,
        2.0f);
    values.enemy.springBones = ReadSpringBones(enemy);

    const JsonValue* gun = FindChild(&root, "gun");
    values.gun.modelPath = ReadString(gun, "modelPath", values.gun.modelPath);
    values.gun.modelSourcePath =
        ReadString(gun, "modelSourcePath", values.gun.modelSourcePath);
    values.gun.texturePaths = ReadStringArray(gun, "texturePaths");
    values.gun.offset = ReadVector(gun, "offset", values.gun.offset, 5.0f);
    values.gun.rotationDegrees =
        ReadVector(gun, "rotationDegrees", values.gun.rotationDegrees, 360.0f);
    values.gun.scale = ReadNumber(gun, "scale", values.gun.scale, 0.00001f, 10.0f);
    values.gun.muzzleOffset =
        ReadVector(gun, "muzzleOffset", values.gun.muzzleOffset, 5.0f);
    values.gun.attachToHand =
        ReadBool(gun, "attachToHand", values.gun.attachToHand);
    values.gun.handBoneName =
        ReadString(gun, "handBoneName", values.gun.handBoneName);
    values.gun.handOffset =
        ReadVector(gun, "handOffset", values.gun.handOffset, 5.0f);
    values.gun.handRotationDegrees = ReadVector(
        gun, "handRotationDegrees", values.gun.handRotationDegrees, 360.0f);
    values.gun.handFingertipAxis = ReadVector(
        gun, "handFingertipAxis", values.gun.handFingertipAxis, 1.0f);
    values.gun.autoFitToHand =
        ReadBool(gun, "autoFitToHand", values.gun.autoFitToHand);
    values.gun.targetLengthMeters = ReadNumber(
        gun, "targetLengthMeters", values.gun.targetLengthMeters, 0.01f, 2.0f);
    values.gun.modelMuzzleAxis =
        ReadVector(gun, "modelMuzzleAxis", values.gun.modelMuzzleAxis, 1.0f);
    values.gun.modelUpAxis =
        ReadVector(gun, "modelUpAxis", values.gun.modelUpAxis, 1.0f);
    values.gun.gripAnchorRates =
        ReadVector(gun, "gripAnchorRates", values.gun.gripAnchorRates, 1.0f);
    values.gun.orientationYawOffsetDegrees = ReadNumber(
        gun, "orientationYawOffsetDegrees",
        values.gun.orientationYawOffsetDegrees, -180.0f, 180.0f);
    values.gun.orientationPitchOffsetDegrees = ReadNumber(
        gun, "orientationPitchOffsetDegrees",
        values.gun.orientationPitchOffsetDegrees, -180.0f, 180.0f);
    values.gun.orientationRollOffsetDegrees = ReadNumber(
        gun, "orientationRollOffsetDegrees",
        values.gun.orientationRollOffsetDegrees, -180.0f, 180.0f);
    values.gun.magazineCapacity = static_cast<int>(ReadNumber(
        gun, "magazineCapacity",
        static_cast<float>(values.gun.magazineCapacity), 1.0f, 999.0f));
    values.gun.reloadSeconds = ReadNumber(
        gun, "reloadSeconds", values.gun.reloadSeconds, 0.05f, 10.0f);
    values.gun.fireIntervalSeconds = ReadNumber(
        gun, "fireIntervalSeconds", values.gun.fireIntervalSeconds,
        0.01f, 5.0f);
    values.gun.damage =
        ReadNumber(gun, "damage", values.gun.damage, 0.0f, 10000.0f);
    values.gun.hipSpreadDegrees = ReadNumber(
        gun, "hipSpreadDegrees", values.gun.hipSpreadDegrees, 0.0f, 30.0f);
    values.gun.aimInitialSpreadDegrees = ReadNumber(
        gun, "aimInitialSpreadDegrees",
        values.gun.aimInitialSpreadDegrees, 0.0f, 30.0f);
    values.gun.aimMinimumSpreadDegrees = ReadNumber(
        gun, "aimMinimumSpreadDegrees",
        values.gun.aimMinimumSpreadDegrees, 0.0f, 30.0f);
    values.gun.spreadConvergencePerSecond = ReadNumber(
        gun, "spreadConvergencePerSecond",
        values.gun.spreadConvergencePerSecond, 0.0f, 30.0f);
    values.gun.spreadBloomPerShotDegrees = ReadNumber(
        gun, "spreadBloomPerShotDegrees",
        values.gun.spreadBloomPerShotDegrees, 0.0f, 30.0f);
    values.gun.moveSpreadDegrees = ReadNumber(
        gun, "moveSpreadDegrees", values.gun.moveSpreadDegrees, 0.0f, 30.0f);
    values.gun.recoilStrength = ReadNumber(
        gun, "recoilStrength", values.gun.recoilStrength, 0.0f, 5.0f);

    const JsonValue* camera = FindChild(&root, "camera");
    CameraTuning& cameraValues = values.camera;
    cameraValues.normalDistance = ReadNumber(
        camera, "normalDistance", cameraValues.normalDistance, 1.0f, 60.0f);
    cameraValues.normalHeight = ReadNumber(
        camera, "normalHeight", cameraValues.normalHeight, -5.0f, 20.0f);
    cameraValues.normalSideOffset = ReadNumber(
        camera, "normalSideOffset", cameraValues.normalSideOffset, -10.0f, 10.0f);
    cameraValues.normalFieldOfViewDegrees = ReadNumber(
        camera, "normalFieldOfViewDegrees",
        cameraValues.normalFieldOfViewDegrees, 10.0f, 150.0f);
    cameraValues.lockOnMinimumDistance = ReadNumber(
        camera, "lockOnMinimumDistance", cameraValues.lockOnMinimumDistance,
        1.0f, 60.0f);
    cameraValues.lockOnMaximumDistance = ReadNumber(
        camera, "lockOnMaximumDistance", cameraValues.lockOnMaximumDistance,
        cameraValues.lockOnMinimumDistance, 80.0f);
    cameraValues.lockOnHeight = ReadNumber(
        camera, "lockOnHeight", cameraValues.lockOnHeight, -5.0f, 20.0f);
    cameraValues.lockOnSideOffset = ReadNumber(
        camera, "lockOnSideOffset", cameraValues.lockOnSideOffset, -10.0f, 10.0f);
    cameraValues.lockOnFieldOfViewDegrees = ReadNumber(
        camera, "lockOnFieldOfViewDegrees",
        cameraValues.lockOnFieldOfViewDegrees, 10.0f, 150.0f);
    cameraValues.mouseSensitivity = ReadNumber(
        camera, "mouseSensitivity", cameraValues.mouseSensitivity, 0.0f, 0.05f);
    cameraValues.stickYawSpeed = ReadNumber(
        camera, "stickYawSpeed", cameraValues.stickYawSpeed, 0.0f, 20.0f);
    cameraValues.stickPitchSpeed = ReadNumber(
        camera, "stickPitchSpeed", cameraValues.stickPitchSpeed, 0.0f, 20.0f);
    cameraValues.pitchMinimumDegrees = ReadNumber(
        camera, "pitchMinimumDegrees", cameraValues.pitchMinimumDegrees,
        -89.0f, 89.0f);
    cameraValues.pitchMaximumDegrees = ReadNumber(
        camera, "pitchMaximumDegrees", cameraValues.pitchMaximumDegrees,
        cameraValues.pitchMinimumDegrees, 89.0f);
    cameraValues.aimDistance = ReadNumber(
        camera, "aimDistance", cameraValues.aimDistance, 0.5f, 30.0f);
    cameraValues.aimHeightOffset = ReadNumber(
        camera, "aimHeightOffset", cameraValues.aimHeightOffset, -5.0f, 5.0f);
    cameraValues.aimSideOffset = ReadNumber(
        camera, "aimSideOffset", cameraValues.aimSideOffset, -5.0f, 5.0f);
    cameraValues.aimFieldOfViewDegrees = ReadNumber(
        camera, "aimFieldOfViewDegrees",
        cameraValues.aimFieldOfViewDegrees, 10.0f, 150.0f);
    cameraValues.aimSensitivityScale = ReadNumber(
        camera, "aimSensitivityScale", cameraValues.aimSensitivityScale,
        0.01f, 3.0f);
    cameraValues.aimMoveSpeedScale = ReadNumber(
        camera, "aimMoveSpeedScale", cameraValues.aimMoveSpeedScale,
        0.01f, 3.0f);
    cameraValues.aimBlendSeconds = ReadNumber(
        camera, "aimBlendSeconds", cameraValues.aimBlendSeconds, 0.01f, 2.0f);
    cameraValues.aimAutoShoulder =
        ReadBool(camera, "aimAutoShoulder", cameraValues.aimAutoShoulder);
    cameraValues.aimShoulderSideScale = ReadNumber(
        camera, "aimShoulderSideScale", cameraValues.aimShoulderSideScale,
        0.0f, 3.0f);
    cameraValues.collisionReleaseSpeed = ReadNumber(
        camera, "collisionReleaseSpeed",
        cameraValues.collisionReleaseSpeed, 0.5f, 12.0f);
    cameraValues.collisionClearance = ReadNumber(
        camera, "collisionClearance", cameraValues.collisionClearance,
        0.1f, 0.8f);
    cameraValues.collisionEnemyScale = ReadNumber(
        camera, "collisionEnemyScale", cameraValues.collisionEnemyScale,
        0.0f, 1.0f);
    cameraValues.collisionHoldSeconds = ReadNumber(
        camera, "collisionHoldSeconds", cameraValues.collisionHoldSeconds,
        0.0f, 0.6f);

    const JsonValue* coin = FindChild(&root, "coin");
    values.coin.maxCount = static_cast<int>(ReadNumber(
        coin, "maxCount", static_cast<float>(values.coin.maxCount), 2.0f,
        5.0f));
    values.coin.damage =
        ReadNumber(coin, "damage", values.coin.damage, 0.0f, 500.0f);
    values.coin.justDamageScale = ReadNumber(
        coin, "justDamageScale", values.coin.justDamageScale, 0.0f, 10.0f);
    values.coin.slowTimescale = ReadNumber(
        coin, "slowTimescale", values.coin.slowTimescale, 0.05f, 1.0f);
    values.coin.radius =
        ReadNumber(coin, "radius", values.coin.radius, 0.02f, 2.0f);
    values.coin.throwOffset =
        ReadVector(coin, "throwOffset", values.coin.throwOffset, 10.0f);
    values.coin.throwInputWindowSeconds = ReadNumber(
        coin, "throwInputWindowSeconds",
        values.coin.throwInputWindowSeconds, 0.05f, 1.0f);
    values.coin.throwSpreadSpeed = ReadNumber(
        coin, "throwSpreadSpeed", values.coin.throwSpreadSpeed, 0.0f, 3.0f);
    values.coin.throwRandomSpreadSpeed = ReadNumber(
        coin, "throwRandomSpreadSpeed", values.coin.throwRandomSpreadSpeed,
        0.0f, 1.0f);
    values.coin.chainDamageScalePerCoin = ReadNumber(
        coin, "chainDamageScalePerCoin",
        values.coin.chainDamageScalePerCoin, 0.0f, 2.0f);
    values.coin.chainTracerDelaySeconds = ReadNumber(
        coin, "chainTracerDelaySeconds",
        values.coin.chainTracerDelaySeconds, 0.0f, 0.15f);
    values.coin.activeReloadSeconds = ReadNumber(
        coin, "activeReloadSeconds", values.coin.activeReloadSeconds,
        0.2f, 3.0f);
    values.coin.activeReloadJustCenter = ReadNumber(
        coin, "activeReloadJustCenter", values.coin.activeReloadJustCenter,
        0.0f, 1.0f);
    values.coin.activeReloadJustHalfWidth = ReadNumber(
        coin, "activeReloadJustHalfWidth",
        values.coin.activeReloadJustHalfWidth, 0.01f, 0.5f);
    values.coin.forwardSpeed = ReadNumber(
        coin, "forwardSpeed", values.coin.forwardSpeed, 0.0f, 20.0f);
    values.coin.upwardSpeed = ReadNumber(
        coin, "upwardSpeed", values.coin.upwardSpeed, 1.0f, 20.0f);
    values.coin.gravity = ReadNumber(
        coin, "gravity", values.coin.gravity, 1.0f, 40.0f);
    values.coin.timescale = ReadNumber(
        coin, "timescale", values.coin.timescale, 0.05f, 2.0f);
    values.coin.aimSlowTimescaleScale = ReadNumber(
        coin, "aimSlowTimescaleScale", values.coin.aimSlowTimescaleScale,
        0.05f, 1.0f);
    values.coin.justVerticalSpeedThreshold = ReadNumber(
        coin, "justVerticalSpeedThreshold",
        values.coin.justVerticalSpeedThreshold, 0.1f, 6.0f);
    values.coin.autoRecoverySeconds = ReadNumber(
        coin, "autoRecoverySeconds", values.coin.autoRecoverySeconds,
        0.0f, 30.0f);
    values.coin.autoZoomFieldOfViewDegrees = ReadNumber(
        coin, "autoZoomFieldOfViewDegrees",
        values.coin.autoZoomFieldOfViewDegrees, 0.0f, 30.0f);
    values.coin.autoZoomDistance = ReadNumber(
        coin, "autoZoomDistance", values.coin.autoZoomDistance, 0.0f, 5.0f);
    values.coin.activeReloadFailRecovery = static_cast<int>(ReadNumber(
        coin, "activeReloadFailRecovery",
        static_cast<float>(values.coin.activeReloadFailRecovery), 0.0f,
        5.0f));
    values.coin.shardCount = static_cast<int>(ReadNumber(
        coin, "shardCount", static_cast<float>(values.coin.shardCount),
        0.0f, 24.0f));
    values.coin.shardJustCount = static_cast<int>(ReadNumber(
        coin, "shardJustCount",
        static_cast<float>(values.coin.shardJustCount), 0.0f, 32.0f));
    values.coin.shardDamage =
        ReadNumber(coin, "shardDamage", values.coin.shardDamage, 0.0f,
                   500.0f);
    values.coin.shardJustDamageScale = ReadNumber(
        coin, "shardJustDamageScale", values.coin.shardJustDamageScale,
        0.0f, 10.0f);
    values.coin.shardRadius =
        ReadNumber(coin, "shardRadius", values.coin.shardRadius, 0.0f,
                   10.0f);
    values.coin.shardDelaySeconds = ReadNumber(
        coin, "shardDelaySeconds", values.coin.shardDelaySeconds, 0.0f,
        1.0f);
    values.coin.placedHoldSeconds = ReadNumber(
        coin, "placedHoldSeconds", values.coin.placedHoldSeconds, 0.1f,
        2.0f);
    values.coin.placedForwardDistance = ReadNumber(
        coin, "placedForwardDistance", values.coin.placedForwardDistance,
        0.5f, 8.0f);
    values.coin.placedLifetimeSeconds = ReadNumber(
        coin, "placedLifetimeSeconds", values.coin.placedLifetimeSeconds,
        0.0f, 60.0f);
    values.coin.placedExplosionRadius = ReadNumber(
        coin, "placedExplosionRadius", values.coin.placedExplosionRadius,
        0.0f, 12.0f);
    values.coin.placedExplosionDamage = ReadNumber(
        coin, "placedExplosionDamage", values.coin.placedExplosionDamage,
        0.0f, 500.0f);
    values.coin.weakMarkThrowSpeed = ReadNumber(
        coin, "weakMarkThrowSpeed", values.coin.weakMarkThrowSpeed, 5.0f,
        60.0f);
    values.coin.weakMarkDurationSeconds = ReadNumber(
        coin, "weakMarkDurationSeconds",
        values.coin.weakMarkDurationSeconds, 0.0f, 30.0f);
    values.coin.weakMarkCriticalScale = ReadNumber(
        coin, "weakMarkCriticalScale", values.coin.weakMarkCriticalScale,
        1.0f, 10.0f);
    values.coin.bulletReflectRadius = ReadNumber(
        coin, "bulletReflectRadius", values.coin.bulletReflectRadius,
        0.0f, 3.0f);
    values.coin.chainDetonationDelaySeconds = ReadNumber(
        coin, "chainDetonationDelaySeconds",
        values.coin.chainDetonationDelaySeconds, 0.0f, 1.0f);
    values.coin.explosionEffectScale = ReadNumber(
        coin, "explosionEffectScale", values.coin.explosionEffectScale,
        0.0f, 3.0f);
    values.coin.denseWavePackSize = static_cast<int>(ReadNumber(
        coin, "denseWavePackSize",
        static_cast<float>(values.coin.denseWavePackSize), 0.0f, 8.0f));
    values.coin.denseWavePackRadius = ReadNumber(
        coin, "denseWavePackRadius", values.coin.denseWavePackRadius,
        0.0f, 6.0f);
    values.coin.coinKillBonusScore = static_cast<int>(ReadNumber(
        coin, "coinKillBonusScore",
        static_cast<float>(values.coin.coinKillBonusScore), 0.0f,
        5000.0f));
    values.coin.coinKillHeal = ReadNumber(
        coin, "coinKillHeal", values.coin.coinKillHeal, 0.0f, 30.0f);
    values.coin.coinKillStylePoints = ReadNumber(
        coin, "coinKillStylePoints", values.coin.coinKillStylePoints,
        0.0f, 300.0f);
    values.coin.coinKillRecoveryBoostSeconds = ReadNumber(
        coin, "coinKillRecoveryBoostSeconds",
        values.coin.coinKillRecoveryBoostSeconds, 0.0f, 3.0f);

    const JsonValue* audio = FindChild(&root, "audio");
    const JsonValue* bgm = FindChild(audio, "bgm");
    values.audio.titleMusic =
        ReadAudioFile(bgm, "title", values.audio.titleMusic);
    values.audio.battleMusic =
        ReadAudioFile(bgm, "battle", values.audio.battleMusic);
    const JsonValue* audioEffects = FindChild(audio, "effects");
    values.audio.shoot = ReadAudioFile(audioEffects, "shoot", values.audio.shoot);
    values.audio.coinThrow =
        ReadAudioFile(audioEffects, "coinThrow", values.audio.coinThrow);
    values.audio.coinHit =
        ReadAudioFile(audioEffects, "coinHit", values.audio.coinHit);
    values.audio.reflect =
        ReadAudioFile(audioEffects, "reflect", values.audio.reflect);
    values.audio.justReflect =
        ReadAudioFile(audioEffects, "justReflect", values.audio.justReflect);
    values.audio.enemyHit =
        ReadAudioFile(audioEffects, "enemyHit", values.audio.enemyHit);
    values.audio.enemyKill =
        ReadAudioFile(audioEffects, "enemyKill", values.audio.enemyKill);
    values.audio.playerHurt =
        ReadAudioFile(audioEffects, "playerHurt", values.audio.playerHurt);
    values.audio.dodge = ReadAudioFile(audioEffects, "dodge", values.audio.dodge);
    values.audio.jump = ReadAudioFile(audioEffects, "jump", values.audio.jump);
    values.audio.land = ReadAudioFile(audioEffects, "land", values.audio.land);
    values.audio.lockOn =
        ReadAudioFile(audioEffects, "lockOn", values.audio.lockOn);
    values.audio.waveStart =
        ReadAudioFile(audioEffects, "waveStart", values.audio.waveStart);
    values.audio.missionClear =
        ReadAudioFile(audioEffects, "missionClear", values.audio.missionClear);
    values.audio.gameOver =
        ReadAudioFile(audioEffects, "gameOver", values.audio.gameOver);
    values.audio.uiConfirm =
        ReadAudioFile(audioEffects, "uiConfirm", values.audio.uiConfirm);
    values.audio.enemyShoot =
        ReadAudioFile(audioEffects, "enemyShoot", values.audio.enemyShoot);
    values.audio.projectilePass = ReadAudioFile(
        audioEffects, "projectilePass", values.audio.projectilePass);
    values.audio.styleRankUp =
        ReadAudioFile(audioEffects, "styleRankUp", values.audio.styleRankUp);
    values.audio.aim = ReadAudioFile(audioEffects, "aim", values.audio.aim);
    values.audio.dryFire =
        ReadAudioFile(audioEffects, "dryFire", values.audio.dryFire);
    values.audio.reloadStart = ReadAudioFile(
        audioEffects, "reloadStart", values.audio.reloadStart);
    values.audio.reloadComplete = ReadAudioFile(
        audioEffects, "reloadComplete", values.audio.reloadComplete);
    values.audio.coinOmen1 =
        ReadAudioFile(audioEffects, "coinOmen1", values.audio.coinOmen1);
    values.audio.coinOmen2 =
        ReadAudioFile(audioEffects, "coinOmen2", values.audio.coinOmen2);
    values.audio.coinOmen3 =
        ReadAudioFile(audioEffects, "coinOmen3", values.audio.coinOmen3);
    values.audio.coinOmen4 =
        ReadAudioFile(audioEffects, "coinOmen4", values.audio.coinOmen4);
    values.audio.coinOmen5 =
        ReadAudioFile(audioEffects, "coinOmen5", values.audio.coinOmen5);
    values.audio.titleIntroShoot = ReadAudioFile(
        audioEffects, "titleIntroShoot", values.audio.titleIntroShoot);
    values.audio.titleIntroReflect = ReadAudioFile(
        audioEffects, "titleIntroReflect", values.audio.titleIntroReflect);
    values.audio.titleLogoLand = ReadAudioFile(
        audioEffects, "titleLogoLand", values.audio.titleLogoLand);
    values.audio.menuMove =
        ReadAudioFile(audioEffects, "menuMove", values.audio.menuMove);
    values.audio.menuConfirm =
        ReadAudioFile(audioEffects, "menuConfirm", values.audio.menuConfirm);
    values.audio.menuCancel =
        ReadAudioFile(audioEffects, "menuCancel", values.audio.menuCancel);
    values.audio.modeSelect =
        ReadAudioFile(audioEffects, "modeSelect", values.audio.modeSelect);
    values.audio.loadingStart = ReadAudioFile(
        audioEffects, "loadingStart", values.audio.loadingStart);
    values.audio.loadingComplete = ReadAudioFile(
        audioEffects, "loadingComplete", values.audio.loadingComplete);
    values.audio.battleStart =
        ReadAudioFile(audioEffects, "battleStart", values.audio.battleStart);
    values.audio.justShot =
        ReadAudioFile(audioEffects, "justShot", values.audio.justShot);
    values.audio.coinReloadSuccess = ReadAudioFile(
        audioEffects, "coinReloadSuccess", values.audio.coinReloadSuccess);
    values.audio.coinShatter =
        ReadAudioFile(audioEffects, "coinShatter", values.audio.coinShatter);
    values.audio.coinShardImpact = ReadAudioFile(
        audioEffects, "coinShardImpact", values.audio.coinShardImpact);
    values.audio.coinPlace =
        ReadAudioFile(audioEffects, "coinPlace", values.audio.coinPlace);
    values.audio.coinExplosion = ReadAudioFile(
        audioEffects, "coinExplosion", values.audio.coinExplosion);
    values.audio.coinChainExplosion = ReadAudioFile(
        audioEffects, "coinChainExplosion", values.audio.coinChainExplosion);
    values.audio.weakMark =
        ReadAudioFile(audioEffects, "weakMark", values.audio.weakMark);
    values.audio.bulletReflect = ReadAudioFile(
        audioEffects, "bulletReflect", values.audio.bulletReflect);
    values.audio.slowLowPassStrength = ReadNumber(
        audio, "slowLowPassStrength", values.audio.slowLowPassStrength,
        0.0f, 2.0f);
    values.audio.omenTempoSyncEnabled = ReadBool(
        audio, "omenTempoSyncEnabled", values.audio.omenTempoSyncEnabled);

    const JsonValue* voice = FindChild(&root, "voice");
    values.voice.enabled = ReadBool(voice, "enabled", values.voice.enabled);
    values.voice.subtitlesEnabled = ReadBool(
        voice, "subtitlesEnabled", values.voice.subtitlesEnabled);
    values.voice.volume =
        ReadNumber(voice, "volume", values.voice.volume, 0.0f, 2.0f);
    values.voice.subtitleScale = ReadNumber(
        voice, "subtitleScale", values.voice.subtitleScale, 0.3f, 3.0f);
    values.voice.subtitleOffsetY = ReadNumber(
        voice, "subtitleOffsetY", values.voice.subtitleOffsetY, -360.0f,
        360.0f);
    values.voice.subtitleSecondsScale = ReadNumber(
        voice, "subtitleSecondsScale", values.voice.subtitleSecondsScale,
        0.2f, 3.0f);
    values.voice.minIntervalSeconds = ReadNumber(
        voice, "minIntervalSeconds", values.voice.minIntervalSeconds, 0.0f,
        5.0f);
    values.voice.positionalEnabled = ReadBool(
        voice, "positionalEnabled", values.voice.positionalEnabled);
    values.voice.panStrength = ReadNumber(
        voice, "panStrength", values.voice.panStrength, 0.0f, 2.0f);
    values.voice.distanceAttenuation = ReadNumber(
        voice, "distanceAttenuation", values.voice.distanceAttenuation,
        0.0f, 3.0f);
    values.voice.enemyIntervalSeconds = ReadNumber(
        voice, "enemyIntervalSeconds", values.voice.enemyIntervalSeconds,
        0.0f, 10.0f);
    values.voice.maxSimultaneousVoices = static_cast<int>(ReadNumber(
        voice, "maxSimultaneousVoices",
        static_cast<float>(values.voice.maxSimultaneousVoices), 1.0f, 2.0f));
    values.voice.pendingSeconds = ReadNumber(
        voice, "pendingSeconds", values.voice.pendingSeconds, 0.0f, 5.0f);
    const JsonValue* voiceLines = FindChild(voice, "lines");
    values.voice.coinThrow =
        ReadVoiceLine(voiceLines, "coinThrow", values.voice.coinThrow);
    values.voice.ricochet =
        ReadVoiceLine(voiceLines, "ricochet", values.voice.ricochet);
    values.voice.just =
        ReadVoiceLine(voiceLines, "just", values.voice.just);
    values.voice.placedDetonate = ReadVoiceLine(
        voiceLines, "placedDetonate", values.voice.placedDetonate);
    values.voice.weakMark =
        ReadVoiceLine(voiceLines, "weakMark", values.voice.weakMark);
    values.voice.bulletReflect = ReadVoiceLine(
        voiceLines, "bulletReflect", values.voice.bulletReflect);
    values.voice.hurt =
        ReadVoiceLine(voiceLines, "hurt", values.voice.hurt);
    values.voice.enemyDown =
        ReadVoiceLine(voiceLines, "enemyDown", values.voice.enemyDown);
    values.voice.meleeCharge =
        ReadVoiceLine(voiceLines, "meleeCharge", values.voice.meleeCharge);
    values.voice.shooterLock =
        ReadVoiceLine(voiceLines, "shooterLock", values.voice.shooterLock);
    values.voice.bruteShockwave = ReadVoiceLine(
        voiceLines, "bruteShockwave", values.voice.bruteShockwave);
    values.voice.shieldBlock =
        ReadVoiceLine(voiceLines, "shieldBlock", values.voice.shieldBlock);
    values.voice.shieldBreak =
        ReadVoiceLine(voiceLines, "shieldBreak", values.voice.shieldBreak);
    values.voice.bossDown =
        ReadVoiceLine(voiceLines, "bossDown", values.voice.bossDown);
    values.voice.bossRecover =
        ReadVoiceLine(voiceLines, "bossRecover", values.voice.bossRecover);

    const JsonValue* effects = FindChild(&root, "effects");
    values.effects.muzzle = ReadEffect(effects, "muzzle", values.effects.muzzle);
    values.effects.coinThrow =
        ReadEffect(effects, "coinThrow", values.effects.coinThrow);
    values.effects.coinHit =
        ReadEffect(effects, "coinHit", values.effects.coinHit);
    values.effects.reflect =
        ReadEffect(effects, "reflect", values.effects.reflect);
    values.effects.justReflect =
        ReadEffect(effects, "justReflect", values.effects.justReflect);
    values.effects.enemyHit =
        ReadEffect(effects, "enemyHit", values.effects.enemyHit);
    values.effects.enemyKill =
        ReadEffect(effects, "enemyKill", values.effects.enemyKill);
    values.effects.playerHurt =
        ReadEffect(effects, "playerHurt", values.effects.playerHurt);
    values.effects.dodge = ReadEffect(effects, "dodge", values.effects.dodge);
    values.effects.jump = ReadEffect(effects, "jump", values.effects.jump);
    values.effects.land = ReadEffect(effects, "land", values.effects.land);
    values.effects.lockOn = ReadEffect(effects, "lockOn", values.effects.lockOn);
    values.effects.waveStart =
        ReadEffect(effects, "waveStart", values.effects.waveStart);
    values.effects.missionClear =
        ReadEffect(effects, "missionClear", values.effects.missionClear);
    values.effects.gameOver =
        ReadEffect(effects, "gameOver", values.effects.gameOver);
    values.effects.enemyShoot =
        ReadEffect(effects, "enemyShoot", values.effects.enemyShoot);

    const JsonValue* arena = FindChild(&root, "arena");
    values.arena.pillars =
        ReadObstacles(arena, "pillars", values.arena.pillars);
    values.arena.covers = ReadObstacles(arena, "covers", values.arena.covers);
    values.arena.floorColor =
        ReadColor(arena, "floorColor", values.arena.floorColor);
    values.arena.wallColor =
        ReadColor(arena, "wallColor", values.arena.wallColor);
    values.arena.neonCyanColor =
        ReadColor(arena, "neonCyanColor", values.arena.neonCyanColor);
    values.arena.neonMagentaColor =
        ReadColor(arena, "neonMagentaColor", values.arena.neonMagentaColor);
    values.arena.fogColor = ReadColor(arena, "fogColor", values.arena.fogColor);
    values.arena.fogStart =
        ReadNumber(arena, "fogStart", values.arena.fogStart, 0.0f, 1000.0f);
    values.arena.fogEnd = ReadNumber(arena, "fogEnd", values.arena.fogEnd,
                                     values.arena.fogStart + 1.0f, 2000.0f);
    values.arena.texturesEnabled =
        ReadBool(arena, "texturesEnabled", values.arena.texturesEnabled);
    values.arena.textureStrength = ReadNumber(
        arena, "textureStrength", values.arena.textureStrength, 0.0f, 1.0f);
    values.arena.wetness =
        ReadNumber(arena, "wetness", values.arena.wetness, 0.0f, 1.0f);
    values.arena.materialReliefStrength = ReadNumber(
        arena, "materialReliefStrength",
        values.arena.materialReliefStrength, 0.0f, 2.0f);
    values.arena.materialTextureSize = static_cast<int>(ReadNumber(
        arena, "materialTextureSize",
        static_cast<float>(values.arena.materialTextureSize), 256.0f,
        1024.0f));
    values.arena.roughnessVariationStrength = ReadNumber(
        arena, "roughnessVariationStrength",
        values.arena.roughnessVariationStrength, 0.0f, 2.0f);
    values.arena.materialSpecularStrength = ReadNumber(
        arena, "materialSpecularStrength",
        values.arena.materialSpecularStrength, 0.0f, 2.0f);
    values.arena.tutorialStageEnabled = ReadBool(
        arena, "tutorialStageEnabled", values.arena.tutorialStageEnabled);
    values.arena.tutorialStageHalfSize = ReadNumber(
        arena, "tutorialStageHalfSize",
        values.arena.tutorialStageHalfSize, 20.0f, 30.0f);

    const JsonValue* lights = FindChild(&root, "lights");
    values.lights.ambientColor =
        ReadColor(lights, "ambientColor", values.lights.ambientColor);
    values.lights.ambientIntensity = ReadNumber(
        lights, "ambientIntensity", values.lights.ambientIntensity, 0.0f, 3.0f);
    values.lights.directionalYawDegrees = ReadNumber(
        lights, "directionalYawDegrees",
        values.lights.directionalYawDegrees, -360.0f, 360.0f);
    values.lights.directionalPitchDegrees = ReadNumber(
        lights, "directionalPitchDegrees",
        values.lights.directionalPitchDegrees, -90.0f, 90.0f);
    values.lights.directionalColor =
        ReadColor(lights, "directionalColor", values.lights.directionalColor);
    values.lights.directionalIntensity = ReadNumber(
        lights, "directionalIntensity", values.lights.directionalIntensity,
        0.0f, 3.0f);
    values.lights.neonColor =
        ReadColor(lights, "neonColor", values.lights.neonColor);
    values.lights.emergencyLightIntensity = ReadNumber(
        lights, "emergencyLightIntensity",
        values.lights.emergencyLightIntensity, 0.0f, 3.0f);
    values.lights.contactShadowStrength = ReadNumber(
        lights, "contactShadowStrength",
        values.lights.contactShadowStrength, 0.0f, 1.0f);
    values.lights.bakedOcclusionStrength = ReadNumber(
        lights, "bakedOcclusionStrength",
        values.lights.bakedOcclusionStrength, 0.0f, 2.0f);
    values.lights.dynamicLightingEnabled = ReadBool(
        lights, "dynamicLightingEnabled", values.lights.dynamicLightingEnabled);
    values.lights.shadowEnabled =
        ReadBool(lights, "shadowEnabled", values.lights.shadowEnabled);
    values.lights.shadowResolution = static_cast<int>(ReadNumber(
        lights, "shadowResolution",
        static_cast<float>(values.lights.shadowResolution), 512.0f, 4096.0f));
    values.lights.shadowAreaSize = ReadNumber(
        lights, "shadowAreaSize", values.lights.shadowAreaSize, 16.0f, 90.0f);
    values.lights.pointLightIntensity = ReadNumber(
        lights, "pointLightIntensity", values.lights.pointLightIntensity,
        0.0f, 3.0f);
    values.lights.pointLightRange = ReadNumber(
        lights, "pointLightRange", values.lights.pointLightRange, 4.0f, 80.0f);
    values.lights.brightness = ReadNumber(lights, "brightness",
                                          values.lights.brightness, 0.2f, 3.0f);
    values.lights.shadowStrength = ReadNumber(
        lights, "shadowStrength", values.lights.shadowStrength, 0.0f, 1.0f);
    values.lights.shadowFloor = ReadNumber(
        lights, "shadowFloor", values.lights.shadowFloor, 0.0f, 1.0f);
    // ソフトシャドウ設定の正は tuning.json の lights だけに置く。
    // options.json 側では上書きしないため、エディタの値がそのまま効く。
    values.lights.softShadowEnabled = ReadBool(
        lights, "softShadowEnabled", values.lights.softShadowEnabled);
    values.lights.softShadowRadiusTexels = ReadNumber(
        lights, "softShadowRadiusTexels",
        values.lights.softShadowRadiusTexels, 0.0f, 4.0f);
    values.lights.softShadowSampleCount = static_cast<int>(ReadNumber(
        lights, "softShadowSampleCount",
        static_cast<float>(values.lights.softShadowSampleCount),
        4.0f, 25.0f));
    values.lights.softShadowDarkness = ReadNumber(
        lights, "softShadowDarkness", values.lights.softShadowDarkness,
        0.0f, 0.9f);
    values.lights.softShadowBiasTexels = ReadNumber(
        lights, "softShadowBiasTexels",
        values.lights.softShadowBiasTexels, 0.0f, 4.0f);
    values.lights.reflectionEnabled = ReadBool(
        lights, "reflectionEnabled", values.lights.reflectionEnabled);
    values.lights.reflectionStrength = ReadNumber(
        lights, "reflectionStrength", values.lights.reflectionStrength,
        0.0f, 1.5f);
    values.lights.reflectionMetalStrength = ReadNumber(
        lights, "reflectionMetalStrength",
        values.lights.reflectionMetalStrength, 0.0f, 1.5f);
    values.lights.reflectionRoughness = ReadNumber(
        lights, "reflectionRoughness", values.lights.reflectionRoughness,
        0.0f, 1.0f);
    values.lights.reflectionResolutionScale = ReadNumber(
        lights, "reflectionResolutionScale",
        values.lights.reflectionResolutionScale, 0.25f, 1.0f);
    values.lights.volumetricEnabled = ReadBool(
        lights, "volumetricEnabled", values.lights.volumetricEnabled);
    values.lights.volumetricDensity = ReadNumber(
        lights, "volumetricDensity", values.lights.volumetricDensity,
        0.0f, 0.06f);
    values.lights.volumetricScatteringStrength = ReadNumber(
        lights, "volumetricScatteringStrength",
        values.lights.volumetricScatteringStrength, 0.0f, 2.0f);
    values.lights.volumetricAmbientStrength = ReadNumber(
        lights, "volumetricAmbientStrength",
        values.lights.volumetricAmbientStrength, 0.0f, 2.0f);
    values.lights.volumetricAnisotropy = ReadNumber(
        lights, "volumetricAnisotropy",
        values.lights.volumetricAnisotropy, -0.8f, 0.8f);
    values.lights.volumetricHeightScale = ReadNumber(
        lights, "volumetricHeightScale",
        values.lights.volumetricHeightScale, 1.0f, 40.0f);
    values.lights.volumetricMaxDistance = ReadNumber(
        lights, "volumetricMaxDistance",
        values.lights.volumetricMaxDistance, 20.0f, 250.0f);
    values.lights.volumetricStepCount = static_cast<int>(ReadNumber(
        lights, "volumetricStepCount",
        static_cast<float>(values.lights.volumetricStepCount),
        8.0f, 64.0f));
    values.lights.volumetricResolutionScale = ReadNumber(
        lights, "volumetricResolutionScale",
        values.lights.volumetricResolutionScale, 0.25f, 1.0f);
    values.lights.modelRimLightStrength = ReadNumber(
        lights, "modelRimLightStrength",
        values.lights.modelRimLightStrength, 0.0f, 1.5f);
    values.lights.textureFilterEnabled = ReadBool(
        lights, "textureFilterEnabled", values.lights.textureFilterEnabled);
    values.lights.materialSpecularStrength = ReadNumber(
        lights, "materialSpecularStrength",
        values.lights.materialSpecularStrength, 0.0f, 2.0f);
    values.lights.materialRoughness = ReadNumber(
        lights, "materialRoughness", values.lights.materialRoughness,
        0.0f, 1.0f);
    values.lights.shaderLightingEnabled = ReadBool(
        lights, "shaderLightingEnabled",
        values.lights.shaderLightingEnabled);
    values.lights.hemisphereLightStrength = ReadNumber(
        lights, "hemisphereLightStrength",
        values.lights.hemisphereLightStrength, 0.0f, 2.0f);
    values.lights.environmentReflectionStrength = ReadNumber(
        lights, "environmentReflectionStrength",
        values.lights.environmentReflectionStrength, 0.0f, 2.0f);
    values.lights.toonEnabled =
        ReadBool(lights, "toonEnabled", values.lights.toonEnabled);
    values.lights.toonSteps = static_cast<int>(ReadNumber(
        lights, "toonSteps",
        static_cast<float>(values.lights.toonSteps), 2.0f, 5.0f));
    values.lights.toonStrength = ReadNumber(
        lights, "toonStrength", values.lights.toonStrength, 0.0f, 1.0f);
    values.lights.toonOutlineWidth = ReadNumber(
        lights, "toonOutlineWidth", values.lights.toonOutlineWidth,
        0.0f, 3.0f);
    values.lights.toonOutlineColor =
        ReadColor(lights, "toonOutlineColor", values.lights.toonOutlineColor);
    // トゥーン設定の正は tuning.json の lights だけに置く。
    // options.json 側では上書きしないため、エディタの値がそのまま効く。
    values.lights.toonShaderEnabled = ReadBool(
        lights, "toonShaderEnabled", values.lights.toonShaderEnabled);
    values.lights.toonShadeBrightness = ReadNumber(
        lights, "toonShadeBrightness",
        values.lights.toonShadeBrightness, 0.05f, 1.0f);
    values.lights.toonMaxBrightness = ReadNumber(
        lights, "toonMaxBrightness", values.lights.toonMaxBrightness,
        0.5f, 1.2f);
    values.lights.hairHighlightStrength = ReadNumber(
        lights, "hairHighlightStrength",
        values.lights.hairHighlightStrength, 0.0f, 1.5f);
    values.lights.eyeGlowStrength = ReadNumber(
        lights, "eyeGlowStrength", values.lights.eyeGlowStrength,
        0.0f, 1.5f);
    values.lights.skinWarmth = ReadNumber(
        lights, "skinWarmth", values.lights.skinWarmth, 0.0f, 1.0f);
    values.lights.clothSoftness = ReadNumber(
        lights, "clothSoftness", values.lights.clothSoftness, 0.0f, 1.0f);
    values.lights.toonShadowSoftness = ReadNumber(
        lights, "toonShadowSoftness", values.lights.toonShadowSoftness,
        0.0f, 0.5f);
    values.lights.materialMetalness = ReadNumber(
        lights, "materialMetalness", values.lights.materialMetalness,
        0.0f, 1.0f);

    const JsonValue* spawnPoints = FindChild(&root, "spawnPoints");
    if (spawnPoints != nullptr &&
        spawnPoints->type == JsonValue::Type::Array) {
        std::vector<TuningVector3> points;
        for (const JsonValue& item : spawnPoints->array) {
            if (points.size() >= 32 || item.type != JsonValue::Type::Object) {
                continue;
            }
            TuningVector3 point;
            point.x = ReadNumber(&item, "x", 0.0f, -60.0f, 60.0f);
            point.y = ReadNumber(&item, "y", 0.0f, 0.0f, 20.0f);
            point.z = ReadNumber(&item, "z", 0.0f, -60.0f, 60.0f);
            points.push_back(point);
        }
        if (!points.empty()) {
            values.spawnPoints = points;
        }
    }

    const JsonValue* waves = FindChild(&root, "waves");
    if (waves != nullptr && waves->type == JsonValue::Type::Array) {
        std::vector<WaveTuning> waveValues;
        for (const JsonValue& item : waves->array) {
            if (waveValues.size() >= 10 ||
                item.type != JsonValue::Type::Object) {
                continue;
            }
            WaveTuning wave;
            wave.meleeCount = static_cast<int>(
                ReadNumber(&item, "meleeCount", 0.0f, 0.0f, 50.0f));
            wave.shooterCount = static_cast<int>(
                ReadNumber(&item, "shooterCount", 0.0f, 0.0f, 50.0f));
            wave.heavyCount = static_cast<int>(
                ReadNumber(&item, "heavyCount", 0.0f, 0.0f, 50.0f));
            wave.shieldCount = static_cast<int>(
                ReadNumber(&item, "shieldCount", -1.0f, -1.0f, 50.0f));
            wave.bossCount = static_cast<int>(
                ReadNumber(&item, "bossCount", -1.0f, -1.0f, 1.0f));
            if (wave.meleeCount + wave.shooterCount + wave.heavyCount +
                    std::max(0, wave.shieldCount) +
                    std::max(0, wave.bossCount) >
                0) {
                waveValues.push_back(wave);
            }
        }
        if (!waveValues.empty()) {
            values.waves = waveValues;
        }
    }
    const JsonValue* ui = FindChild(&root, "ui");
    values.ui.fontScale =
        ReadNumber(ui, "fontScale", values.ui.fontScale, 0.3f, 3.0f);
    values.ui.panelCornerCut = ReadNumber(
        ui, "panelCornerCut", values.ui.panelCornerCut, 0.0f, 4.0f);
    values.ui.panelEdgeStrength = ReadNumber(
        ui, "panelEdgeStrength", values.ui.panelEdgeStrength, 0.0f, 4.0f);
    values.ui.vignetteStrength = ReadNumber(
        ui, "vignetteStrength", values.ui.vignetteStrength, 0.0f, 4.0f);
    values.ui.lowHitPointEdgeStrength =
        ReadNumber(ui, "lowHitPointEdgeStrength",
                   values.ui.lowHitPointEdgeStrength, 0.0f, 4.0f);
    values.ui.fontFamily = ReadString(ui, "fontFamily", values.ui.fontFamily);
    values.ui.fontFilePath =
        ReadString(ui, "fontFilePath", values.ui.fontFilePath);
    values.ui.fontFileFamily =
        ReadString(ui, "fontFileFamily", values.ui.fontFileFamily);
    values.ui.keyIconHeightScale = ReadNumber(
        ui, "keyIconHeightScale", values.ui.keyIconHeightScale, 0.3f, 3.0f);
    values.ui.tutorialGuideSeconds = ReadNumber(
        ui, "tutorialGuideSeconds", values.ui.tutorialGuideSeconds, 0.5f,
        10.0f);
    values.ui.tutorialGuideScale = ReadNumber(
        ui, "tutorialGuideScale", values.ui.tutorialGuideScale, 0.5f, 2.0f);
    values.ui.showCoinThrowCount = ReadBool(
        ui, "showCoinThrowCount", values.ui.showCoinThrowCount);
    values.ui.coinThrowCountScale = ReadNumber(
        ui, "coinThrowCountScale", values.ui.coinThrowCountScale, 0.5f,
        1.5f);
    values.ui.showOccludedOutline = ReadBool(
        ui, "showOccludedOutline", values.ui.showOccludedOutline);
    values.ui.occludedOutlineStrength = ReadNumber(
        ui, "occludedOutlineStrength", values.ui.occludedOutlineStrength,
        0.0f, 2.0f);
    values.ui.occludedEnemyColor = ReadColor(
        ui, "occludedEnemyColor", values.ui.occludedEnemyColor);
    values.ui.occludedPlayerColor = ReadColor(
        ui, "occludedPlayerColor", values.ui.occludedPlayerColor);
    if (const JsonValue* keyIcons = FindChild(ui, "keyIcons");
        keyIcons != nullptr &&
        keyIcons->type == JsonValue::Type::Object) {
        values.ui.keyIconPaths.clear();
        for (const auto& [iconId, iconPath] : keyIcons->object) {
            if (iconPath.type == JsonValue::Type::String &&
                !iconPath.string.empty()) {
                values.ui.keyIconPaths[iconId] = iconPath.string;
            }
        }
    }
    if (const JsonValue* resultImages = FindChild(ui, "resultImages");
        resultImages != nullptr &&
        resultImages->type == JsonValue::Type::Object) {
        values.ui.resultImagePaths.clear();
        for (const auto& [imageId, imagePath] : resultImages->object) {
            if (imagePath.type == JsonValue::Type::String &&
                !imagePath.string.empty()) {
                values.ui.resultImagePaths[imageId] = imagePath.string;
            }
        }
    }
    if (const JsonValue* framing = FindChild(ui, "resultImageFraming");
        framing != nullptr &&
        framing->type == JsonValue::Type::Object) {
        values.ui.resultImageFraming.clear();
        for (const auto& [imageId, imageFraming] : framing->object) {
            if (imageFraming.type != JsonValue::Type::Object) {
                continue;
            }
            ResultImageFraming valuesForImage;
            valuesForImage.offsetX = ReadNumber(
                &imageFraming, "offsetX", valuesForImage.offsetX,
                -1.0f, 1.0f);
            valuesForImage.offsetY = ReadNumber(
                &imageFraming, "offsetY", valuesForImage.offsetY,
                -1.0f, 1.0f);
            valuesForImage.scale = ReadNumber(
                &imageFraming, "scale", valuesForImage.scale,
                0.25f, 4.0f);
            values.ui.resultImageFraming[imageId] = valuesForImage;
        }
    }
    const auto readFontGroup = [&ui](const char* key,
                                     FontGroupTuning& group) {
        const JsonValue* child = FindChild(ui, key);
        group.fontFamily = ReadString(child, "fontFamily", group.fontFamily);
        group.sizeScale =
            ReadNumber(child, "sizeScale", group.sizeScale, 0.3f, 3.0f);
        group.thicknessScale = ReadNumber(
            child, "thicknessScale", group.thicknessScale, 0.1f, 4.0f);
        group.outlineWidth =
            ReadNumber(child, "outlineWidth", group.outlineWidth, 0.0f, 8.0f);
        group.outlineColor =
            ReadColor(child, "outlineColor", group.outlineColor);
        group.hasShadow = ReadBool(child, "hasShadow", group.hasShadow);
    };
    readFontGroup("headingFont", values.ui.headingFont);
    readFontGroup("hudFont", values.ui.hudFont);
    readFontGroup("numbersFont", values.ui.numbersFont);
    readFontGroup("captionFont", values.ui.captionFont);
    const JsonValue* uiElements = FindChild(ui, "elements");
    const auto readUiElement = [&uiElements](const char* key,
                                             UiElementTuning& element) {
        const JsonValue* child = FindChild(uiElements, key);
        element.isVisible = ReadBool(child, "visible", element.isVisible);
        element.offsetX =
            ReadNumber(child, "offsetX", element.offsetX, -1280.0f, 1280.0f);
        element.offsetY =
            ReadNumber(child, "offsetY", element.offsetY, -720.0f, 720.0f);
        element.scale = ReadNumber(child, "scale", element.scale, 0.1f, 4.0f);
        element.opacity =
            ReadNumber(child, "opacity", element.opacity, 0.0f, 1.0f);
        element.baseColor = ReadColor(child, "baseColor", element.baseColor);
        element.accentColor =
            ReadColor(child, "accentColor", element.accentColor);
        element.fontFamily =
            ReadString(child, "fontFamily", element.fontFamily);
        element.fontSizeScale = ReadNumber(
            child, "fontSizeScale", element.fontSizeScale, 0.3f, 3.0f);
    };
    readUiElement("hitPointBar", values.ui.hitPointBar);
    readUiElement("coinStock", values.ui.coinStock);
    readUiElement("waveDisplay", values.ui.waveDisplay);
    readUiElement("enemyCount", values.ui.enemyCount);
    readUiElement("styleRank", values.ui.styleRank);
    readUiElement("combo", values.ui.combo);
    readUiElement("crosshair", values.ui.crosshair);
    readUiElement("justDisplay", values.ui.justDisplay);
    readUiElement("waveBanner", values.ui.waveBanner);
    readUiElement("controlHint", values.ui.controlHint);
    readUiElement("result", values.ui.result);
    readUiElement("title", values.ui.title);

    const JsonValue* title = FindChild(&root, "title");
    values.title.useClassicTitle =
        ReadBool(title, "useClassicTitle", values.title.useClassicTitle);
    values.title.accentLightStrength = ReadNumber(
        title, "accentLightStrength", values.title.accentLightStrength,
        0.0f, 2.0f);
    values.title.showSubtitle =
        ReadBool(title, "showSubtitle", values.title.showSubtitle);
    values.title.subtitleText =
        ReadString(title, "subtitleText", values.title.subtitleText);
    values.title.logoPath = ReadString(title, "logoPath", values.title.logoPath);
    values.title.selectionImagePath = ReadString(
        title, "selectionImagePath", values.title.selectionImagePath);
    values.title.logoOffsetX =
        ReadNumber(title, "logoOffsetX", values.title.logoOffsetX, -640.0f, 640.0f);
    values.title.logoOffsetY =
        ReadNumber(title, "logoOffsetY", values.title.logoOffsetY, -360.0f, 360.0f);
    values.title.logoScale =
        ReadNumber(title, "logoScale", values.title.logoScale, 0.1f, 4.0f);
    values.title.logoOpacity =
        ReadNumber(title, "logoOpacity", values.title.logoOpacity, 0.0f, 1.0f);
    values.title.introSeconds =
        ReadNumber(title, "introSeconds", values.title.introSeconds, 0.1f, 30.0f);
    values.title.introSkippable =
        ReadBool(title, "introSkippable", values.title.introSkippable);
    values.title.bootLogoEnabled =
        ReadBool(title, "bootLogoEnabled", values.title.bootLogoEnabled);
    values.title.bootLogoSeconds = ReadNumber(
        title, "bootLogoSeconds", values.title.bootLogoSeconds, 0.5f, 6.0f);
    values.title.cameraOrbitSpeed = ReadNumber(
        title, "cameraOrbitSpeed", values.title.cameraOrbitSpeed, -2.0f, 2.0f);
    values.title.cameraDistanceScale = ReadNumber(
        title, "cameraDistanceScale", values.title.cameraDistanceScale, 0.2f, 4.0f);
    values.title.cameraHeightScale = ReadNumber(
        title, "cameraHeightScale", values.title.cameraHeightScale, 0.0f, 4.0f);
    values.title.particleCount = static_cast<int>(ReadNumber(
        title, "particleCount", static_cast<float>(values.title.particleCount),
        0.0f, 160.0f));
    values.title.menuOffsetX =
        ReadNumber(title, "menuOffsetX", values.title.menuOffsetX, -640.0f, 640.0f);
    values.title.menuOffsetY =
        ReadNumber(title, "menuOffsetY", values.title.menuOffsetY, -360.0f, 360.0f);
    values.title.menuTextScale =
        ReadNumber(title, "menuTextScale", values.title.menuTextScale, 0.3f, 3.0f);
    values.title.menuColor = ReadColor(title, "menuColor", values.title.menuColor);
    values.title.menuSelectedColor =
        ReadColor(title, "menuSelectedColor", values.title.menuSelectedColor);
    values.title.transitionSeconds = ReadNumber(
        title, "transitionSeconds", values.title.transitionSeconds, 0.05f, 5.0f);
    values.title.rushWaveCount = static_cast<int>(ReadNumber(
        title, "rushWaveCount", static_cast<float>(values.title.rushWaveCount),
        1.0f, 20.0f));
    values.title.rushEnemyScale = ReadNumber(
        title, "rushEnemyScale", values.title.rushEnemyScale, 0.1f, 5.0f);
    values.title.rushTimeLimitSeconds = ReadNumber(
        title, "rushTimeLimitSeconds", values.title.rushTimeLimitSeconds,
        10.0f, 3600.0f);
    values.title.rushScoreScale = ReadNumber(
        title, "rushScoreScale", values.title.rushScoreScale, 0.0f, 20.0f);

    const JsonValue* loading = FindChild(&root, "loading");
    values.loading.progressOffsetX = ReadNumber(
        loading, "progressOffsetX", values.loading.progressOffsetX, -640.0f, 640.0f);
    values.loading.progressOffsetY = ReadNumber(
        loading, "progressOffsetY", values.loading.progressOffsetY, -360.0f, 360.0f);
    values.loading.progressWidthScale = ReadNumber(
        loading, "progressWidthScale", values.loading.progressWidthScale, 0.1f, 3.0f);
    values.loading.progressHeightScale = ReadNumber(
        loading, "progressHeightScale", values.loading.progressHeightScale, 0.1f, 5.0f);
    values.loading.progressColor =
        ReadColor(loading, "progressColor", values.loading.progressColor);
    values.loading.showTips = ReadBool(loading, "showTips", values.loading.showTips);
    values.loading.minimumSeconds = ReadNumber(
        loading, "minimumSeconds", values.loading.minimumSeconds, 0.0f, 30.0f);
    values.loading.stallTimeoutSeconds = ReadNumber(
        loading, "stallTimeoutSeconds", values.loading.stallTimeoutSeconds,
        0.5f, 60.0f);
    values.loading.itemTimeoutSeconds = ReadNumber(
        loading, "itemTimeoutSeconds", values.loading.itemTimeoutSeconds,
        0.5f, 120.0f);
    values.loading.absoluteTimeoutSeconds = ReadNumber(
        loading, "absoluteTimeoutSeconds", values.loading.absoluteTimeoutSeconds,
        1.0f, 180.0f);

    const JsonValue* gameplay = FindChild(&root, "gameplay");
    values.gameplay.stylePointScale = ReadNumber(
        gameplay, "stylePointScale", values.gameplay.stylePointScale,
        0.0f, 10.0f);
    values.gameplay.enemyHitPointScale = ReadNumber(
        gameplay, "enemyHitPointScale", values.gameplay.enemyHitPointScale,
        0.1f, 10.0f);
    values.gameplay.enemyDamageScale = ReadNumber(
        gameplay, "enemyDamageScale", values.gameplay.enemyDamageScale,
        0.0f, 10.0f);
    values.gameplay.playerDamageScale = ReadNumber(
        gameplay, "playerDamageScale", values.gameplay.playerDamageScale,
        0.0f, 10.0f);
    values.gameplay.scorePerDefeat = static_cast<int>(ReadNumber(
        gameplay, "scorePerDefeat",
        static_cast<float>(values.gameplay.scorePerDefeat), 0.0f, 100000.0f));
    values.gameplay.scorePerJust = static_cast<int>(ReadNumber(
        gameplay, "scorePerJust",
        static_cast<float>(values.gameplay.scorePerJust), 0.0f, 100000.0f));
    values.gameplay.scorePerCombo = static_cast<int>(ReadNumber(
        gameplay, "scorePerCombo",
        static_cast<float>(values.gameplay.scorePerCombo), 0.0f, 100000.0f));
    values.gameplay.hitStopScale = ReadNumber(
        gameplay, "hitStopScale", values.gameplay.hitStopScale, 0.0f, 3.0f);
    values.gameplay.shakeScale = ReadNumber(
        gameplay, "shakeScale", values.gameplay.shakeScale, 0.0f, 3.0f);
    values.gameplay.impactFeedbackScale = ReadNumber(
        gameplay, "impactFeedbackScale",
        values.gameplay.impactFeedbackScale, 0.0f, 3.0f);
    values.gameplay.knockbackScale = ReadNumber(
        gameplay, "knockbackScale", values.gameplay.knockbackScale,
        0.0f, 3.0f);
    values.gameplay.killChainWindowSeconds = ReadNumber(
        gameplay, "killChainWindowSeconds",
        values.gameplay.killChainWindowSeconds, 0.5f, 10.0f);
    values.gameplay.shootTriggerThreshold = ReadNumber(
        gameplay, "shootTriggerThreshold",
        values.gameplay.shootTriggerThreshold, 0.5f, 1.0f);
    values.gameplay.footstepVibrationScale = ReadNumber(
        gameplay, "footstepVibrationScale",
        values.gameplay.footstepVibrationScale, 0.0f, 2.0f);
    values.gameplay.coinThrowVibrationScale = ReadNumber(
        gameplay, "coinThrowVibrationScale",
        values.gameplay.coinThrowVibrationScale, 0.0f, 2.0f);
    values.gameplay.triggerStiffness = ReadNumber(
        gameplay, "triggerStiffness",
        values.gameplay.triggerStiffness, 0.0f, 3.0f);
    values.gameplay.vibrationEnabled =
        ReadBool(gameplay, "vibrationEnabled",
                 values.gameplay.vibrationEnabled);
    values.gameplay.vibrationGain = ReadNumber(
        gameplay, "vibrationGain", values.gameplay.vibrationGain,
        0.0f, 2.0f);
    values.gameplay.vibrationPreset =
        ReadString(gameplay, "vibrationPreset",
                   values.gameplay.vibrationPreset);
    values.gameplay.showDebugHud =
        ReadBool(gameplay, "showDebugHud", values.gameplay.showDebugHud);
    values.gameplay.showFps =
        ReadBool(gameplay, "showFps", values.gameplay.showFps);
    values.gameplay.showDebugColliders = ReadBool(
        gameplay, "showDebugColliders",
        values.gameplay.showDebugColliders);
    values.gameplay.enemyTelegraphStrength = ReadNumber(
        gameplay, "enemyTelegraphStrength",
        values.gameplay.enemyTelegraphStrength, 0.0f, 2.0f);

    const JsonValue* shader = FindChild(&root, "shader");
    values.shader.isEnabled =
        ReadBool(shader, "enabled", values.shader.isEnabled);
    values.shader.path = ReadString(shader, "path", values.shader.path);
    values.shader.sourcePath =
        ReadString(shader, "sourcePath", values.shader.sourcePath);
    values.shader.strength =
        ReadNumber(shader, "strength", values.shader.strength, 0.0f, 2.0f);
    values.shader.threshold =
        ReadNumber(shader, "threshold", values.shader.threshold, 0.0f, 1.0f);
    values.shader.vignette =
        ReadNumber(shader, "vignette", values.shader.vignette, 0.0f, 2.0f);
    values.shader.tintColor =
        ReadColor(shader, "tintColor", values.shader.tintColor);
    values.shader.quality = static_cast<int>(ReadNumber(
        shader, "quality", static_cast<float>(values.shader.quality), 0.0f, 2.0f));
    values.shader.resolutionScale =
        ReadNumber(shader, "resolutionScale", values.shader.resolutionScale, 0.125f, 1.0f);
    values.shader.autoQuality =
        ReadBool(shader, "autoQuality", values.shader.autoQuality);
    values.shader.bloomEnabled =
        ReadBool(shader, "bloomEnabled", values.shader.bloomEnabled);
    values.shader.chromaticEnabled =
        ReadBool(shader, "chromaticEnabled", values.shader.chromaticEnabled);
    values.shader.vignetteEnabled =
        ReadBool(shader, "vignetteEnabled", values.shader.vignetteEnabled);
    values.shader.gradeEnabled =
        ReadBool(shader, "gradeEnabled", values.shader.gradeEnabled);
    values.shader.grainEnabled =
        ReadBool(shader, "grainEnabled", values.shader.grainEnabled);
    values.shader.distortionEnabled =
        ReadBool(shader, "distortionEnabled", values.shader.distortionEnabled);
    values.shader.bloomStrength =
        ReadNumber(shader, "bloomStrength", values.shader.bloomStrength, 0.0f, 2.0f);
    values.shader.chromaticStrength =
        ReadNumber(shader, "chromaticStrength", values.shader.chromaticStrength, 0.0f, 4.0f);
    values.shader.saturation =
        ReadNumber(shader, "saturation", values.shader.saturation, 0.0f, 2.0f);
    values.shader.contrast =
        ReadNumber(shader, "contrast", values.shader.contrast, 0.5f, 2.0f);
    values.shader.temperature =
        ReadNumber(shader, "temperature", values.shader.temperature, -1.0f, 1.0f);
    values.shader.grainStrength =
        ReadNumber(shader, "grainStrength", values.shader.grainStrength, 0.0f, 0.5f);
    values.shader.distortionStrength =
        ReadNumber(shader, "distortionStrength", values.shader.distortionStrength, 0.0f, 2.0f);
    values.shader.eventStrength =
        ReadNumber(shader, "eventStrength", values.shader.eventStrength, 0.0f, 2.0f);
    values.shader.justEffectStrength =
        ReadNumber(shader, "justEffectStrength", values.shader.justEffectStrength, 0.0f, 2.0f);
    values.shader.slowMotionEffectStrength =
        ReadNumber(shader, "slowMotionEffectStrength", values.shader.slowMotionEffectStrength, 0.0f, 2.0f);
    values.shader.damageEffectStrength =
        ReadNumber(shader, "damageEffectStrength", values.shader.damageEffectStrength, 0.0f, 2.0f);
    values.shader.styleEffectStrength =
        ReadNumber(shader, "styleEffectStrength", values.shader.styleEffectStrength, 0.0f, 2.0f);
    values.shader.titleEffectStrength =
        ReadNumber(shader, "titleEffectStrength", values.shader.titleEffectStrength, 0.0f, 2.0f);
    values.shader.vfxAmount =
        ReadNumber(shader, "vfxAmount", values.shader.vfxAmount, 0.0f, 2.0f);
    values.shader.vfxTrailStrength = ReadNumber(
        shader, "vfxTrailStrength", values.shader.vfxTrailStrength, 0.0f,
        2.0f);
    values.shader.wipeoutStrength = ReadNumber(
        shader, "wipeoutStrength", values.shader.wipeoutStrength, 0.0f, 2.0f);
    values.shader.wipeoutTextColor =
        ReadColor(shader, "wipeoutTextColor", values.shader.wipeoutTextColor);
    values.shader.wipeoutOutlineColor = ReadColor(
        shader, "wipeoutOutlineColor", values.shader.wipeoutOutlineColor);
    values.shader.toneMappingEnabled = ReadBool(
        shader, "toneMappingEnabled", values.shader.toneMappingEnabled);
    values.shader.exposure =
        ReadNumber(shader, "exposure", values.shader.exposure, 0.25f, 3.0f);
    values.shader.depthOfFieldEnabled = ReadBool(
        shader, "depthOfFieldEnabled", values.shader.depthOfFieldEnabled);
    values.shader.depthOfFieldStrength = ReadNumber(
        shader, "depthOfFieldStrength",
        values.shader.depthOfFieldStrength, 0.0f, 2.0f);
    values.shader.motionBlurEnabled = ReadBool(
        shader, "motionBlurEnabled", values.shader.motionBlurEnabled);
    values.shader.motionBlurStrength = ReadNumber(
        shader, "motionBlurStrength", values.shader.motionBlurStrength,
        0.0f, 2.0f);
    values.shader.justInvertStrength = ReadNumber(
        shader, "justInvertStrength", values.shader.justInvertStrength,
        0.0f, 2.0f);
    values.shader.sharpenStrength = ReadNumber(
        shader, "sharpenStrength", values.shader.sharpenStrength,
        0.0f, 2.0f);
    values.shader.splitToneStrength = ReadNumber(
        shader, "splitToneStrength", values.shader.splitToneStrength,
        0.0f, 2.0f);
    values.shader.antiAliasingSamples = static_cast<int>(ReadNumber(
        shader, "antiAliasingSamples",
        static_cast<float>(values.shader.antiAliasingSamples), 0.0f, 8.0f));

    const JsonValue* animator = FindChild(&root, "animator");
    values.animator.player = ReadCharacterAnimator(
        animator, "player", values.animator.player);
    values.animator.enemy = ReadCharacterAnimator(
        animator, "enemy", values.animator.enemy);
    // 種類別アニメーターが無い旧設定では敵共通設定をそのまま継ぐ。
    const JsonValue* animatorEnemyTypes =
        FindChild(animator, "enemyTypes");
    values.animator.enemyMelee = ReadCharacterAnimator(
        animatorEnemyTypes, "melee", values.animator.enemy);
    values.animator.enemyShooter = ReadCharacterAnimator(
        animatorEnemyTypes, "shooter", values.animator.enemy);
    values.animator.enemyHeavy = ReadCharacterAnimator(
        animatorEnemyTypes, "heavy", values.animator.enemy);
    values.animator.enemyShield = ReadCharacterAnimator(
        animatorEnemyTypes, "shield", values.animator.enemy);
    values.animator.enemyBoss = ReadCharacterAnimator(
        animatorEnemyTypes, "boss", values.animator.enemy);
    {
        const JsonValue* blendPreview = FindChild(animator, "blendPreview");
        BlendPreviewTuning& preview = values.animator.blendPreview;
        preview.isEnabled =
            ReadBool(blendPreview, "enabled", preview.isEnabled);
        preview.target =
            ReadString(blendPreview, "target", preview.target);
        preview.fromState =
            ReadString(blendPreview, "fromState", preview.fromState);
        preview.toState =
            ReadString(blendPreview, "toState", preview.toState);
        preview.blendRate = ReadNumber(
            blendPreview, "blendRate", preview.blendRate, 0.0f, 1.0f);
        preview.isPlayTransition = ReadBool(
            blendPreview, "playTransition", preview.isPlayTransition);
    }
    const JsonValue* options = FindChild(&root, "options");
    values.options.masterVolume = ReadNumber(
        options, "masterVolume", values.options.masterVolume, 0.0f, 1.0f);
    values.options.bgmVolume = ReadNumber(
        options, "bgmVolume", values.options.bgmVolume, 0.0f, 1.0f);
    values.options.seVolume = ReadNumber(
        options, "seVolume", values.options.seVolume, 0.0f, 1.0f);
    values.options.keyJump =
        ReadString(options, "keyJump", values.options.keyJump);
    values.options.keyDash =
        ReadString(options, "keyDash", values.options.keyDash);
    values.options.keyCoinThrow =
        ReadString(options, "keyCoinThrow", values.options.keyCoinThrow);
    values.options.keyReload =
        ReadString(options, "keyReload", values.options.keyReload);
    values.options.keyCoinReload =
        ReadString(options, "keyCoinReload", values.options.keyCoinReload);
    values.options.keyLockOn =
        ReadString(options, "keyLockOn", values.options.keyLockOn);
    values.options.padJump = static_cast<int>(ReadNumber(
        options, "padJump", static_cast<float>(values.options.padJump),
        0.0f, 13.0f));
    values.options.padDash = static_cast<int>(ReadNumber(
        options, "padDash", static_cast<float>(values.options.padDash),
        0.0f, 13.0f));
    values.options.padCoinThrow = static_cast<int>(ReadNumber(
        options, "padCoinThrow",
        static_cast<float>(values.options.padCoinThrow), 0.0f, 13.0f));
    values.options.padReload = static_cast<int>(ReadNumber(
        options, "padReload", static_cast<float>(values.options.padReload),
        0.0f, 13.0f));
    values.options.padCoinReload = static_cast<int>(ReadNumber(
        options, "padCoinReload",
        static_cast<float>(values.options.padCoinReload), 0.0f, 13.0f));
    values.options.padLockOn = static_cast<int>(ReadNumber(
        options, "padLockOn", static_cast<float>(values.options.padLockOn),
        0.0f, 13.0f));

    // 旧既定値のまま保存された設定だけ、新しいモデル寸法とカメラへ移す。
    // 1つでも手で変えた値があれば、その設定を尊重して触らない。
    const bool isLegacyScaleAndCamera =
        std::abs(values.player.scale - 0.04f) < 0.000001f &&
        std::abs(values.enemy.melee.scale - 0.04f) < 0.000001f &&
        std::abs(values.enemy.shooter.scale - 0.042f) < 0.000001f &&
        std::abs(values.enemy.heavy.scale - 0.066f) < 0.000001f &&
        std::abs(values.camera.normalDistance - 14.5f) < 0.0001f &&
        std::abs(values.camera.normalHeight - 1.7f) < 0.0001f &&
        std::abs(values.camera.lockOnMinimumDistance - 9.5f) < 0.0001f &&
        std::abs(values.camera.lockOnMaximumDistance - 13.0f) < 0.0001f;
    // 旧既定値12発のままの設定だけ6発へ移す。銃の他項目も既定値の
    // ままであることを条件にし、手で変えた設定は尊重する。
    const bool isLegacyMagazineCapacity =
        values.gun.magazineCapacity == 12 &&
        std::abs(values.gun.reloadSeconds - 1.35f) < 0.0001f &&
        std::abs(values.gun.fireIntervalSeconds - 0.12f) < 0.0001f &&
        std::abs(values.gun.damage - 14.0f) < 0.0001f &&
        std::abs(values.gun.hipSpreadDegrees - 3.2f) < 0.0001f &&
        std::abs(values.gun.aimMinimumSpreadDegrees - 0.12f) < 0.0001f &&
        std::abs(values.gun.recoilStrength - 1.0f) < 0.0001f;
    if (isLegacyMagazineCapacity) {
        values.gun.magazineCapacity = TuningValues{}.gun.magazineCapacity;
    }
    if (isLegacyScaleAndCamera) {
        const TuningValues defaults;
        values.player.scale = defaults.player.scale;
        values.enemy.melee.scale = defaults.enemy.melee.scale;
        values.enemy.shooter.scale = defaults.enemy.shooter.scale;
        values.enemy.heavy.scale = defaults.enemy.heavy.scale;
        values.camera = defaults.camera;
    }
    return values;
}

/// @brief 実行ファイルのあるフォルダ。取得できない場合は空を返す。
std::filesystem::path ExecutableDirectory()
{
#ifdef _WIN32
    std::wstring buffer(32768, L'\0');
    const DWORD length = GetModuleFileNameW(
        nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    if (length == 0 || length >= buffer.size()) {
        return {};
    }
    buffer.resize(length);
    return std::filesystem::path(buffer).parent_path();
#else
    std::error_code error;
    const std::filesystem::path executable =
        std::filesystem::read_symlink("/proc/self/exe", error);
    return error ? std::filesystem::path{} : executable.parent_path();
#endif
}

bool IsRegularFile(const std::filesystem::path& path)
{
    std::error_code error;
    return std::filesystem::is_regular_file(path, error) && !error;
}

} // namespace

std::filesystem::path TuningConfig::FindConfigPath() const
{
    const std::filesystem::path relativePath =
        std::filesystem::path("config") / "tuning.json";
    std::vector<std::filesystem::path> candidates;

    // 実行ファイルの隣を優先し、Visual Studioの出力フォルダから
    // 起動した場合に備えて親フォルダも数段だけたどる。
    std::filesystem::path directory = ExecutableDirectory();
    for (int i = 0; i < 4 && !directory.empty(); ++i) {
        candidates.push_back(directory / relativePath);
        const std::filesystem::path parent = directory.parent_path();
        if (parent == directory) {
            break;
        }
        directory = parent;
    }

    std::error_code error;
    const std::filesystem::path currentDirectory =
        std::filesystem::current_path(error);
    if (!error && !currentDirectory.empty()) {
        candidates.push_back(currentDirectory / relativePath);
    }

    // リポジトリ直下（ソリューションがある場所）の設定を最優先する。
    // 実行ファイル隣に古いコピーが残っていると、エディタで保存した
    // config/tuning.json ではなくそちらを読んでしまい、銃位置などの
    // 変更が反映されないため。
    for (const std::filesystem::path& candidate : candidates) {
        const std::filesystem::path root =
            candidate.parent_path().parent_path();
        if (IsRegularFile(candidate) &&
            (IsRegularFile(root / "Game.sln") ||
             IsRegularFile(root / "ThroallIn.vcxproj"))) {
            return candidate;
        }
    }
    for (const std::filesystem::path& candidate : candidates) {
        if (IsRegularFile(candidate)) {
            return candidate;
        }
    }
    return {};
}

bool TuningConfig::ReloadFromDisk()
{
    if (!hasConfigPath_) {
        configPath_ = FindConfigPath();
        hasConfigPath_ = !configPath_.empty();
        hasWriteTime_ = false;
    }
    if (!hasConfigPath_) {
        values_ = TuningValues{};
        return false;
    }

    std::ifstream input(configPath_, std::ios::binary);
    if (!input) {
        values_ = TuningValues{};
        hasConfigPath_ = false;
        hasWriteTime_ = false;
        return false;
    }
    std::ostringstream buffer;
    buffer << input.rdbuf();
    std::string text = buffer.str();
    // UTF-8 BOMが付いていても読めるようにする。
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }

    JsonValue root;
    JsonParser parser(text);
    if (!parser.Parse(root) || root.type != JsonValue::Type::Object) {
        DebugLog::Write("TuningConfig: 設定を読めないため既定値を使う\n");
        values_ = TuningValues{};
        return false;
    }
    values_ = ValuesFromJson(root);
    // ゲーム中オプションの保存（config/options.json）を上へ重ねる。
    {
        const std::filesystem::path optionsPath =
            configPath_.parent_path() / "options.json";
        std::ifstream optionsInput(optionsPath, std::ios::binary);
        if (optionsInput) {
            std::ostringstream optionsBuffer;
            optionsBuffer << optionsInput.rdbuf();
            std::string optionsText = optionsBuffer.str();
            if (optionsText.size() >= 3 &&
                static_cast<unsigned char>(optionsText[0]) == 0xEF &&
                static_cast<unsigned char>(optionsText[1]) == 0xBB &&
                static_cast<unsigned char>(optionsText[2]) == 0xBF) {
                optionsText.erase(0, 3);
            }
            JsonValue optionsRoot;
            JsonParser optionsParser(optionsText);
            if (optionsParser.Parse(optionsRoot) &&
                optionsRoot.type == JsonValue::Type::Object) {
                const TuningValues saved = ValuesFromJson(optionsRoot);
                const JsonValue* savedOptions =
                    FindChild(&optionsRoot, "options");
                if (savedOptions != nullptr) {
                    values_.options = saved.options;
                }
                if (FindChild(&optionsRoot, "gameplay") != nullptr) {
                    values_.gameplay.vibrationEnabled =
                        saved.gameplay.vibrationEnabled;
                    values_.gameplay.triggerStiffness =
                        saved.gameplay.triggerStiffness;
                }
                if (FindChild(&optionsRoot, "camera") != nullptr) {
                    values_.camera.mouseSensitivity =
                        saved.camera.mouseSensitivity;
                    values_.camera.stickYawSpeed =
                        saved.camera.stickYawSpeed;
                    values_.camera.stickPitchSpeed =
                        saved.camera.stickPitchSpeed;
                }
                if (FindChild(&optionsRoot, "lights") != nullptr) {
                    values_.lights.brightness = saved.lights.brightness;
                }
                if (FindChild(&optionsRoot, "shader") != nullptr) {
                    values_.shader.motionBlurStrength =
                        saved.shader.motionBlurStrength;
                    values_.shader.bloomStrength =
                        saved.shader.bloomStrength;
                    values_.shader.depthOfFieldStrength =
                        saved.shader.depthOfFieldStrength;
                    values_.shader.vfxAmount = saved.shader.vfxAmount;
                }
            }
        }
    }
    DebugLog::Write(
        "TuningConfig: 読み込み path=%s brightness=%.2f shadow=%.2f "
        "ambient=%.2f\n",
        configPath_.string().c_str(), values_.lights.brightness,
        values_.lights.shadowStrength, values_.lights.ambientIntensity);

    std::error_code error;
    const std::filesystem::file_time_type writeTime =
        std::filesystem::last_write_time(configPath_, error);
    if (!error) {
        lastWriteTime_ = writeTime;
        hasWriteTime_ = true;
    }
    return true;
}

void TuningConfig::SaveOptions() const
{
    std::filesystem::path optionsPath =
        std::filesystem::path("config") / "options.json";
    if (hasConfigPath_) {
        optionsPath = configPath_.parent_path() / "options.json";
    }
    std::error_code error;
    std::filesystem::create_directories(optionsPath.parent_path(), error);
    std::ofstream output(optionsPath, std::ios::binary | std::ios::trunc);
    if (!output) {
        return;
    }
    const OptionsTuning& o = values_.options;
    output << "{\n  \"options\": {\n"
           << "    \"masterVolume\": " << o.masterVolume << ",\n"
           << "    \"bgmVolume\": " << o.bgmVolume << ",\n"
           << "    \"seVolume\": " << o.seVolume << ",\n"
           << "    \"keyJump\": \"" << o.keyJump << "\",\n"
           << "    \"keyDash\": \"" << o.keyDash << "\",\n"
           << "    \"keyCoinThrow\": \"" << o.keyCoinThrow << "\",\n"
           << "    \"keyReload\": \"" << o.keyReload << "\",\n"
           << "    \"keyCoinReload\": \"" << o.keyCoinReload << "\",\n"
           << "    \"keyLockOn\": \"" << o.keyLockOn << "\",\n"
           << "    \"padJump\": " << o.padJump << ",\n"
           << "    \"padDash\": " << o.padDash << ",\n"
           << "    \"padCoinThrow\": " << o.padCoinThrow << ",\n"
           << "    \"padReload\": " << o.padReload << ",\n"
           << "    \"padCoinReload\": " << o.padCoinReload << ",\n"
           << "    \"padLockOn\": " << o.padLockOn << "\n  },\n"
           << "  \"gameplay\": { \"vibrationEnabled\": "
           << (values_.gameplay.vibrationEnabled ? "true" : "false")
           << ", \"triggerStiffness\": "
           << values_.gameplay.triggerStiffness << " },\n"
           << "  \"camera\": { \"mouseSensitivity\": "
           << values_.camera.mouseSensitivity
           << ", \"stickYawSpeed\": " << values_.camera.stickYawSpeed
           << ", \"stickPitchSpeed\": " << values_.camera.stickPitchSpeed
           << " },\n"
           << "  \"lights\": { \"brightness\": "
           << values_.lights.brightness << " },\n"
           << "  \"shader\": { \"motionBlurStrength\": "
           << values_.shader.motionBlurStrength
           << ", \"bloomStrength\": " << values_.shader.bloomStrength
           << ", \"depthOfFieldStrength\": "
           << values_.shader.depthOfFieldStrength
           << ", \"vfxAmount\": " << values_.shader.vfxAmount
           << " }\n}\n";
}

std::string TuningConfig::ResolveAssetPath(const std::string& path) const
{
    if (path.empty() || !hasConfigPath_) {
        return path;
    }
    try {
        const std::filesystem::path relative =
            std::filesystem::u8path(path);
        if (relative.is_absolute()) {
            return path;
        }
        // そのまま開ける場合は作業フォルダ基準を優先する。
        std::ifstream direct(path, std::ios::binary);
        if (direct.good()) {
            return path;
        }
        // config/tuning.json の2つ上（リポジトリ直下）基準で探す。
        const std::filesystem::path candidate =
            configPath_.parent_path().parent_path() / relative;
        if (IsRegularFile(candidate)) {
            return candidate.string();
        }
    } catch (...) {
        // 変換できないパスでも終了させず、元のパスで試す。
    }
    return path;
}

void TuningConfig::Load()
{
    values_ = TuningValues{};
    hasConfigPath_ = false;
    hasWriteTime_ = false;
    reloadTimerSeconds_ = 0.0f;
    ReloadFromDisk();
}

void TuningConfig::UpdateHotReload(float deltaTime)
{
    reloadTimerSeconds_ += std::max(0.0f, deltaTime);
    if (reloadTimerSeconds_ < 0.5f) {
        return;
    }
    reloadTimerSeconds_ = 0.0f;

    if (!hasConfigPath_) {
        // 起動後に設定ファイルが作られた場合も拾えるようにする。
        ReloadFromDisk();
        return;
    }
    std::error_code error;
    const std::filesystem::file_time_type writeTime =
        std::filesystem::last_write_time(configPath_, error);
    if (error) {
        values_ = TuningValues{};
        hasConfigPath_ = false;
        hasWriteTime_ = false;
        return;
    }
    if (!hasWriteTime_ || writeTime != lastWriteTime_) {
        ReloadFromDisk();
    }
}
