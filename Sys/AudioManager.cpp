/// @file AudioManager.cpp
/// @brief PCM合成によるBGM・効果音の生成と再生。

#include "AudioManager.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "DebugLog.h"
#include "DxLib.h"
#include "TuningConfig.h"
#include "VoiceAudioData.h"

namespace {

constexpr int kSampleRate = 44100;
constexpr int kChannelCount = 2;
constexpr float kPi = 3.14159265358979323846f;
/// @brief BGMのテンポ。ハードベースらしい速さにする。
constexpr float kMusicTempoBpm = 152.0f;
constexpr int kMusicBarCount = 8;
constexpr int kBeatsPerBar = 4;

/// @brief ステレオPCMバッファ。左右交互に格納する。
using PcmBuffer = std::vector<float>;

/// @brief 決定的な疑似乱数。ノイズ合成にだけ使う。
float RandomNoise(std::uint32_t& state)
{
    state = state * 1664525u + 1013904223u;
    return static_cast<float>((state >> 9) & 0x7FFFFFu) / 4194303.5f - 1.0f;
}

/// @brief 指定秒数分の無音バッファを作る。
PcmBuffer MakeBuffer(float durationSeconds)
{
    const size_t frameCount =
        static_cast<size_t>(std::max(0.01f, durationSeconds) * kSampleRate);
    return PcmBuffer(frameCount * kChannelCount, 0.0f);
}

/// @brief 1サンプルを左右へ加算する。範囲外は捨てる。
void AddSample(PcmBuffer& buffer, size_t frame, float left, float right)
{
    const size_t index = frame * kChannelCount;
    if (index + 1 >= buffer.size()) {
        return;
    }
    buffer[index] += left;
    buffer[index + 1] += right;
}

/// @brief パンに応じた左右ゲインを求める。panは-1.0（左）〜1.0（右）。
void PanGains(float pan, float& leftGain, float& rightGain)
{
    const float clampedPan = std::clamp(pan, -1.0f, 1.0f);
    const float angle = (clampedPan + 1.0f) * kPi * 0.25f;
    leftGain = std::cos(angle);
    rightGain = std::sin(angle);
}

/// @brief 音の立ち上がりと減衰を表す包絡線。
/// @param rate 音全体に対する経過割合（0.0〜1.0）。
/// @param attackRate 立ち上がりに使う割合。
/// @param decayPower 減衰の鋭さ。大きいほど早く消える。
float Envelope(float rate, float attackRate, float decayPower)
{
    if (rate < 0.0f || rate > 1.0f) {
        return 0.0f;
    }
    const float attack = attackRate > 0.0f
                             ? std::clamp(rate / attackRate, 0.0f, 1.0f)
                             : 1.0f;
    const float decay = std::pow(1.0f - rate, decayPower);
    return attack * decay;
}

/// @brief 波形の種類。
enum class Waveform {
    Sine,
    Triangle,
    SoftSquare,
    SoftSaw,
};

/// @brief 位相（周期単位）から波形値を求める。高調波は控えめにする。
float WaveValue(Waveform waveform, float phase)
{
    const float cycle = phase - std::floor(phase);
    const float sine = std::sin(cycle * kPi * 2.0f);
    switch (waveform) {
    case Waveform::Sine:
        return sine;
    case Waveform::Triangle:
        return 2.0f * std::abs(2.0f * cycle - 1.0f) - 1.0f;
    case Waveform::SoftSquare:
        // tanhで角を丸め、耳に刺さる高域を抑える。
        return std::tanh(2.2f * sine) * 0.82f;
    case Waveform::SoftSaw: {
        const float saw = 2.0f * cycle - 1.0f;
        return std::tanh(1.5f * saw + 0.35f * sine) * 0.78f;
    }
    }
    return sine;
}

/// @brief 単音をバッファへ加算する。周波数は開始から終了へ滑らかに移る。
void AddTone(PcmBuffer& buffer, float startSeconds, float durationSeconds,
             float startFrequency, float endFrequency, float volume,
             Waveform waveform, float pan = 0.0f, float attackRate = 0.01f,
             float decayPower = 1.6f)
{
    const size_t startFrame =
        static_cast<size_t>(std::max(0.0f, startSeconds) * kSampleRate);
    const size_t frameCount =
        static_cast<size_t>(std::max(0.005f, durationSeconds) * kSampleRate);
    float leftGain = 0.0f;
    float rightGain = 0.0f;
    PanGains(pan, leftGain, rightGain);

    float phase = 0.0f;
    for (size_t i = 0; i < frameCount; ++i) {
        const float rate = static_cast<float>(i) / static_cast<float>(frameCount);
        // 周波数は対数的に移し、音程の変化を自然にする。
        const float frequency =
            startFrequency *
            std::pow(std::max(0.01f, endFrequency / startFrequency), rate);
        phase += frequency / kSampleRate;
        const float value = WaveValue(waveform, phase) * volume *
                            Envelope(rate, attackRate, decayPower);
        AddSample(buffer, startFrame + i, value * leftGain, value * rightGain);
    }
}

/// @brief フィルターを通したノイズを加算する。
/// @param lowPassRate 1サンプルあたりの追従率。小さいほどこもる。
/// @param highPassAmount 低域を取り除く強さ（0.0〜1.0）。
void AddNoise(PcmBuffer& buffer, float startSeconds, float durationSeconds,
              float volume, float lowPassRate, float highPassAmount,
              float pan, std::uint32_t& noiseState, float decayPower = 2.0f)
{
    const size_t startFrame =
        static_cast<size_t>(std::max(0.0f, startSeconds) * kSampleRate);
    const size_t frameCount =
        static_cast<size_t>(std::max(0.005f, durationSeconds) * kSampleRate);
    float leftGain = 0.0f;
    float rightGain = 0.0f;
    PanGains(pan, leftGain, rightGain);

    float lowPassed = 0.0f;
    float slowAverage = 0.0f;
    for (size_t i = 0; i < frameCount; ++i) {
        const float rate = static_cast<float>(i) / static_cast<float>(frameCount);
        const float raw = RandomNoise(noiseState);
        lowPassed += (raw - lowPassed) * std::clamp(lowPassRate, 0.001f, 1.0f);
        slowAverage += (lowPassed - slowAverage) * 0.012f;
        const float filtered =
            lowPassed - slowAverage * std::clamp(highPassAmount, 0.0f, 1.0f);
        const float value = filtered * volume * Envelope(rate, 0.004f, decayPower);
        AddSample(buffer, startFrame + i, value * leftGain, value * rightGain);
    }
}

/// @brief キックドラム。音程が急落する低音と、短いクリックで作る。
void AddKick(PcmBuffer& buffer, float startSeconds, float volume,
             std::uint32_t& noiseState)
{
    AddTone(buffer, startSeconds, 0.24f, 150.0f, 43.0f, volume,
            Waveform::Sine, 0.0f, 0.002f, 2.4f);
    AddTone(buffer, startSeconds, 0.10f, 92.0f, 46.0f, volume * 0.45f,
            Waveform::Triangle, 0.0f, 0.002f, 2.0f);
    AddNoise(buffer, startSeconds, 0.018f, volume * 0.16f, 0.45f, 0.7f, 0.0f,
             noiseState, 3.0f);
}

/// @brief ドンクベース。歪ませた低音に、短いピッチの跳ねを付ける。
void AddDonkBass(PcmBuffer& buffer, float startSeconds, float durationSeconds,
                 float frequency, float volume, bool isThin)
{
    const size_t startFrame =
        static_cast<size_t>(std::max(0.0f, startSeconds) * kSampleRate);
    const size_t frameCount =
        static_cast<size_t>(durationSeconds * kSampleRate);
    float phase = 0.0f;
    float lowPassed = 0.0f;
    for (size_t i = 0; i < frameCount; ++i) {
        const float rate = static_cast<float>(i) / static_cast<float>(frameCount);
        // 頭だけ音程を高くし、ドンク特有の跳ねる質感にする。
        const float pitchRate = 1.0f + 0.55f * std::exp(-rate * 14.0f);
        phase += frequency * pitchRate / kSampleRate;
        const float fundamental = std::sin(phase * kPi * 2.0f);
        const float harmonic = std::sin(phase * kPi * 4.0f) * 0.38f;
        const float fifth = std::sin(phase * kPi * 6.0f) * 0.16f;
        float value = std::tanh(1.9f * (fundamental + harmonic + fifth));
        // タイトル側は低域だけを残し、薄く聞こえるようにする。
        lowPassed += (value - lowPassed) * (isThin ? 0.045f : 0.32f);
        value = isThin ? lowPassed : value * 0.72f + lowPassed * 0.28f;
        value *= volume * Envelope(rate, 0.006f, 1.15f);
        AddSample(buffer, startFrame + i, value * 0.72f, value * 0.72f);
    }
}

/// @brief 金属的な響き。非整数倍の高調波を重ねる。
void AddMetallic(PcmBuffer& buffer, float startSeconds, float durationSeconds,
                 float baseFrequency, float volume, float pan)
{
    constexpr std::array<float, 5> kRatios = {1.0f, 2.76f, 5.40f, 8.93f, 13.34f};
    constexpr std::array<float, 5> kGains = {1.0f, 0.55f, 0.32f, 0.16f, 0.07f};
    for (size_t i = 0; i < kRatios.size(); ++i) {
        const float frequency = baseFrequency * kRatios[i];
        if (frequency > 12000.0f) {
            continue;
        }
        AddTone(buffer, startSeconds, durationSeconds * (1.0f - 0.12f * i),
                frequency, frequency * 0.995f, volume * kGains[i],
                Waveform::Sine, pan, 0.002f, 2.2f + 0.5f * static_cast<float>(i));
    }
}

/// @brief バッファ全体へ1次ローパスを掛ける。
void ApplyLowPass(PcmBuffer& buffer, float rate)
{
    float leftState = 0.0f;
    float rightState = 0.0f;
    for (size_t i = 0; i + 1 < buffer.size(); i += kChannelCount) {
        leftState += (buffer[i] - leftState) * rate;
        rightState += (buffer[i + 1] - rightState) * rate;
        buffer[i] = leftState;
        buffer[i + 1] = rightState;
    }
}

/// @brief 最大振幅を指定値へそろえる。クリッピングを防ぐ最終段。
void NormalizePeak(PcmBuffer& buffer, float targetPeak)
{
    float peak = 0.0f;
    for (float sample : buffer) {
        peak = std::max(peak, std::abs(sample));
    }
    if (peak <= 0.000001f) {
        return;
    }
    const float gain = targetPeak / peak;
    for (float& sample : buffer) {
        sample = std::clamp(sample * gain, -0.98f, 0.98f);
    }
}

/// @brief ループ境界のクリックを防ぐため、末尾へ短いフェードを掛ける。
void ApplyLoopEdgeFade(PcmBuffer& buffer, float fadeSeconds)
{
    const size_t frameCount = buffer.size() / kChannelCount;
    const size_t fadeFrames = std::min(
        frameCount / 2, static_cast<size_t>(fadeSeconds * kSampleRate));
    for (size_t i = 0; i < fadeFrames; ++i) {
        const float rate =
            static_cast<float>(i) / static_cast<float>(std::max<size_t>(1, fadeFrames));
        const float gain = 0.5f + 0.5f * std::cos(rate * kPi);
        const size_t frame = frameCount - fadeFrames + i;
        buffer[frame * kChannelCount] *= gain;
        buffer[frame * kChannelCount + 1] *= gain;
    }
}

/// @brief MIDIノート番号を周波数へ変換する。
float NoteFrequency(int midiNote)
{
    return 440.0f * std::pow(2.0f, (static_cast<float>(midiNote) - 69.0f) / 12.0f);
}

/// @brief ハードベース風BGMを合成する。
/// @param isThin タイトル用の薄い編成にするか。
PcmBuffer SynthesizeMusic(bool isThin)
{
    const float beatSeconds = 60.0f / kMusicTempoBpm;
    const float barSeconds = beatSeconds * kBeatsPerBar;
    const float totalSeconds = barSeconds * kMusicBarCount;
    PcmBuffer buffer = MakeBuffer(totalSeconds);
    std::uint32_t noiseState = isThin ? 0x1234ABCDu : 0x89ABCDEFu;

    // Dマイナー中心の進行。ルートは小節ごとに移る。
    constexpr std::array<int, kMusicBarCount> kRootNotes = {
        38, 38, 34, 36, 38, 38, 41, 33,
    };
    // 短いシンセフレーズ。-1は休符で、2小節で一区切りになる。
    constexpr std::array<int, 32> kPhraseNotes = {
        74, -1, 77, -1, 81, -1, 77, 74,
        72, -1, 74, -1, 69, -1, -1, -1,
        70, -1, 74, -1, 77, -1, 74, 70,
        69, -1, 72, -1, 76, -1, 74, -1,
    };

    for (int bar = 0; bar < kMusicBarCount; ++bar) {
        const float barStart = barSeconds * static_cast<float>(bar);
        const float rootFrequency = NoteFrequency(kRootNotes[bar]);

        for (int beat = 0; beat < kBeatsPerBar; ++beat) {
            const float beatStart = barStart + beatSeconds * static_cast<float>(beat);
            // 四つ打ちのキックが推進力の中心になる。
            AddKick(buffer, beatStart, isThin ? 0.34f : 0.86f, noiseState);
            // スネア風ノイズは2・4拍目。タイトルでは省いて薄くする。
            if (!isThin && (beat == 1 || beat == 3)) {
                AddNoise(buffer, beatStart, 0.16f, 0.34f, 0.55f, 0.55f, 0.0f,
                         noiseState, 2.6f);
                AddTone(buffer, beatStart, 0.09f, 196.0f, 150.0f, 0.12f,
                        Waveform::Triangle, 0.0f, 0.003f, 2.4f);
            }
            // ドンクベースはキックの裏拍で跳ねさせる。
            const float offBeatStart = beatStart + beatSeconds * 0.5f;
            const int bassNote = kRootNotes[bar] + (beat == 3 ? 12 : 0);
            AddDonkBass(buffer, offBeatStart, beatSeconds * 0.46f,
                        NoteFrequency(bassNote), isThin ? 0.30f : 0.62f, isThin);
            // ハイハットは16分で刻み、裏拍を強くする。
            for (int sixteenth = 0; sixteenth < 4; ++sixteenth) {
                const float hatStart =
                    beatStart + beatSeconds * 0.25f * static_cast<float>(sixteenth);
                const bool isOffBeat = sixteenth == 2;
                const float hatVolume =
                    (isThin ? 0.035f : 0.11f) * (isOffBeat ? 1.5f : 0.7f);
                AddNoise(buffer, hatStart, isOffBeat ? 0.09f : 0.045f, hatVolume,
                         0.85f, 0.92f, sixteenth % 2 == 0 ? -0.18f : 0.18f,
                         noiseState, 3.2f);
            }
        }

        // 小節の頭に低いパッドを置き、進行の色を伝える。
        const float padVolume = isThin ? 0.055f : 0.035f;
        AddTone(buffer, barStart, barSeconds * 0.98f, rootFrequency * 2.0f,
                rootFrequency * 2.0f, padVolume, Waveform::Triangle, -0.25f,
                0.12f, 0.35f);
        AddTone(buffer, barStart, barSeconds * 0.98f, rootFrequency * 3.0f,
                rootFrequency * 3.0f, padVolume * 0.7f, Waveform::Sine, 0.25f,
                0.12f, 0.35f);

        // シンセフレーズは8分音符単位で、左右へ少し振る。
        for (int eighth = 0; eighth < 8; ++eighth) {
            const int phraseIndex = (bar % 4) * 8 + eighth;
            const int note = kPhraseNotes[static_cast<size_t>(phraseIndex)];
            if (note < 0) {
                continue;
            }
            const float noteStart =
                barStart + beatSeconds * 0.5f * static_cast<float>(eighth);
            const float frequency = NoteFrequency(note);
            const float pan = eighth % 2 == 0 ? -0.22f : 0.22f;
            const float volume = isThin ? 0.075f : 0.13f;
            AddTone(buffer, noteStart, beatSeconds * 0.44f, frequency, frequency,
                    volume, Waveform::SoftSquare, pan, 0.008f, 1.8f);
            AddTone(buffer, noteStart, beatSeconds * 0.44f, frequency * 2.0f,
                    frequency * 2.0f, volume * 0.28f, Waveform::Sine, -pan,
                    0.008f, 2.2f);
        }
    }

    if (isThin) {
        // タイトル側は全体をこもらせ、戦闘開始で開ける対比を作る。
        ApplyLowPass(buffer, 0.16f);
    }
    ApplyLoopEdgeFade(buffer, 0.012f);
    NormalizePeak(buffer, isThin ? 0.52f : 0.74f);
    return buffer;
}

/// @brief 効果音1種類分の合成結果と再生設定。
struct SynthesizedEffect {
    PcmBuffer pcm;
    float targetPeak = 0.5f;
    float baseVolume = 0.5f;
    int voiceCount = 2;
    float minimumIntervalSeconds = 0.0f;
};

/// @brief 効果音を種類ごとに合成する。
SynthesizedEffect SynthesizeEffect(SoundEffect effect)
{
    // タイトル／ロード用SEの合成音は、従来使っていた音を既定とする。
    // ファイル差し替え時はこの合成音ではなく指定ファイルが使われる。
    switch (effect) {
    case SoundEffect::TitleIntroShoot: effect = SoundEffect::Shoot; break;
    case SoundEffect::TitleIntroReflect: effect = SoundEffect::Reflect; break;
    case SoundEffect::TitleLogoLand: effect = SoundEffect::JustReflect; break;
    case SoundEffect::MenuMove: effect = SoundEffect::LockOn; break;
    case SoundEffect::MenuConfirm: effect = SoundEffect::UiConfirm; break;
    case SoundEffect::MenuCancel: effect = SoundEffect::LockOn; break;
    case SoundEffect::ModeSelect: effect = SoundEffect::JustReflect; break;
    case SoundEffect::LoadingStart: effect = SoundEffect::CoinThrow; break;
    case SoundEffect::LoadingComplete: effect = SoundEffect::UiConfirm; break;
    case SoundEffect::BattleStart: effect = SoundEffect::WaveStart; break;
    default: break;
    }
    SynthesizedEffect result;
    std::uint32_t noiseState =
        0x9E3779B9u + static_cast<std::uint32_t>(effect) * 2654435761u;

    switch (effect) {
    case SoundEffect::Shoot: {
        result.pcm = MakeBuffer(0.16f);
        AddNoise(result.pcm, 0.0f, 0.11f, 0.85f, 0.72f, 0.35f, 0.0f, noiseState,
                 3.4f);
        AddTone(result.pcm, 0.0f, 0.10f, 210.0f, 58.0f, 0.55f,
                Waveform::Triangle, 0.0f, 0.002f, 2.8f);
        AddNoise(result.pcm, 0.012f, 0.05f, 0.28f, 0.9f, 0.85f, 0.12f,
                 noiseState, 3.0f);
        result.targetPeak = 0.52f;
        result.baseVolume = 0.62f;
        result.voiceCount = 4;
        result.minimumIntervalSeconds = 0.045f;
        break;
    }
    case SoundEffect::CoinThrow: {
        result.pcm = MakeBuffer(0.34f);
        AddNoise(result.pcm, 0.0f, 0.22f, 0.20f, 0.38f, 0.75f, -0.15f,
                 noiseState, 1.6f);
        AddMetallic(result.pcm, 0.015f, 0.30f, 2637.0f, 0.16f, 0.1f);
        AddTone(result.pcm, 0.0f, 0.20f, 1320.0f, 2093.0f, 0.08f,
                Waveform::Sine, 0.0f, 0.03f, 1.8f);
        result.targetPeak = 0.42f;
        result.baseVolume = 0.72f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.08f;
        break;
    }
    case SoundEffect::CoinHit: {
        result.pcm = MakeBuffer(0.42f);
        AddMetallic(result.pcm, 0.0f, 0.40f, 3136.0f, 0.34f, 0.0f);
        AddNoise(result.pcm, 0.0f, 0.025f, 0.22f, 0.8f, 0.8f, 0.0f, noiseState,
                 3.0f);
        result.targetPeak = 0.55f;
        result.baseVolume = 0.78f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.05f;
        break;
    }
    case SoundEffect::Reflect: {
        result.pcm = MakeBuffer(0.30f);
        AddTone(result.pcm, 0.0f, 0.24f, 1568.0f, 3136.0f, 0.20f,
                Waveform::SoftSquare, 0.0f, 0.004f, 1.9f);
        AddNoise(result.pcm, 0.0f, 0.18f, 0.24f, 0.65f, 0.7f, 0.0f, noiseState,
                 2.2f);
        AddMetallic(result.pcm, 0.01f, 0.24f, 2349.0f, 0.14f, 0.0f);
        result.targetPeak = 0.50f;
        result.baseVolume = 0.76f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.05f;
        break;
    }
    case SoundEffect::JustReflect: {
        result.pcm = MakeBuffer(0.62f);
        AddMetallic(result.pcm, 0.0f, 0.58f, 3520.0f, 0.34f, 0.0f);
        AddTone(result.pcm, 0.0f, 0.34f, 1047.0f, 2093.0f, 0.20f,
                Waveform::SoftSquare, -0.12f, 0.003f, 1.7f);
        AddTone(result.pcm, 0.055f, 0.36f, 1568.0f, 3136.0f, 0.16f,
                Waveform::SoftSquare, 0.12f, 0.003f, 1.7f);
        AddKick(result.pcm, 0.0f, 0.42f, noiseState);
        result.targetPeak = 0.66f;
        result.baseVolume = 0.86f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.08f;
        break;
    }
    case SoundEffect::CoinOmen1:
    case SoundEffect::CoinOmen2:
    case SoundEffect::CoinOmen3:
    case SoundEffect::CoinOmen4:
    case SoundEffect::CoinOmen5: {
        // 頂点へ向けてピッチが上がる予兆音。枚数分だけ順に鳴らす。
        const int step = static_cast<int>(effect) -
                         static_cast<int>(SoundEffect::CoinOmen1);
        const float baseFrequency = 1568.0f * std::pow(1.1892f, static_cast<float>(step));
        result.pcm = MakeBuffer(0.22f);
        AddMetallic(result.pcm, 0.0f, 0.20f, baseFrequency * 2.0f, 0.22f, 0.0f);
        AddTone(result.pcm, 0.0f, 0.18f, baseFrequency, baseFrequency * 1.5f,
                0.16f, Waveform::Sine, 0.0f, 0.004f, 2.2f);
        result.targetPeak = 0.44f;
        result.baseVolume = 0.70f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.03f;
        break;
    }
    case SoundEffect::CoinShatter: {
        // 金属が割れる音。高音の金属成分と短いノイズで砕ける感を出す。
        result.pcm = MakeBuffer(0.34f);
        AddMetallic(result.pcm, 0.0f, 0.30f, 4186.0f, 0.30f, 0.0f);
        AddMetallic(result.pcm, 0.03f, 0.24f, 3136.0f, 0.22f, 0.12f);
        AddNoise(result.pcm, 0.0f, 0.10f, 0.34f, 0.85f, 0.85f, 0.0f,
                 noiseState, 3.2f);
        result.targetPeak = 0.56f;
        result.baseVolume = 0.80f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.05f;
        break;
    }
    case SoundEffect::CoinShardImpact: {
        // 破片が地面へ降り注ぐ着弾音。低めの衝撃に金属の粒を混ぜる。
        result.pcm = MakeBuffer(0.40f);
        AddNoise(result.pcm, 0.0f, 0.26f, 0.52f, 0.40f, 0.30f, 0.0f,
                 noiseState, 2.4f);
        AddTone(result.pcm, 0.0f, 0.22f, 240.0f, 70.0f, 0.40f,
                Waveform::Triangle, 0.0f, 0.002f, 2.6f);
        AddMetallic(result.pcm, 0.02f, 0.30f, 2637.0f, 0.14f, -0.1f);
        result.targetPeak = 0.56f;
        result.baseVolume = 0.78f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.05f;
        break;
    }
    case SoundEffect::CoinPlace: {
        // 置きコインを置く音。低めの金属のこつん、という音。
        result.pcm = MakeBuffer(0.30f);
        AddMetallic(result.pcm, 0.0f, 0.26f, 1568.0f, 0.26f, 0.0f);
        AddTone(result.pcm, 0.0f, 0.14f, 520.0f, 260.0f, 0.22f,
                Waveform::Triangle, 0.0f, 0.002f, 2.6f);
        result.targetPeak = 0.48f;
        result.baseVolume = 0.74f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.06f;
        break;
    }
    case SoundEffect::CoinExplosion: {
        // 置きコイン起爆音。重低音の爆発に金属の余韻を残す。
        result.pcm = MakeBuffer(0.85f);
        AddNoise(result.pcm, 0.0f, 0.62f, 0.85f, 0.30f, 0.12f, 0.0f,
                 noiseState, 1.9f);
        AddTone(result.pcm, 0.0f, 0.58f, 180.0f, 38.0f, 0.62f,
                Waveform::Triangle, 0.0f, 0.002f, 2.0f);
        AddKick(result.pcm, 0.0f, 0.70f, noiseState);
        AddMetallic(result.pcm, 0.02f, 0.44f, 2093.0f, 0.16f, 0.08f);
        result.targetPeak = 0.68f;
        result.baseVolume = 0.90f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.07f;
        break;
    }
    case SoundEffect::CoinChainExplosion: {
        // 誘爆音。起爆音より金属成分を強め、連鎖が分かるようにする。
        result.pcm = MakeBuffer(0.70f);
        AddNoise(result.pcm, 0.0f, 0.48f, 0.72f, 0.34f, 0.16f, 0.0f,
                 noiseState, 2.1f);
        AddTone(result.pcm, 0.0f, 0.46f, 220.0f, 46.0f, 0.54f,
                Waveform::Triangle, 0.0f, 0.002f, 2.1f);
        AddMetallic(result.pcm, 0.0f, 0.50f, 3520.0f, 0.28f, 0.0f);
        AddMetallic(result.pcm, 0.05f, 0.38f, 2637.0f, 0.20f, -0.12f);
        result.targetPeak = 0.66f;
        result.baseVolume = 0.88f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.06f;
        break;
    }
    case SoundEffect::WeakMark: {
        // 弱点マーク付与音。上へ跳ねる金属音で付いたことが分かる。
        result.pcm = MakeBuffer(0.36f);
        AddTone(result.pcm, 0.0f, 0.26f, 1175.0f, 2349.0f, 0.24f,
                Waveform::SoftSquare, 0.0f, 0.003f, 1.9f);
        AddMetallic(result.pcm, 0.04f, 0.28f, 3520.0f, 0.20f, 0.1f);
        result.targetPeak = 0.52f;
        result.baseVolume = 0.80f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.06f;
        break;
    }
    case SoundEffect::BulletReflect: {
        // 敵弾を跳ね返す音。鋭い金属の跳ね返り。
        result.pcm = MakeBuffer(0.32f);
        AddMetallic(result.pcm, 0.0f, 0.28f, 3951.0f, 0.30f, 0.0f);
        AddTone(result.pcm, 0.0f, 0.20f, 1976.0f, 3951.0f, 0.18f,
                Waveform::SoftSquare, 0.1f, 0.003f, 2.0f);
        AddNoise(result.pcm, 0.0f, 0.06f, 0.24f, 0.8f, 0.8f, 0.0f,
                 noiseState, 3.0f);
        result.targetPeak = 0.54f;
        result.baseVolume = 0.82f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.05f;
        break;
    }
    case SoundEffect::EnemyHit: {
        result.pcm = MakeBuffer(0.14f);
        AddNoise(result.pcm, 0.0f, 0.09f, 0.55f, 0.42f, 0.25f, 0.0f, noiseState,
                 2.8f);
        AddTone(result.pcm, 0.0f, 0.11f, 320.0f, 120.0f, 0.42f,
                Waveform::Triangle, 0.0f, 0.002f, 2.4f);
        result.targetPeak = 0.48f;
        result.baseVolume = 0.66f;
        result.voiceCount = 4;
        result.minimumIntervalSeconds = 0.035f;
        break;
    }
    case SoundEffect::EnemyKill: {
        result.pcm = MakeBuffer(0.52f);
        AddNoise(result.pcm, 0.0f, 0.34f, 0.62f, 0.34f, 0.15f, 0.0f, noiseState,
                 2.0f);
        AddTone(result.pcm, 0.0f, 0.42f, 392.0f, 49.0f, 0.52f,
                Waveform::SoftSaw, 0.0f, 0.003f, 1.8f);
        AddMetallic(result.pcm, 0.03f, 0.36f, 1568.0f, 0.12f, 0.0f);
        result.targetPeak = 0.62f;
        result.baseVolume = 0.80f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.06f;
        break;
    }
    case SoundEffect::PlayerHurt: {
        result.pcm = MakeBuffer(0.34f);
        AddTone(result.pcm, 0.0f, 0.28f, 220.0f, 82.0f, 0.58f,
                Waveform::SoftSaw, 0.0f, 0.003f, 1.9f);
        AddNoise(result.pcm, 0.0f, 0.20f, 0.34f, 0.30f, 0.1f, 0.0f, noiseState,
                 2.2f);
        result.targetPeak = 0.60f;
        result.baseVolume = 0.84f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.12f;
        break;
    }
    case SoundEffect::Dodge: {
        result.pcm = MakeBuffer(0.28f);
        AddNoise(result.pcm, 0.0f, 0.24f, 0.42f, 0.30f, 0.82f, 0.0f, noiseState,
                 1.5f);
        AddTone(result.pcm, 0.0f, 0.20f, 520.0f, 1040.0f, 0.06f,
                Waveform::Sine, 0.0f, 0.05f, 1.8f);
        result.targetPeak = 0.40f;
        result.baseVolume = 0.68f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.12f;
        break;
    }
    case SoundEffect::Jump: {
        result.pcm = MakeBuffer(0.22f);
        AddTone(result.pcm, 0.0f, 0.18f, 330.0f, 660.0f, 0.20f,
                Waveform::Triangle, 0.0f, 0.01f, 1.8f);
        AddNoise(result.pcm, 0.0f, 0.12f, 0.12f, 0.35f, 0.7f, 0.0f, noiseState,
                 2.0f);
        result.targetPeak = 0.36f;
        result.baseVolume = 0.62f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.10f;
        break;
    }
    case SoundEffect::Land: {
        result.pcm = MakeBuffer(0.18f);
        AddTone(result.pcm, 0.0f, 0.14f, 128.0f, 52.0f, 0.50f,
                Waveform::Sine, 0.0f, 0.002f, 2.6f);
        AddNoise(result.pcm, 0.0f, 0.09f, 0.28f, 0.24f, 0.2f, 0.0f, noiseState,
                 2.8f);
        result.targetPeak = 0.44f;
        result.baseVolume = 0.66f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.10f;
        break;
    }
    case SoundEffect::LockOn: {
        result.pcm = MakeBuffer(0.24f);
        AddTone(result.pcm, 0.0f, 0.09f, 1175.0f, 1175.0f, 0.18f,
                Waveform::SoftSquare, 0.0f, 0.004f, 1.6f);
        AddTone(result.pcm, 0.075f, 0.14f, 1760.0f, 1760.0f, 0.20f,
                Waveform::SoftSquare, 0.0f, 0.004f, 1.6f);
        result.targetPeak = 0.42f;
        result.baseVolume = 0.70f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.08f;
        break;
    }
    case SoundEffect::WaveStart: {
        result.pcm = MakeBuffer(0.95f);
        AddKick(result.pcm, 0.0f, 0.72f, noiseState);
        AddKick(result.pcm, 0.395f, 0.72f, noiseState);
        AddDonkBass(result.pcm, 0.197f, 0.18f, NoteFrequency(38), 0.52f, false);
        AddTone(result.pcm, 0.0f, 0.80f, 587.0f, 1175.0f, 0.14f,
                Waveform::SoftSquare, 0.0f, 0.01f, 1.4f);
        AddNoise(result.pcm, 0.0f, 0.55f, 0.16f, 0.5f, 0.8f, 0.0f, noiseState,
                 1.6f);
        result.targetPeak = 0.66f;
        result.baseVolume = 0.84f;
        result.voiceCount = 1;
        result.minimumIntervalSeconds = 0.4f;
        break;
    }
    case SoundEffect::MissionClear: {
        result.pcm = MakeBuffer(1.45f);
        constexpr std::array<int, 5> kNotes = {62, 66, 69, 74, 78};
        for (size_t i = 0; i < kNotes.size(); ++i) {
            const float start = 0.13f * static_cast<float>(i);
            AddTone(result.pcm, start, 0.72f, NoteFrequency(kNotes[i]),
                    NoteFrequency(kNotes[i]), 0.20f, Waveform::SoftSquare,
                    i % 2 == 0 ? -0.18f : 0.18f, 0.006f, 1.5f);
            AddKick(result.pcm, start, 0.34f, noiseState);
        }
        AddMetallic(result.pcm, 0.52f, 0.80f, 2349.0f, 0.16f, 0.0f);
        result.targetPeak = 0.62f;
        result.baseVolume = 0.86f;
        result.voiceCount = 1;
        result.minimumIntervalSeconds = 0.5f;
        break;
    }
    case SoundEffect::GameOver: {
        result.pcm = MakeBuffer(1.55f);
        constexpr std::array<int, 4> kNotes = {57, 53, 50, 38};
        for (size_t i = 0; i < kNotes.size(); ++i) {
            const float start = 0.24f * static_cast<float>(i);
            AddTone(result.pcm, start, 0.62f, NoteFrequency(kNotes[i]),
                    NoteFrequency(kNotes[i]) * 0.94f, 0.24f,
                    Waveform::SoftSaw, 0.0f, 0.01f, 1.5f);
        }
        AddNoise(result.pcm, 0.0f, 1.1f, 0.14f, 0.12f, 0.05f, 0.0f, noiseState,
                 1.2f);
        result.targetPeak = 0.58f;
        result.baseVolume = 0.84f;
        result.voiceCount = 1;
        result.minimumIntervalSeconds = 0.5f;
        break;
    }
    case SoundEffect::UiConfirm: {
        result.pcm = MakeBuffer(0.22f);
        AddTone(result.pcm, 0.0f, 0.08f, 880.0f, 880.0f, 0.18f,
                Waveform::SoftSquare, 0.0f, 0.004f, 1.6f);
        AddTone(result.pcm, 0.065f, 0.14f, 1319.0f, 1319.0f, 0.20f,
                Waveform::SoftSquare, 0.0f, 0.004f, 1.6f);
        result.targetPeak = 0.42f;
        result.baseVolume = 0.72f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.08f;
        break;
    }
    case SoundEffect::EnemyShoot: {
        result.pcm = MakeBuffer(0.24f);
        AddTone(result.pcm, 0.0f, 0.20f, 1175.0f, 392.0f, 0.30f,
                Waveform::SoftSaw, 0.0f, 0.003f, 2.0f);
        AddNoise(result.pcm, 0.0f, 0.12f, 0.30f, 0.55f, 0.55f, 0.0f, noiseState,
                 2.8f);
        result.targetPeak = 0.48f;
        result.baseVolume = 0.66f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.07f;
        break;
    }
    case SoundEffect::ProjectilePass: {
        result.pcm = MakeBuffer(0.30f);
        AddNoise(result.pcm, 0.0f, 0.26f, 0.48f, 0.42f, 0.88f, 0.0f, noiseState,
                 1.1f);
        AddTone(result.pcm, 0.0f, 0.26f, 2093.0f, 784.0f, 0.10f,
                Waveform::Sine, 0.0f, 0.08f, 1.3f);
        result.targetPeak = 0.42f;
        result.baseVolume = 0.70f;
        result.voiceCount = 3;
        result.minimumIntervalSeconds = 0.14f;
        break;
    }
    case SoundEffect::StyleRankUp: {
        result.pcm = MakeBuffer(0.48f);
        constexpr std::array<int, 3> kNotes = {74, 78, 81};
        for (size_t i = 0; i < kNotes.size(); ++i) {
            AddTone(result.pcm, 0.07f * static_cast<float>(i), 0.34f,
                    NoteFrequency(kNotes[i]), NoteFrequency(kNotes[i]), 0.17f,
                    Waveform::SoftSquare, i == 1 ? 0.16f : -0.16f, 0.004f, 1.6f);
        }
        AddMetallic(result.pcm, 0.14f, 0.32f, 2637.0f, 0.12f, 0.0f);
        result.targetPeak = 0.52f;
        result.baseVolume = 0.78f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.18f;
        break;
    }
    case SoundEffect::Aim: {
        result.pcm = MakeBuffer(0.18f);
        AddNoise(result.pcm, 0.0f, 0.13f, 0.18f, 0.32f, 0.72f, 0.08f,
                 noiseState, 1.8f);
        AddMetallic(result.pcm, 0.035f, 0.12f, 1760.0f, 0.08f, 0.08f);
        result.targetPeak = 0.34f;
        result.baseVolume = 0.58f;
        result.voiceCount = 1;
        result.minimumIntervalSeconds = 0.12f;
        break;
    }
    case SoundEffect::DryFire: {
        result.pcm = MakeBuffer(0.12f);
        AddNoise(result.pcm, 0.0f, 0.035f, 0.42f, 0.72f, 0.75f, 0.0f,
                 noiseState, 3.2f);
        AddMetallic(result.pcm, 0.012f, 0.09f, 2093.0f, 0.16f, 0.0f);
        result.targetPeak = 0.40f;
        result.baseVolume = 0.66f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.08f;
        break;
    }
    case SoundEffect::ReloadStart: {
        result.pcm = MakeBuffer(0.52f);
        AddNoise(result.pcm, 0.0f, 0.06f, 0.36f, 0.48f, 0.55f, -0.08f,
                 noiseState, 2.8f);
        AddMetallic(result.pcm, 0.05f, 0.18f, 1319.0f, 0.14f, -0.08f);
        AddNoise(result.pcm, 0.24f, 0.07f, 0.34f, 0.42f, 0.5f, 0.08f,
                 noiseState, 2.8f);
        AddMetallic(result.pcm, 0.31f, 0.18f, 1568.0f, 0.13f, 0.08f);
        result.targetPeak = 0.46f;
        result.baseVolume = 0.72f;
        result.voiceCount = 1;
        result.minimumIntervalSeconds = 0.15f;
        break;
    }
    case SoundEffect::ReloadComplete: {
        result.pcm = MakeBuffer(0.42f);
        AddNoise(result.pcm, 0.0f, 0.16f, 0.28f, 0.55f, 0.68f, 0.0f,
                 noiseState, 2.2f);
        AddMetallic(result.pcm, 0.16f, 0.20f, 1976.0f, 0.18f, 0.0f);
        AddTone(result.pcm, 0.16f, 0.18f, 392.0f, 196.0f, 0.18f,
                Waveform::Triangle, 0.0f, 0.002f, 2.2f);
        result.targetPeak = 0.48f;
        result.baseVolume = 0.74f;
        result.voiceCount = 1;
        result.minimumIntervalSeconds = 0.15f;
        break;
    }
    case SoundEffect::JustShot: {
        // 仕様のジャスト発射音。重低音の爆発＋電撃・金属貫通。
        result.pcm = MakeBuffer(0.80f);
        AddKick(result.pcm, 0.0f, 0.55f, noiseState);
        AddTone(result.pcm, 0.0f, 0.50f, 98.0f, 36.0f, 0.55f,
                Waveform::Sine, 0.0f, 0.003f, 1.6f);
        AddNoise(result.pcm, 0.0f, 0.30f, 0.40f, 0.80f, 0.9f, 0.0f,
                 noiseState, 2.4f);
        AddMetallic(result.pcm, 0.0f, 0.65f, 4186.0f, 0.30f, 0.0f);
        AddTone(result.pcm, 0.02f, 0.30f, 2093.0f, 4186.0f, 0.16f,
                Waveform::SoftSquare, 0.0f, 0.002f, 1.8f);
        result.targetPeak = 0.72f;
        result.baseVolume = 0.90f;
        result.voiceCount = 2;
        result.minimumIntervalSeconds = 0.08f;
        break;
    }
    case SoundEffect::CoinReloadSuccess: {
        // コイン専用リロード成功の装填音。気持ちいい「カチッ」。
        result.pcm = MakeBuffer(0.36f);
        AddNoise(result.pcm, 0.0f, 0.05f, 0.42f, 0.55f, 0.75f, -0.05f,
                 noiseState, 3.0f);
        AddMetallic(result.pcm, 0.03f, 0.20f, 2637.0f, 0.20f, 0.0f);
        AddNoise(result.pcm, 0.12f, 0.06f, 0.48f, 0.50f, 0.70f, 0.05f,
                 noiseState, 3.0f);
        AddMetallic(result.pcm, 0.15f, 0.22f, 3520.0f, 0.22f, 0.0f);
        AddTone(result.pcm, 0.15f, 0.16f, 1319.0f, 2637.0f, 0.14f,
                Waveform::Sine, 0.0f, 0.002f, 2.0f);
        result.targetPeak = 0.52f;
        result.baseVolume = 0.80f;
        result.voiceCount = 1;
        result.minimumIntervalSeconds = 0.12f;
        break;
    }
    default:
        result.pcm = MakeBuffer(0.01f);
        break;
    }

    NormalizePeak(result.pcm, result.targetPeak);
    return result;
}

/// @brief リトルエンディアンの16ビット値を書き込む。
void AppendUInt16(std::vector<std::uint8_t>& bytes, std::uint16_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
}

/// @brief リトルエンディアンの32ビット値を書き込む。
void AppendUInt32(std::vector<std::uint8_t>& bytes, std::uint32_t value)
{
    bytes.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
    bytes.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
}

/// @brief 4文字のチャンク識別子を書き込む。
void AppendFourCc(std::vector<std::uint8_t>& bytes, const char* text)
{
    for (int i = 0; i < 4; ++i) {
        bytes.push_back(static_cast<std::uint8_t>(text[i]));
    }
}

/// @brief PCMを16ビットWAVイメージへ変換する。
std::vector<std::uint8_t> EncodeWav(const PcmBuffer& pcm)
{
    const std::uint32_t dataSize =
        static_cast<std::uint32_t>(pcm.size() * sizeof(std::int16_t));
    std::vector<std::uint8_t> bytes;
    bytes.reserve(44u + dataSize);

    AppendFourCc(bytes, "RIFF");
    AppendUInt32(bytes, 36u + dataSize);
    AppendFourCc(bytes, "WAVE");
    AppendFourCc(bytes, "fmt ");
    AppendUInt32(bytes, 16u);
    AppendUInt16(bytes, 1u); // PCM形式。
    AppendUInt16(bytes, static_cast<std::uint16_t>(kChannelCount));
    AppendUInt32(bytes, static_cast<std::uint32_t>(kSampleRate));
    AppendUInt32(bytes, static_cast<std::uint32_t>(
                            kSampleRate * kChannelCount * sizeof(std::int16_t)));
    AppendUInt16(bytes, static_cast<std::uint16_t>(
                            kChannelCount * sizeof(std::int16_t)));
    AppendUInt16(bytes, 16u);
    AppendFourCc(bytes, "data");
    AppendUInt32(bytes, dataSize);

    for (float sample : pcm) {
        const float clamped = std::clamp(sample, -0.98f, 0.98f);
        const auto quantized = static_cast<std::int16_t>(
            std::lround(clamped * 32767.0f));
        AppendUInt16(bytes, static_cast<std::uint16_t>(quantized));
    }
    return bytes;
}

/// @brief PCMをメモリ上のWAVとしてDxLibへ読み込ませる。
/// @return サウンドハンドル。失敗した場合は-1。
int LoadPcmAsSound(const PcmBuffer& pcm)
{
    const std::vector<std::uint8_t> wav = EncodeWav(pcm);
    if (wav.empty() || wav.size() > 0x7FFFFFFFu) {
        return -1;
    }
    return LoadSoundMemByMemImage(wav.data(), static_cast<int>(wav.size()));
}

/// @brief 0.0〜1.0の音量をDxLibの0〜255へ変換する。
int ToDxLibVolume(float volume)
{
    return static_cast<int>(std::lround(
        std::clamp(volume, 0.0f, 1.0f) * 255.0f));
}

/// @brief 効果音の種類に対応するファイル設定を選ぶ。
const AudioFileTuning& AudioTuningFor(const AudioTuning& audio,
                                      SoundEffect effect)
{
    switch (effect) {
    case SoundEffect::CoinThrow: return audio.coinThrow;
    case SoundEffect::CoinHit: return audio.coinHit;
    case SoundEffect::Reflect: return audio.reflect;
    case SoundEffect::JustReflect: return audio.justReflect;
    case SoundEffect::EnemyHit: return audio.enemyHit;
    case SoundEffect::EnemyKill: return audio.enemyKill;
    case SoundEffect::PlayerHurt: return audio.playerHurt;
    case SoundEffect::Dodge: return audio.dodge;
    case SoundEffect::Jump: return audio.jump;
    case SoundEffect::Land: return audio.land;
    case SoundEffect::LockOn: return audio.lockOn;
    case SoundEffect::WaveStart: return audio.waveStart;
    case SoundEffect::MissionClear: return audio.missionClear;
    case SoundEffect::GameOver: return audio.gameOver;
    case SoundEffect::UiConfirm: return audio.uiConfirm;
    case SoundEffect::EnemyShoot: return audio.enemyShoot;
    case SoundEffect::ProjectilePass: return audio.projectilePass;
    case SoundEffect::StyleRankUp: return audio.styleRankUp;
    case SoundEffect::Aim: return audio.aim;
    case SoundEffect::DryFire: return audio.dryFire;
    case SoundEffect::ReloadStart: return audio.reloadStart;
    case SoundEffect::ReloadComplete: return audio.reloadComplete;
    case SoundEffect::CoinOmen1: return audio.coinOmen1;
    case SoundEffect::CoinOmen2: return audio.coinOmen2;
    case SoundEffect::CoinOmen3: return audio.coinOmen3;
    case SoundEffect::CoinOmen4: return audio.coinOmen4;
    case SoundEffect::CoinOmen5: return audio.coinOmen5;
    case SoundEffect::TitleIntroShoot: return audio.titleIntroShoot;
    case SoundEffect::TitleIntroReflect: return audio.titleIntroReflect;
    case SoundEffect::TitleLogoLand: return audio.titleLogoLand;
    case SoundEffect::MenuMove: return audio.menuMove;
    case SoundEffect::MenuConfirm: return audio.menuConfirm;
    case SoundEffect::MenuCancel: return audio.menuCancel;
    case SoundEffect::ModeSelect: return audio.modeSelect;
    case SoundEffect::LoadingStart: return audio.loadingStart;
    case SoundEffect::LoadingComplete: return audio.loadingComplete;
    case SoundEffect::BattleStart: return audio.battleStart;
    case SoundEffect::JustShot: return audio.justShot;
    case SoundEffect::CoinReloadSuccess: return audio.coinReloadSuccess;
    case SoundEffect::CoinShatter: return audio.coinShatter;
    case SoundEffect::CoinShardImpact: return audio.coinShardImpact;
    case SoundEffect::CoinPlace: return audio.coinPlace;
    case SoundEffect::CoinExplosion: return audio.coinExplosion;
    case SoundEffect::CoinChainExplosion: return audio.coinChainExplosion;
    case SoundEffect::WeakMark: return audio.weakMark;
    case SoundEffect::BulletReflect: return audio.bulletReflect;
    case SoundEffect::Shoot:
    case SoundEffect::Count:
    default: return audio.shoot;
    }
}


/// @brief ログ用の効果音名。
const char* SoundEffectName(SoundEffect effect)
{
    switch (effect) {
    case SoundEffect::Shoot: return "Shoot";
    case SoundEffect::CoinThrow: return "CoinThrow";
    case SoundEffect::CoinHit: return "CoinHit";
    case SoundEffect::Reflect: return "Reflect";
    case SoundEffect::JustReflect: return "JustReflect";
    case SoundEffect::EnemyHit: return "EnemyHit";
    case SoundEffect::EnemyKill: return "EnemyKill";
    case SoundEffect::PlayerHurt: return "PlayerHurt";
    case SoundEffect::Dodge: return "Dodge";
    case SoundEffect::Jump: return "Jump";
    case SoundEffect::Land: return "Land";
    case SoundEffect::LockOn: return "LockOn";
    case SoundEffect::WaveStart: return "WaveStart";
    case SoundEffect::MissionClear: return "MissionClear";
    case SoundEffect::GameOver: return "GameOver";
    case SoundEffect::UiConfirm: return "UiConfirm";
    case SoundEffect::EnemyShoot: return "EnemyShoot";
    case SoundEffect::ProjectilePass: return "ProjectilePass";
    case SoundEffect::StyleRankUp: return "StyleRankUp";
    case SoundEffect::Aim: return "Aim";
    case SoundEffect::DryFire: return "DryFire";
    case SoundEffect::ReloadStart: return "ReloadStart";
    case SoundEffect::ReloadComplete: return "ReloadComplete";
    case SoundEffect::CoinOmen1: return "CoinOmen1";
    case SoundEffect::CoinOmen2: return "CoinOmen2";
    case SoundEffect::CoinOmen3: return "CoinOmen3";
    case SoundEffect::CoinOmen4: return "CoinOmen4";
    case SoundEffect::CoinOmen5: return "CoinOmen5";
    case SoundEffect::TitleIntroShoot: return "TitleIntroShoot";
    case SoundEffect::TitleIntroReflect: return "TitleIntroReflect";
    case SoundEffect::TitleLogoLand: return "TitleLogoLand";
    case SoundEffect::MenuMove: return "MenuMove";
    case SoundEffect::MenuConfirm: return "MenuConfirm";
    case SoundEffect::MenuCancel: return "MenuCancel";
    case SoundEffect::ModeSelect: return "ModeSelect";
    case SoundEffect::LoadingStart: return "LoadingStart";
    case SoundEffect::LoadingComplete: return "LoadingComplete";
    case SoundEffect::BattleStart: return "BattleStart";
    case SoundEffect::JustShot: return "JustShot";
    case SoundEffect::CoinReloadSuccess: return "CoinReloadSuccess";
    case SoundEffect::CoinShatter: return "CoinShatter";
    case SoundEffect::CoinShardImpact: return "CoinShardImpact";
    case SoundEffect::CoinPlace: return "CoinPlace";
    case SoundEffect::CoinExplosion: return "CoinExplosion";
    case SoundEffect::CoinChainExplosion: return "CoinChainExplosion";
    case SoundEffect::WeakMark: return "WeakMark";
    case SoundEffect::BulletReflect: return "BulletReflect";
    case SoundEffect::Count: return "Count";
    }
    return "Unknown";
}

/// @brief 同じ効果音を鳴らし直せる最短間隔。
/// @details 起動・ロゴ・モード決定などの単発SEは、状態遷移が
///          繰り返されても短時間に何度も鳴らないよう長めに取る。
///          射撃など戦闘中の音は従来の間隔を維持する。
float MinimumIntervalSeconds(SoundEffect effect, float synthesizedInterval)
{
    switch (effect) {
    case SoundEffect::TitleIntroShoot:
    case SoundEffect::TitleIntroReflect:
    case SoundEffect::TitleLogoLand:
    case SoundEffect::ModeSelect:
    case SoundEffect::LoadingStart:
    case SoundEffect::LoadingComplete:
    case SoundEffect::BattleStart:
        return std::max(synthesizedInterval, 1.0f);
    case SoundEffect::WaveStart:
    case SoundEffect::MissionClear:
    case SoundEffect::GameOver:
        return std::max(synthesizedInterval, 0.75f);
    case SoundEffect::MenuConfirm:
    case SoundEffect::MenuCancel:
    case SoundEffect::UiConfirm:
        return std::max(synthesizedInterval, 0.25f);
    case SoundEffect::MenuMove:
        return std::max(synthesizedInterval, 0.12f);
    default:
        return synthesizedInterval;
    }
}

/// @brief 単発SEかどうか。重ねて鳴らさず1ボイスだけ使う。
bool IsOneShotEffect(SoundEffect effect)
{
    return effect >= SoundEffect::TitleIntroShoot &&
           effect < SoundEffect::Count;
}

/// @brief パス比較用に区切り文字と大小文字をそろえる。
std::string NormalizePathForCompare(const std::string& path)
{
    std::string normalized;
    normalized.reserve(path.size());
    for (char character : path) {
        if (character == '\\') {
            character = '/';
        }
        if (character >= 'A' && character <= 'Z') {
            character = static_cast<char>(character - 'A' + 'a');
        }
        normalized.push_back(character);
    }
    while (normalized.rfind("./", 0) == 0) {
        normalized.erase(0, 2);
    }
    return normalized;
}

/// @brief BGM欄のファイルが、効果音欄のどれかと同じでないか調べる。
/// @details 効果音ファイルがBGM欄へ入ると、短い音がループ再生され
///          定期的に鳴り続ける。その場合は合成BGMへ戻す。
bool IsEffectSoundPath(const AudioTuning& audio, const std::string& path,
                       const char*& matchedEffectName)
{
    matchedEffectName = nullptr;
    if (path.empty()) {
        return false;
    }
    const std::string normalized = NormalizePathForCompare(path);
    for (int i = 0; i < static_cast<int>(SoundEffect::Count); ++i) {
        const SoundEffect effect = static_cast<SoundEffect>(i);
        const std::string& effectPath =
            AudioTuningFor(audio, effect).path;
        if (!effectPath.empty() &&
            NormalizePathForCompare(effectPath) == normalized) {
            matchedEffectName = SoundEffectName(effect);
            return true;
        }
    }
    return false;
}

/// @brief WAVファイルの長さ（秒）を求める。WAV以外や壊れた場合は-1。
float WavDurationSeconds(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file) {
        return -1.0f;
    }
    char header[12] = {};
    if (!file.read(header, sizeof(header)) ||
        std::memcmp(header, "RIFF", 4) != 0 ||
        std::memcmp(header + 8, "WAVE", 4) != 0) {
        return -1.0f;
    }
    std::uint32_t byteRate = 0;
    std::uint32_t dataSize = 0;
    while (file) {
        char chunkHeader[8] = {};
        if (!file.read(chunkHeader, sizeof(chunkHeader))) {
            break;
        }
        const auto chunkSize = static_cast<std::uint32_t>(
            static_cast<unsigned char>(chunkHeader[4]) |
            (static_cast<unsigned char>(chunkHeader[5]) << 8) |
            (static_cast<unsigned char>(chunkHeader[6]) << 16) |
            (static_cast<unsigned char>(chunkHeader[7]) << 24));
        if (std::memcmp(chunkHeader, "fmt ", 4) == 0 && chunkSize >= 16) {
            char format[16] = {};
            if (!file.read(format, sizeof(format))) {
                return -1.0f;
            }
            byteRate = static_cast<std::uint32_t>(
                static_cast<unsigned char>(format[8]) |
                (static_cast<unsigned char>(format[9]) << 8) |
                (static_cast<unsigned char>(format[10]) << 16) |
                (static_cast<unsigned char>(format[11]) << 24));
            file.seekg(static_cast<std::streamoff>(chunkSize - 16 +
                                                  (chunkSize % 2)),
                       std::ios::cur);
        } else if (std::memcmp(chunkHeader, "data", 4) == 0) {
            dataSize = chunkSize;
            break;
        } else {
            file.seekg(static_cast<std::streamoff>(chunkSize +
                                                  (chunkSize % 2)),
                       std::ios::cur);
        }
    }
    if (byteRate == 0 || dataSize == 0) {
        return -1.0f;
    }
    return static_cast<float>(dataSize) / static_cast<float>(byteRate);
}

/// @brief 設定ファイルの音声を読み込む。空欄や失敗時は-1を返す。
/// @details 相対パスは設定ファイルの場所基準でも探す。読めない場合は
///          ログへ残し、呼び出し側で合成音へ戻す。
int LoadConfiguredSound(const AudioFileTuning& tuning,
                        const TuningConfig* tuningConfig)
{
    if (tuning.path.empty()) {
        return -1;
    }
    const std::string resolvedPath = tuningConfig != nullptr
                                         ? tuningConfig->ResolveAssetPath(
                                               tuning.path)
                                         : tuning.path;
    const int handle = LoadSoundMem(resolvedPath.c_str());
    if (handle == -1) {
        DebugLog::Write("Audio: 音声ファイルを読めないため合成音を使う "
                        "path=%s resolved=%s\n",
                        tuning.path.c_str(), resolvedPath.c_str());
    }
    return handle;
}

/// @brief 現在値から目標値へ、速度上限の範囲で近づける。
float Approach(float current, float target, float maxDelta)
{
    if (current < target) {
        return std::min(target, current + maxDelta);
    }
    return std::max(target, current - maxDelta);
}


/// @brief ボイス1状況分の定義。
struct VoiceDefinition {
    const char* key;
    const char* subtitle;
    VoiceSpeaker speaker;
    int priority;
    float cooldownSeconds;
    float durationSeconds;
    const char* embeddedBase64;
    const VoiceLineTuning* tuning;
};

/// @brief 状況ごとの字幕・優先度・間隔。字幕表と一致させる。
std::array<VoiceDefinition, static_cast<std::size_t>(VoiceLine::Count)>
VoiceDefinitions(const VoiceTuning& voice)
{
    return {{
        {"coinThrow", "ほら、受け取って！", VoiceSpeaker::Player, 20, 6.0f,
         1.40f, VoiceAudioData::kCoinThrowMp3Base64, &voice.coinThrow},
        {"ricochet", "跳弾！バン！", VoiceSpeaker::Player, 50, 5.0f, 1.66f,
         VoiceAudioData::kRicochetMp3Base64, &voice.ricochet},
        {"just", "完璧なタイミング！やった！", VoiceSpeaker::Player, 80,
         3.0f, 1.93f, VoiceAudioData::kJustMp3Base64, &voice.just},
        {"placedDetonate", "ドカン！計画通り！", VoiceSpeaker::Player, 60,
         4.0f, 2.12f, VoiceAudioData::kPlacedDetonateMp3Base64,
         &voice.placedDetonate},
        {"weakMark", "弱点、見つけた！ふふっ", VoiceSpeaker::Player, 60,
         4.0f, 1.99f, VoiceAudioData::kWeakMarkMp3Base64, &voice.weakMark},
        {"bulletReflect", "お返しだよ！", VoiceSpeaker::Player, 60, 4.0f,
         1.25f, VoiceAudioData::kBulletReflectMp3Base64,
         &voice.bulletReflect},
        {"hurt", "いたっ！っ……痛い！", VoiceSpeaker::Player, 70, 4.0f,
         2.43f, VoiceAudioData::kHurtMp3Base64, &voice.hurt},
        {"enemyDown", "今がチャンス！いけいけいけ！", VoiceSpeaker::Player,
         80, 5.0f, 2.35f, VoiceAudioData::kEnemyDownMp3Base64,
         &voice.enemyDown},
        {"meleeCharge", "うおおっ！引き裂いてやる！死ね！死ね！",
         VoiceSpeaker::Enemy, 40, 5.0f, 4.14f,
         VoiceAudioData::kMeleeChargeMp3Base64, &voice.meleeCharge},
        {"shooterLock", "見えている……さあ、燃えろ。燃えろ！",
         VoiceSpeaker::Enemy, 40, 5.0f, 3.59f,
         VoiceAudioData::kShooterLockMp3Base64, &voice.shooterLock},
        {"bruteShockwave", "うおおおっ！全部ぶっ壊す！全部だ！",
         VoiceSpeaker::Enemy, 45, 5.0f, 3.40f,
         VoiceAudioData::kBruteShockwaveMp3Base64, &voice.bruteShockwave},
        {"shieldBlock", "ふん……哀れだな！憎しみはその程度か！",
         VoiceSpeaker::Enemy, 45, 4.0f, 3.21f,
         VoiceAudioData::kShieldBlockMp3Base64, &voice.shieldBlock},
        {"shieldBreak", "何だと！俺の盾が！ぶっ殺してやる！",
         VoiceSpeaker::Enemy, 75, 5.0f, 2.85f,
         VoiceAudioData::kShieldBreakMp3Base64, &voice.shieldBreak},
        {"bossDown", "ぐああっ！貴様……俺を倒すだと？！",
         VoiceSpeaker::Boss, 100, 5.0f, 3.72f,
         VoiceAudioData::kBossDownMp3Base64, &voice.bossDown},
        {"bossRecover", "この世界ごと消し去る……貴様もろとも！",
         VoiceSpeaker::Boss, 100, 5.0f, 3.83f,
         VoiceAudioData::kBossRecoverMp3Base64, &voice.bossRecover},
    }};
}

/// @brief Base64文字列をバイト列へ戻す。失敗時は空を返す。
std::vector<std::uint8_t> DecodeVoiceBase64(const char* text)
{
    const auto valueOf = [](char character) -> int {
        if (character >= 'A' && character <= 'Z') {
            return character - 'A';
        }
        if (character >= 'a' && character <= 'z') {
            return character - 'a' + 26;
        }
        if (character >= '0' && character <= '9') {
            return character - '0' + 52;
        }
        if (character == '+') {
            return 62;
        }
        if (character == '/') {
            return 63;
        }
        return -1;
    };
    std::vector<std::uint8_t> bytes;
    int accumulator = 0;
    int bits = 0;
    for (const char* cursor = text; *cursor != '\0'; ++cursor) {
        if (*cursor == '=') {
            break;
        }
        const int value = valueOf(*cursor);
        if (value < 0) {
            continue;
        }
        accumulator = (accumulator << 6) | value;
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            bytes.push_back(static_cast<std::uint8_t>(
                (accumulator >> bits) & 0xFF));
        }
    }
    return bytes;
}

/// @brief 埋め込みボイスを設定パスの場所へ書き出す。
/// @details 初回起動で assets/Audio/voice/ へ実ファイルとして置き、
///          以後は通常の音声ファイルとして読めるようにする。
bool ExtractEmbeddedVoice(const std::string& path,
                          const std::vector<std::uint8_t>& bytes)
{
    if (path.empty() || bytes.empty()) {
        return false;
    }
    try {
        const std::filesystem::path filePath =
            std::filesystem::u8path(path);
        if (filePath.has_parent_path()) {
            std::filesystem::create_directories(filePath.parent_path());
        }
        std::ofstream file(filePath, std::ios::binary);
        if (!file) {
            return false;
        }
        file.write(reinterpret_cast<const char*>(bytes.data()),
                   static_cast<std::streamsize>(bytes.size()));
        return file.good();
    } catch (...) {
        return false;
    }
}

} // namespace

AudioManager::~AudioManager()
{
    ReleaseAll();
}

void AudioManager::Initialize(const TuningConfig& tuningConfig)
{
    tuningConfig_ = &tuningConfig;
    if (isInitialized_) {
        return;
    }
    isInitialized_ = true;
    LoadMusic();
    LoadEffects();
    LoadVoices();
    ApplyMusicVolumes();
}

void AudioManager::Reload(const TuningConfig& tuningConfig)
{
    ReleaseAll();
    isInitialized_ = false;
    Initialize(tuningConfig);
}

void AudioManager::LoadMusic()
{
    // 再生開始をビート位相の原点にする。
    musicElapsedSeconds_ = 0.0f;
    const AudioTuning& audio = tuningConfig_->GetValues().audio;
    const auto loadMusic = [this, &audio](const char* label,
                                          const AudioFileTuning& tuning,
                                          bool isThin) {
        if (!tuning.path.empty()) {
            const char* matchedEffectName = nullptr;
            if (IsEffectSoundPath(audio, tuning.path, matchedEffectName)) {
                DebugLog::Write(
                    "Audio: %s BGMに効果音ファイルが指定されているため"
                    "合成BGMを使う path=%s effect=%s\n",
                    label, tuning.path.c_str(),
                    matchedEffectName != nullptr ? matchedEffectName : "?");
            } else {
                const std::string resolvedPath =
                    tuningConfig_->ResolveAssetPath(tuning.path);
                const float duration = WavDurationSeconds(resolvedPath);
                if (duration > 0.0f && duration < 4.0f) {
                    DebugLog::Write(
                        "Audio: %s BGMが短すぎるため合成BGMを使う "
                        "path=%s duration=%.2fs\n",
                        label, tuning.path.c_str(), duration);
                } else {
                    const int handle =
                        LoadConfiguredSound(tuning, tuningConfig_);
                    if (handle != -1) {
                        DebugLog::Write(
                            "Audio: %s BGMをループ再生 path=%s "
                            "duration=%.2fs\n",
                            label, tuning.path.c_str(), duration);
                        return handle;
                    }
                }
            }
        } else {
            DebugLog::Write("Audio: %s BGMは合成音をループ再生\n", label);
        }
        return LoadPcmAsSound(SynthesizeMusic(isThin));
    };
    titleMusicHandle_ = loadMusic("title", audio.titleMusic, true);
    battleMusicHandle_ = loadMusic("battle", audio.battleMusic, false);
    titleMusicBaseFrequency_ = titleMusicHandle_ != -1
                                   ? GetFrequencySoundMem(titleMusicHandle_)
                                   : 0;
    battleMusicBaseFrequency_ =
        battleMusicHandle_ != -1
            ? GetFrequencySoundMem(battleMusicHandle_)
            : 0;

    // 両方を同時にループさせ、音量だけで切り替えて拍をずらさない。
    if (titleMusicHandle_ != -1) {
        ChangeVolumeSoundMem(0, titleMusicHandle_);
        PlaySoundMem(titleMusicHandle_, DX_PLAYTYPE_LOOP, TRUE);
    }
    if (battleMusicHandle_ != -1) {
        ChangeVolumeSoundMem(0, battleMusicHandle_);
        PlaySoundMem(battleMusicHandle_, DX_PLAYTYPE_LOOP, TRUE);
    }
}

void AudioManager::LoadEffects()
{
    for (size_t i = 0; i < effectPools_.size(); ++i) {
        const SynthesizedEffect synthesized =
            SynthesizeEffect(static_cast<SoundEffect>(i));
        EffectVoicePool& pool = effectPools_[i];
        pool.baseVolume = synthesized.baseVolume;
        pool.minimumIntervalSeconds = MinimumIntervalSeconds(
            static_cast<SoundEffect>(i),
            synthesized.minimumIntervalSeconds);
        pool.voiceCount = std::clamp(synthesized.voiceCount, 1,
                                     EffectVoicePool::kMaxVoices);
        if (IsOneShotEffect(static_cast<SoundEffect>(i))) {
            pool.voiceCount = 1;
        }
        pool.nextVoiceIndex = 0;
        pool.lastPlayedSeconds = -10.0f;
        pool.lastLoggedSeconds = -10.0f;
        pool.suppressedLogCount = 0;

        const AudioFileTuning& effectTuning = AudioTuningFor(
            tuningConfig_->GetValues().audio,
            static_cast<SoundEffect>(i));
        if (!effectTuning.path.empty()) {
            DebugLog::Write("Audio: SEファイル effect=%s path=%s\n",
                            SoundEffectName(static_cast<SoundEffect>(i)),
                            effectTuning.path.c_str());
        }
        int originalHandle =
            LoadConfiguredSound(effectTuning, tuningConfig_);
        if (originalHandle == -1) {
            originalHandle = LoadPcmAsSound(synthesized.pcm);
        }
        pool.handles[0] = originalHandle;
        pool.baseFrequency = originalHandle != -1
                                 ? GetFrequencySoundMem(originalHandle)
                                 : 0;
        if (originalHandle == -1) {
            pool.voiceCount = 0;
            continue;
        }
        // 複製ハンドルを用意し、同じ音を少しだけ重ねられるようにする。
        for (int voice = 1; voice < pool.voiceCount; ++voice) {
            pool.handles[static_cast<size_t>(voice)] =
                DuplicateSoundMem(originalHandle, 1);
        }
    }
}


void AudioManager::LoadVoices()
{
    voiceHandles_.fill(-1);
    voiceLastPlayedSeconds_.fill(-10.0f);
    voiceChannels_ = {};
    pendingVoice_ = PendingVoice{};
    lastEnemyVoiceStartedSeconds_ = -10.0f;
    subtitleText_ = nullptr;
    subtitleRemainingSeconds_ = 0.0f;
    if (tuningConfig_ == nullptr) {
        return;
    }
    const VoiceTuning& voice = tuningConfig_->GetValues().voice;
    const auto definitions = VoiceDefinitions(voice);
    for (size_t i = 0; i < definitions.size(); ++i) {
        const VoiceDefinition& definition = definitions[i];
        const VoiceLineTuning& lineTuning = *definition.tuning;
        int handle = -1;
        if (!lineTuning.path.empty()) {
            const std::string resolvedPath =
                tuningConfig_->ResolveAssetPath(lineTuning.path);
            handle = LoadSoundMem(resolvedPath.c_str());
            if (handle == -1) {
                // 既定ファイルが未配置なら埋め込み音声を書き出して読む。
                // 差し替え先として実ファイルが残るため、エディタでも
                // そのまま確認・置換できる。
                const std::vector<std::uint8_t> bytes =
                    DecodeVoiceBase64(definition.embeddedBase64);
                if (ExtractEmbeddedVoice(lineTuning.path, bytes)) {
                    handle = LoadSoundMem(lineTuning.path.c_str());
                }
                if (handle == -1 && !bytes.empty()) {
                    handle = LoadSoundMemByMemImage(
                        bytes.data(), static_cast<int>(bytes.size()));
                }
            }
        }
        if (handle == -1) {
            const std::vector<std::uint8_t> bytes =
                DecodeVoiceBase64(definition.embeddedBase64);
            if (!bytes.empty()) {
                handle = LoadSoundMemByMemImage(
                    bytes.data(), static_cast<int>(bytes.size()));
            }
        }
        voiceHandles_[i] = handle;
        DebugLog::Write("Audio: ボイス読み込み line=%s path=%s handle=%d\n",
                        definition.key, lineTuning.path.c_str(), handle);
    }
}

void AudioManager::PlayVoice(VoiceLine line)
{
    PlayVoiceInternal(line, 0.0f, 1.0f, 0.0f);
}

void AudioManager::PlayVoiceAt(VoiceLine line, float sourceX, float sourceZ,
                               float listenerX, float listenerZ,
                               float forwardX, float forwardZ)
{
    float pan = 0.0f;
    float volumeScale = 1.0f;
    float distance = 0.0f;
    if (tuningConfig_ != nullptr &&
        tuningConfig_->GetValues().voice.positionalEnabled) {
        const VoiceTuning& voice = tuningConfig_->GetValues().voice;
        const float deltaX = sourceX - listenerX;
        const float deltaZ = sourceZ - listenerZ;
        distance = std::sqrt(deltaX * deltaX + deltaZ * deltaZ);
        const float forwardLength =
            std::sqrt(forwardX * forwardX + forwardZ * forwardZ);
        if (distance > 0.001f && forwardLength > 0.001f) {
            const float normalizedForwardX = forwardX / forwardLength;
            const float normalizedForwardZ = forwardZ / forwardLength;
            // 右方向は前方を上から見て時計回りに90度回した向き。
            const float rightX = normalizedForwardZ;
            const float rightZ = -normalizedForwardX;
            const float side =
                (deltaX * rightX + deltaZ * rightZ) / distance;
            pan = std::clamp(
                side * std::clamp(voice.panStrength, 0.0f, 2.0f),
                -1.0f, 1.0f);
        }
        const float attenuation =
            std::clamp(voice.distanceAttenuation, 0.0f, 3.0f);
        volumeScale = std::clamp(
            1.0f / (1.0f + distance * 0.08f * attenuation), 0.25f, 1.0f);
    }
    PlayVoiceInternal(line, pan, volumeScale, distance);
}

int AudioManager::ActiveVoiceCount() const
{
    int count = 0;
    for (const VoiceChannel& channel : voiceChannels_) {
        if (channel.handle != -1 && CheckSoundMem(channel.handle) != 0) {
            ++count;
        }
    }
    return count;
}

bool AudioManager::StartVoice(VoiceLine line, float pan, float volumeScale)
{
    const VoiceTuning& voice = tuningConfig_->GetValues().voice;
    const size_t index = static_cast<size_t>(line);
    const auto definitions = VoiceDefinitions(voice);
    const VoiceDefinition& definition = definitions[index];
    const VoiceLineTuning& lineTuning = *definition.tuning;
    const int handle = voiceHandles_[index];
    if (handle == -1) {
        return false;
    }
    const int maxSimultaneous =
        std::clamp(voice.maxSimultaneousVoices, 1, 2);
    VoiceChannel* freeChannel = nullptr;
    for (int i = 0; i < maxSimultaneous; ++i) {
        VoiceChannel& channel = voiceChannels_[static_cast<size_t>(i)];
        if (channel.handle == -1 || CheckSoundMem(channel.handle) == 0) {
            freeChannel = &channel;
            break;
        }
    }
    if (freeChannel == nullptr) {
        return false;
    }
    const float volume = masterVolume_ * seVolume_ *
                         std::clamp(voice.volume, 0.0f, 2.0f) *
                         std::clamp(lineTuning.volume, 0.0f, 2.0f) *
                         std::clamp(volumeScale, 0.0f, 1.0f);
    ChangeVolumeSoundMem(ToDxLibVolume(volume), handle);
    // パンは左が-255、右が255。プレイヤーボイスは中央（0）。
    ChangePanSoundMem(
        static_cast<int>(std::clamp(pan, -1.0f, 1.0f) * 255.0f), handle);
    StopSoundMem(handle);
    PlaySoundMem(handle, DX_PLAYTYPE_BACK, TRUE);
    freeChannel->handle = handle;
    freeChannel->priority = definition.priority;
    freeChannel->isPlayer = definition.speaker == VoiceSpeaker::Player;
    lastVoiceStartedSeconds_ = elapsedSeconds_;
    if (definition.speaker != VoiceSpeaker::Player) {
        lastEnemyVoiceStartedSeconds_ = elapsedSeconds_;
    }
    voiceLastPlayedSeconds_[index] = elapsedSeconds_;
    if (voice.subtitlesEnabled) {
        subtitleText_ = definition.subtitle;
        subtitleSpeaker_ = definition.speaker;
        subtitleRemainingSeconds_ =
            std::clamp(definition.durationSeconds *
                           std::clamp(voice.subtitleSecondsScale, 0.2f, 3.0f),
                       0.3f, 12.0f);
    } else {
        subtitleText_ = nullptr;
        subtitleRemainingSeconds_ = 0.0f;
    }
    return true;
}

void AudioManager::TryPlayPendingVoice()
{
    if (!pendingVoice_.isActive || tuningConfig_ == nullptr || isMuted_) {
        return;
    }
    if (elapsedSeconds_ > pendingVoice_.expiresSeconds) {
        pendingVoice_.isActive = false;
        return;
    }
    const VoiceTuning& voice = tuningConfig_->GetValues().voice;
    if (!voice.enabled) {
        pendingVoice_.isActive = false;
        return;
    }
    // プレイヤーボイス再生中は敵ボイスを出さない。
    for (const VoiceChannel& channel : voiceChannels_) {
        if (channel.isPlayer && channel.handle != -1 &&
            CheckSoundMem(channel.handle) != 0) {
            return;
        }
    }
    if (ActiveVoiceCount() >=
        std::clamp(voice.maxSimultaneousVoices, 1, 2)) {
        return;
    }
    if (elapsedSeconds_ - lastEnemyVoiceStartedSeconds_ <
        std::clamp(voice.enemyIntervalSeconds, 0.0f, 10.0f)) {
        return;
    }
    if (elapsedSeconds_ - lastVoiceStartedSeconds_ <
        std::clamp(voice.minIntervalSeconds, 0.0f, 5.0f)) {
        return;
    }
    const PendingVoice pending = pendingVoice_;
    pendingVoice_.isActive = false;
    StartVoice(pending.line, pending.pan, pending.volumeScale);
}

void AudioManager::PlayVoiceInternal(VoiceLine line, float pan,
                                     float volumeScale, float distance)
{
    if (!isInitialized_) {
        if (tuningConfig_ == nullptr) {
            return;
        }
        Initialize(*tuningConfig_);
    }
    if (isMuted_ || tuningConfig_ == nullptr || line < VoiceLine::CoinThrow ||
        line >= VoiceLine::Count) {
        return;
    }
    const VoiceTuning& voice = tuningConfig_->GetValues().voice;
    if (!voice.enabled) {
        return;
    }
    const size_t index = static_cast<size_t>(line);
    const auto definitions = VoiceDefinitions(voice);
    const VoiceDefinition& definition = definitions[index];
    const VoiceLineTuning& lineTuning = *definition.tuning;
    if (!lineTuning.enabled) {
        return;
    }
    // 頻出する状況は間引く。後回し中の同じ状況も重ねない。
    if (elapsedSeconds_ - voiceLastPlayedSeconds_[index] <
        definition.cooldownSeconds) {
        return;
    }
    if (pendingVoice_.isActive && pendingVoice_.line == line) {
        return;
    }
    const bool isPlayer = definition.speaker == VoiceSpeaker::Player;
    if (isPlayer) {
        // プレイヤーが最優先。敵ボイスは止めて割り込み、後回し中の
        // 敵ボイスも保持時間内だけ待たせる。
        for (VoiceChannel& channel : voiceChannels_) {
            if (!channel.isPlayer && channel.handle != -1 &&
                CheckSoundMem(channel.handle) != 0) {
                StopSoundMem(channel.handle);
                channel.handle = -1;
                channel.priority = -1;
            }
        }
        if (ActiveVoiceCount() >=
            std::clamp(voice.maxSimultaneousVoices, 1, 2)) {
            // プレイヤー同士は重要度で割り込む。弱いものは捨てる。
            VoiceChannel* weakest = nullptr;
            for (VoiceChannel& channel : voiceChannels_) {
                if (channel.handle != -1 &&
                    CheckSoundMem(channel.handle) != 0 &&
                    (weakest == nullptr ||
                     channel.priority < weakest->priority)) {
                    weakest = &channel;
                }
            }
            if (weakest == nullptr ||
                definition.priority <= weakest->priority) {
                return;
            }
            StopSoundMem(weakest->handle);
            weakest->handle = -1;
            weakest->priority = -1;
        }
        StartVoice(line, 0.0f, 1.0f);
        return;
    }
    // 敵ボイス。プレイヤー再生中・同時数上限・敵全体の間隔に
    // 掛かったら捨てずに1件だけ後回しにする。近接・大型・盾持ちの
    // 攻撃開始が、プレイヤーの掛け声に弾かれて一度も聞こえない
    // 状態を防ぐため。保持時間を過ぎたら破棄する。
    bool isPlayerPlaying = false;
    for (const VoiceChannel& channel : voiceChannels_) {
        if (channel.isPlayer && channel.handle != -1 &&
            CheckSoundMem(channel.handle) != 0) {
            isPlayerPlaying = true;
        }
    }
    const bool canStartNow =
        !isPlayerPlaying &&
        ActiveVoiceCount() <
            std::clamp(voice.maxSimultaneousVoices, 1, 2) &&
        elapsedSeconds_ - lastEnemyVoiceStartedSeconds_ >=
            std::clamp(voice.enemyIntervalSeconds, 0.0f, 10.0f) &&
        elapsedSeconds_ - lastVoiceStartedSeconds_ >=
            std::clamp(voice.minIntervalSeconds, 0.0f, 5.0f);
    if (canStartNow) {
        StartVoice(line, pan, volumeScale);
        return;
    }
    const float pendingSeconds =
        std::clamp(voice.pendingSeconds, 0.0f, 5.0f);
    if (pendingSeconds <= 0.0f) {
        return;
    }
    const bool isBetterPending =
        !pendingVoice_.isActive ||
        definition.priority > pendingVoice_.priority ||
        (definition.priority == pendingVoice_.priority &&
         distance < pendingVoice_.distance);
    if (isBetterPending) {
        pendingVoice_.isActive = true;
        pendingVoice_.line = line;
        pendingVoice_.pan = pan;
        pendingVoice_.volumeScale = volumeScale;
        pendingVoice_.distance = distance;
        pendingVoice_.priority = definition.priority;
        pendingVoice_.expiresSeconds = elapsedSeconds_ + pendingSeconds;
    }
}

const char* AudioManager::GetSubtitleText() const
{
    if (tuningConfig_ == nullptr ||
        !tuningConfig_->GetValues().voice.enabled ||
        !tuningConfig_->GetValues().voice.subtitlesEnabled ||
        subtitleRemainingSeconds_ <= 0.0f) {
        return nullptr;
    }
    return subtitleText_;
}

void AudioManager::Update(float deltaTime, MusicMode mode, float slowMotionRate)
{
    if (!isInitialized_) {
        if (tuningConfig_ == nullptr) {
            return;
        }
        Initialize(*tuningConfig_);
    }
    const float clampedDeltaTime = std::clamp(deltaTime, 0.0f, 0.1f);
    elapsedSeconds_ += clampedDeltaTime;
    if (subtitleRemainingSeconds_ > 0.0f) {
        subtitleRemainingSeconds_ =
            std::max(0.0f, subtitleRemainingSeconds_ - clampedDeltaTime);
        if (subtitleRemainingSeconds_ <= 0.0f) {
            subtitleText_ = nullptr;
        }
    }
    musicElapsedSeconds_ += clampedDeltaTime;
    TryPlayPendingVoice();

    float titleTarget = 0.0f;
    float battleTarget = 0.0f;
    switch (mode) {
    case MusicMode::Title:
        titleTarget = 0.46f;
        break;
    case MusicMode::Battle: {
        // スローモーション中は音量を落とし、世界が遠のいた感じにする。
        const float slowRate = std::clamp(slowMotionRate, 0.0f, 1.0f);
        battleTarget = 0.82f * (1.0f - 0.58f * slowRate);
        break;
    }
    case MusicMode::Result:
        // リザルトでは両方を弱めて止め、ジングルを聞かせる。
        titleTarget = 0.0f;
        battleTarget = 0.0f;
        break;
    }

    // スロー時のBGMローパス近似。DxLibに音声フィルタが無いため、
    // 再生周波数を下げて高音域を落とし、水中のような籠りを作る。
    {
        const float strength =
            tuningConfig_ != nullptr
                ? std::clamp(
                      tuningConfig_->GetValues().audio.slowLowPassStrength,
                      0.0f, 2.0f)
                : 1.0f;
        const float target =
            mode == MusicMode::Battle
                ? std::clamp(slowMotionRate, 0.0f, 1.0f) * strength
                : 0.0f;
        const float follow = 1.0f - std::exp(-clampedDeltaTime * 7.0f);
        slowLowPassAmount_ +=
            (std::clamp(target, 0.0f, 1.0f) - slowLowPassAmount_) * follow;
        const float pitchRate = 1.0f - 0.28f * slowLowPassAmount_;
        if (battleMusicHandle_ != -1 && battleMusicBaseFrequency_ > 0) {
            SetFrequencySoundMem(
                static_cast<int>(battleMusicBaseFrequency_ * pitchRate),
                battleMusicHandle_);
        }
        if (titleMusicHandle_ != -1 && titleMusicBaseFrequency_ > 0) {
            SetFrequencySoundMem(titleMusicBaseFrequency_,
                                 titleMusicHandle_);
        }
    }

    // 約1秒で切り替わる速さでフェードする。
    const float maxDelta = clampedDeltaTime * 1.15f;
    titleMusicVolume_ = Approach(titleMusicVolume_, titleTarget, maxDelta);
    battleMusicVolume_ = Approach(battleMusicVolume_, battleTarget, maxDelta);
    ApplyMusicVolumes();
}

float AudioManager::SixteenthNoteSeconds() const
{
    return 60.0f / kMusicTempoBpm / 4.0f;
}

float AudioManager::QuantizeDelayToBeat(float desiredDelaySeconds) const
{
    const float grid = SixteenthNoteSeconds();
    const float target = musicElapsedSeconds_ +
                         std::max(0.0f, desiredDelaySeconds);
    // 最寄りの16分音符へ寄せる。ずれは最大で半グリッド（約0.05秒）に
    // 収まるため、頂点への到達感を壊さずにビートへ乗る。
    const float quantized = std::round(target / grid) * grid;
    return std::max(0.0f, quantized - musicElapsedSeconds_);
}

void AudioManager::ApplyMusicVolumes()
{
    const float master = (isMuted_ ? 0.0f : masterVolume_) * bgmVolume_;
    const AudioTuning* audio =
        tuningConfig_ != nullptr ? &tuningConfig_->GetValues().audio : nullptr;
    const float titleVolume =
        audio != nullptr ? audio->titleMusic.volume : 1.0f;
    const float battleVolume =
        audio != nullptr ? audio->battleMusic.volume : 1.0f;
    if (titleMusicHandle_ != -1) {
        ChangeVolumeSoundMem(
            ToDxLibVolume(titleMusicVolume_ * master * titleVolume),
            titleMusicHandle_);
    }
    if (battleMusicHandle_ != -1) {
        ChangeVolumeSoundMem(
            ToDxLibVolume(battleMusicVolume_ * master * battleVolume),
            battleMusicHandle_);
    }
}

void AudioManager::Play(SoundEffect effect, float volumeScale,
                        float pitchScale)
{
    if (!isInitialized_) {
        if (tuningConfig_ == nullptr) {
            return;
        }
        Initialize(*tuningConfig_);
    }
    if (isMuted_ || effect < SoundEffect::Shoot ||
        effect >= SoundEffect::Count) {
        return;
    }
    EffectVoicePool& pool = effectPools_[static_cast<size_t>(effect)];
    pool.voiceCount =
        std::clamp(pool.voiceCount, 0, EffectVoicePool::kMaxVoices);
    if (pool.voiceCount <= 0) {
        return;
    }
    pool.nextVoiceIndex =
        ((pool.nextVoiceIndex % pool.voiceCount) + pool.voiceCount) %
        pool.voiceCount;
    if (elapsedSeconds_ - pool.lastPlayedSeconds <
        pool.minimumIntervalSeconds) {
        ++pool.suppressedLogCount;
        return;
    }

    // 空いているボイスを優先し、全て使用中なら最も古い順に上書きする。
    int selectedVoice = -1;
    for (int offset = 0; offset < pool.voiceCount; ++offset) {
        const int voice = (pool.nextVoiceIndex + offset) % pool.voiceCount;
        const int handle = pool.handles[static_cast<size_t>(voice)];
        if (handle != -1 && CheckSoundMem(handle) == 0) {
            selectedVoice = voice;
            break;
        }
    }
    if (selectedVoice < 0) {
        selectedVoice = pool.nextVoiceIndex % pool.voiceCount;
    }
    selectedVoice = std::clamp(selectedVoice, 0, pool.voiceCount - 1);
    pool.nextVoiceIndex = (selectedVoice + 1) % pool.voiceCount;

    const int handle = pool.handles[static_cast<size_t>(selectedVoice)];
    if (handle == -1) {
        return;
    }
    const float configuredVolume =
        tuningConfig_ != nullptr
            ? AudioTuningFor(tuningConfig_->GetValues().audio, effect).volume
            : 1.0f;
    const float volume = pool.baseVolume * masterVolume_ * seVolume_ * configuredVolume *
                         std::clamp(volumeScale, 0.0f, 1.0f);
    ChangeVolumeSoundMem(ToDxLibVolume(volume), handle);
    if (pool.baseFrequency > 0) {
        // 前回のピッチが残らないよう、毎回基準から掛け直す。
        SetFrequencySoundMem(
            static_cast<int>(pool.baseFrequency *
                             std::clamp(pitchScale, 0.5f, 2.0f)),
            handle);
    }
    // 前回の再生状態やループ指定が残っていても、必ず頭から1回だけ鳴らす。
    StopSoundMem(handle);
    PlaySoundMem(handle, DX_PLAYTYPE_BACK, TRUE);
    pool.lastPlayedSeconds = elapsedSeconds_;
    if (elapsedSeconds_ - pool.lastLoggedSeconds >= 2.0f) {
        DebugLog::Write(
            "Audio: SE再生 effect=%s time=%.2fs suppressed=%d path=%s\n",
            SoundEffectName(effect), elapsedSeconds_,
            pool.suppressedLogCount,
            tuningConfig_ != nullptr
                ? AudioTuningFor(tuningConfig_->GetValues().audio, effect)
                      .path.c_str()
                : "");
        pool.lastLoggedSeconds = elapsedSeconds_;
        pool.suppressedLogCount = 0;
    } else {
        ++pool.suppressedLogCount;
    }
}

void AudioManager::SetMasterVolume(float volume)
{
    masterVolume_ = std::clamp(volume, 0.0f, 1.0f);
    ApplyMusicVolumes();
}

void AudioManager::SetVolumes(float master, float bgm, float se)
{
    masterVolume_ = std::clamp(master, 0.0f, 1.0f);
    bgmVolume_ = std::clamp(bgm, 0.0f, 1.0f);
    seVolume_ = std::clamp(se, 0.0f, 1.0f);
    ApplyMusicVolumes();
}

void AudioManager::StopAll()
{
    titleMusicVolume_ = 0.0f;
    battleMusicVolume_ = 0.0f;
    if (titleMusicHandle_ != -1) {
        ChangeVolumeSoundMem(0, titleMusicHandle_);
        StopSoundMem(titleMusicHandle_);
    }
    if (battleMusicHandle_ != -1) {
        ChangeVolumeSoundMem(0, battleMusicHandle_);
        StopSoundMem(battleMusicHandle_);
    }
    for (EffectVoicePool& pool : effectPools_) {
        for (int handle : pool.handles) {
            if (handle != -1) {
                StopSoundMem(handle);
            }
        }
    }
    for (int handle : voiceHandles_) {
        if (handle != -1) {
            StopSoundMem(handle);
        }
    }
    subtitleText_ = nullptr;
    subtitleRemainingSeconds_ = 0.0f;
    voiceChannels_ = {};
    pendingVoice_.isActive = false;
    DebugLog::Write("Audio: 全ての音声を停止 time=%.2fs\n",
                    elapsedSeconds_);
}

void AudioManager::ReleaseAll()
{
    StopAll();
    if (titleMusicHandle_ != -1) {
        DeleteSoundMem(titleMusicHandle_);
        titleMusicHandle_ = -1;
    }
    if (battleMusicHandle_ != -1) {
        DeleteSoundMem(battleMusicHandle_);
        battleMusicHandle_ = -1;
    }
    for (EffectVoicePool& pool : effectPools_) {
        for (int& handle : pool.handles) {
            if (handle != -1) {
                DeleteSoundMem(handle);
                handle = -1;
            }
        }
        pool.voiceCount = 0;
    }
    for (int& handle : voiceHandles_) {
        if (handle != -1) {
            DeleteSoundMem(handle);
            handle = -1;
        }
    }
    voiceChannels_ = {};
}
