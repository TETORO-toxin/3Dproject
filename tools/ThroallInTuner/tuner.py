# -*- coding: utf-8 -*-
"""THROALL`IN 外部エディタ。

Unity Editor風のレイアウトで、config/tuning.json を編集する。
Python標準ライブラリだけで動く。ゲーム本体とは別プロセスで起動する。
"""

import copy
import hashlib
import json
import math
import os
import signal
import queue
import shutil
import re
import struct
import subprocess
import threading
import traceback
import urllib.request
import sys
import time
import tkinter as tk
import wave
import zlib
from datetime import datetime
from pathlib import Path
from tkinter import colorchooser, filedialog, messagebox, ttk

try:
    import winsound
except ImportError:  # Windows以外では試聴を外部プレイヤーへ任せる
    winsound = None

try:
    # 任意導入。無くても「VRMを入れる」ボタンで同じことができる。
    from tkinterdnd2 import DND_FILES, TkinterDnD
except ImportError:
    DND_FILES = None
    TkinterDnD = None


# ---------------------------------------------------------------------------
# 既定値。ゲーム側 Sys/TuningConfig.h の既定値と一致させる。
# ---------------------------------------------------------------------------

def _vec(x=0.0, y=0.0, z=0.0):
    return {"x": x, "y": y, "z": z}


def _color(red, green, blue):
    return {"red": red, "green": green, "blue": blue}


def _animation(path, duration):
    return {"path": path, "durationSeconds": duration, "sourcePath": ""}


def _audio():
    return {"path": "", "volume": 1.0}


def _effect():
    return {
        "path": "",
        "scale": 1.0,
        "offset": _vec(),
        "rotationDegrees": _vec(),
        "speed": 1.0,
    }


VOICE_LINE_KEYS = [
    ("coinThrow", "プレイヤー：コイン投げ"),
    ("ricochet", "プレイヤー：跳弾成功"),
    ("just", "プレイヤー：ジャスト"),
    ("placedDetonate", "プレイヤー：置きコイン起爆"),
    ("weakMark", "プレイヤー：弱点マーク"),
    ("bulletReflect", "プレイヤー：弾反射"),
    ("hurt", "プレイヤー：被弾"),
    ("enemyDown", "プレイヤー：敵ダウン"),
    ("meleeCharge", "近接敵：突進前"),
    ("shooterLock", "射撃敵：撃つ前"),
    ("bruteShockwave", "大型敵：衝撃波前"),
    ("shieldBlock", "盾持ち敵：防いだ時"),
    ("shieldBreak", "盾持ち敵：盾が崩れた時"),
    ("bossDown", "ボス：ダウン時"),
    ("bossRecover", "ボス：復帰時"),
]


def _voice_line(key):
    return {
        "enabled": True,
        "path": f"assets/Audio/voice/{_voice_file_name(key)}",
        "volume": 1.0,
    }


def _voice_file_name(key):
    names = {
        "coinThrow": "coin_throw.mp3", "ricochet": "ricochet.mp3",
        "just": "just.mp3", "placedDetonate": "placed_detonate.mp3",
        "weakMark": "weak_mark.mp3", "bulletReflect": "bullet_reflect.mp3",
        "hurt": "hurt.mp3", "enemyDown": "enemy_down.mp3",
        "meleeCharge": "melee_charge.mp3", "shooterLock": "shooter_lock.mp3",
        "bruteShockwave": "brute_shockwave.mp3",
        "shieldBlock": "shield_block.mp3", "shieldBreak": "shield_break.mp3",
        "bossDown": "boss_down.mp3", "bossRecover": "boss_recover.mp3",
    }
    return names[key]

AUDIO_EFFECT_KEYS = [
    ("shoot", "銃撃"),
    ("coinThrow", "コイン投げ"),
    ("coinHit", "コイン命中"),
    ("reflect", "通常反射"),
    ("justReflect", "ジャスト反射"),
    ("enemyHit", "敵命中"),
    ("enemyKill", "敵撃破"),
    ("playerHurt", "被弾"),
    ("dodge", "回避"),
    ("jump", "ジャンプ"),
    ("land", "着地"),
    ("lockOn", "ロックオン"),
    ("waveStart", "ウェーブ開始"),
    ("missionClear", "クリア"),
    ("gameOver", "ゲームオーバー"),
    ("uiConfirm", "UI決定"),
    ("enemyShoot", "敵射撃"),
    ("projectilePass", "弾通過"),
    ("styleRankUp", "スタイルランク上昇"),
    ("aim", "構え"),
    ("dryFire", "空撃ち"),
    ("reloadStart", "リロード開始"),
    ("reloadComplete", "リロード完了"),
    ("coinOmen1", "コイン予兆音1"),
    ("coinOmen2", "コイン予兆音2"),
    ("coinOmen3", "コイン予兆音3"),
    ("coinOmen4", "コイン予兆音4"),
    ("coinOmen5", "コイン予兆音5"),
    ("titleIntroShoot", "タイトル：起動アニメーションの銃声"),
    ("titleIntroReflect", "タイトル：コイン反射"),
    ("titleLogoLand", "タイトル：ロゴ着地"),
    ("menuMove", "メニュー移動"),
    ("menuConfirm", "メニュー決定"),
    ("menuCancel", "メニューキャンセル"),
    ("modeSelect", "モード選択"),
    ("loadingStart", "ロード開始"),
    ("loadingComplete", "ロード完了"),
    ("battleStart", "戦闘開始"),
    ("justShot", "ジャスト発射音"),
    ("coinReloadSuccess", "コインリロード成功"),
    ("coinShatter", "コインが砕ける"),
    ("coinShardImpact", "破片の着弾"),
    ("coinPlace", "置きコインを置く"),
    ("coinExplosion", "置きコイン起爆"),
    ("coinChainExplosion", "置きコイン誘爆"),
    ("weakMark", "弱点マーク付与"),
    ("bulletReflect", "敵弾を跳ね返す"),
]

EFFECT_KEYS = [
    ("muzzle", "銃撃マズル"),
    ("coinThrow", "コイン投げ"),
    ("coinHit", "コイン命中"),
    ("reflect", "通常反射"),
    ("justReflect", "ジャスト反射"),
    ("enemyHit", "敵命中"),
    ("enemyKill", "敵撃破"),
    ("playerHurt", "プレイヤー被弾"),
    ("dodge", "回避"),
    ("jump", "ジャンプ"),
    ("land", "着地"),
    ("lockOn", "ロックオン"),
    ("waveStart", "ウェーブ開始"),
    ("missionClear", "クリア"),
    ("gameOver", "ゲームオーバー"),
    ("enemyShoot", "敵射撃"),
]


# ---------------------------------------------------------------------------
# Mixamoアニメーションのリターゲット用ボーン対応表。
# Mixamo名（mixamorig:Hips等）、VRM名（J_Bip_C_Hips等）、
# 一般的な英語名を、共通の部位名へ正規化して対応付ける。
# ---------------------------------------------------------------------------

# 部位名 -> 別名（左右を除いた形、小文字・記号なし）
BONE_ALIASES = {
    "hips": ("hips", "hip", "pelvis", "root", "center", "waistroot"),
    "spine": ("spine", "spine0", "lowerback", "waist", "abdomen"),
    "chest": ("chest", "spine1", "upperback"),
    "upperchest": ("upperchest", "spine2", "chestupper"),
    "neck": ("neck",),
    "head": ("head",),
    "headtop": ("headtop", "headtopend", "headend"),
    "shoulder": ("shoulder", "clavicle", "collar", "collarbone"),
    "upperarm": ("upperarm", "arm", "uparm"),
    "forearm": ("forearm", "lowerarm", "elbow"),
    "hand": ("hand", "wrist"),
    "upperleg": ("upperleg", "upleg", "thigh", "legupper"),
    "lowerleg": ("lowerleg", "leg", "shin", "calf", "knee"),
    "foot": ("foot", "ankle"),
    "toe": ("toe", "toebase", "toes", "ball"),
}
# 指: Mixamoは LeftHandIndex1、VRMは J_Bip_L_Index1 の形。
FINGER_NAMES = ("thumb", "index", "middle", "ring", "pinky", "little")
# 対応が必須の主要部位。欠けたら失敗として理由を出す。
REQUIRED_BONES = ("hips", "spine", "head",
                  "left_upperarm", "right_upperarm",
                  "left_upperleg", "right_upperleg")


def canonical_bone_name(name):
    """ボーン名を共通の部位名（例: left_upperarm）へ正規化する。

    対応表に無い名前は None を返す。
    """
    text = str(name or "").strip()
    # mixamorig:Hips のような名前空間を落とす。
    if ":" in text:
        text = text.rsplit(":", 1)[-1]
    lowered = text.lower()
    # J_Bip_C_Hips / J_Bip_L_UpperArm の接頭辞を落とす。
    for prefix in ("j_bip_", "j_adj_", "j_sec_"):
        if lowered.startswith(prefix):
            lowered = lowered[len(prefix):]
            break
    # J_Bip_C_Hips の C（中心）を落とす。
    if lowered.startswith("c_"):
        lowered = lowered[2:]
    side = ""
    # 左右の判定: left/right、_l_/_r_、末尾の .l/.r、l_/r_ 接頭辞。
    if "left" in lowered:
        side = "left"
        lowered = lowered.replace("left", "")
    elif "right" in lowered:
        side = "right"
        lowered = lowered.replace("right", "")
    else:
        match = re.search(r"(?:^|[_.\- ])([lr])(?:[_.\- ]|$)", lowered)
        if match:
            side = "left" if match.group(1) == "l" else "right"
            lowered = (lowered[:match.start()] + "_"
                       + lowered[match.end():])
    # 記号と空白を除いた形で別名表を引く。
    core = re.sub(r"[^a-z0-9]", "", lowered)
    if not core:
        return None
    # 指: handindex1 / index1 / thumb2 等。
    finger_core = core[4:] if core.startswith("hand") else core
    for finger in FINGER_NAMES:
        if finger_core.startswith(finger):
            rest = finger_core[len(finger):]
            if rest == "" or rest.isdigit():
                joint = rest or "1"
                name_finger = "pinky" if finger == "little" else finger
                return f"{side}_{name_finger}{joint}" if side else None
    for canonical, aliases in BONE_ALIASES.items():
        if core in aliases:
            if canonical in ("shoulder", "upperarm", "forearm", "hand",
                             "upperleg", "lowerleg", "foot", "toe"):
                return f"{side}_{canonical}" if side else None
            return canonical
    return None


def guess_animation_slot(filename, target="player"):
    """ファイル名からアニメーションスロットを推定する。

    推定できない場合は空文字を返す（呼び出し側で選ばせる）。
    """
    text = re.sub(r"[^a-z]", "", str(filename or "").lower())
    rules = (
        ("death", ("death", "die", "dying", "dead")),
        ("down", ("down", "knockdown", "falldown")),
        ("hit", ("hitreaction", "hitreact", "flinch", "hurt",
                 "damage", "stagger", "impact")),
        ("reload", ("reload", "reloading", "magazine")),
        ("coinThrow", ("coin", "toss", "throwcoin")),
        ("shoot", ("shoot", "shooting", "fire", "firing")),
        ("dash", ("dash", "sprint", "fastrun", "runningfast")),
        ("dodge", ("dodge", "roll", "evade", "sprintdodge")),
        ("jump", ("jump", "leap", "falling", "fall")),
        ("aim", ("aim", "aiming", "rifle", "pistol", "gun")),
        ("attack", ("attack", "punch", "kick", "slash", "swing",
                    "strike", "melee")),
        ("move", ("walk", "walking", "run", "running", "jog",
                  "jogging", "move", "locomotion", "strafe")),
        ("idle", ("idle", "stand", "standing", "breathing", "wait")),
    )
    valid = (("idle", "move", "jump", "dodge", "aim", "shoot",
              "coinThrow", "reload", "dash")
             if target == "player" else ("idle", "move", "attack",
                                          "hit", "down", "death"))
    for slot, keywords in rules:
        if slot not in valid:
            continue
        if any(keyword in text for keyword in keywords):
            return slot
    # 敵で aim 系の名前が来たら攻撃として扱う。
    if target.startswith("enemy") and any(
            keyword in text for keyword in
            ("aim", "shoot", "shooting", "gun", "fire")):
        return "attack"
    return ""


def _animator_state(blend, loop):
    return {"blendSeconds": blend, "playbackSpeed": 1.0, "loop": loop,
            "rootMotion": False, "rootMotionScale": 1.0,
            "rootMotionVertical": False}


def _character_animator(blend):
    """アニメーター1体分の既定値。ゲーム側の既定値と一致させる。"""
    return {
        "moveInputThreshold": 0.01,
        "dodgeEnabled": True, "jumpEnabled": True, "aimEnabled": True,
        "attackEnabled": True, "moveEnabled": True, "dashEnabled": True,
        "hitEnabled": True, "downEnabled": True, "deathEnabled": True,
        "states": {
            "idle": _animator_state(blend, True),
            "move": _animator_state(blend, True),
            "jump": _animator_state(blend, False),
            "dodge": _animator_state(blend, False),
            "aim": _animator_state(blend, False),
            "attack": _animator_state(blend, False),
            "shoot": _animator_state(0.05 if blend else 0.0, False),
            "coinThrow": _animator_state(0.08 if blend else 0.0, False),
            "reload": _animator_state(0.12 if blend else 0.0, False),
            "dash": _animator_state(0.12 if blend else 0.0, True),
            "hit": _animator_state(0.08 if blend else 0.0, False),
            "down": _animator_state(0.18 if blend else 0.0, True),
            "death": _animator_state(0.12 if blend else 0.0, False),
        },
    }


def _enemy_type(scale, hit_points, move_speed, attack_damage,
                attack_cooldown, capsule_radius, capsule_height,
                attack_hit_timing_rate=0.45):
    """敵1種類分の既定値。モデルとアニメーションは空欄＝敵共通を使う。"""
    return {
        "scale": scale, "offset": _vec(), "hitPoints": hit_points,
        "moveSpeed": move_speed, "attackDamage": attack_damage,
        "attackCooldownSeconds": attack_cooldown,
        "capsuleRadius": capsule_radius,
        "capsuleHeight": capsule_height,
        "capsuleAutoFit": True, "moveRadius": 0.0,
        "modelPath": "", "modelSourcePath": "", "texturePaths": [],
        "yawOffsetDegrees": 0.0, "pitchOffsetDegrees": 0.0,
        "rollOffsetDegrees": 0.0, "modelBrightness": 0.8,
        "deathGroundOffset": 0.0, "downGroundOffset": 0.0,
        "attackHitTimingRate": attack_hit_timing_rate,
        "attackHalfAngleDegrees": 0.0, "turnSpeed": 0.0,
        "attackTrailEnabled": True, "attackTrailHasWeapon": False,
        "attackTrailHand": "auto",
        "attackTrailReachMeters": 0.35, "attackTrailWidthScale": 1.0,
        "attackTrailLifetimeSeconds": 0.22,
        "attackTrailOpacity": 0.55,
        "attackTrailColor": _color(255, 120, 60),
        "shieldOpacity": 0.38, "shieldColor": _color(64, 224, 255),
        "shieldColor2": _color(160, 96, 255), "shieldSizeScale": 1.0,
        "shieldGlowStrength": 1.5,
        "shotOriginUseHand": False, "shotOriginOffset": _vec(),
        "animations": {
            "idle": _animation("", 0.0), "move": _animation("", 0.0),
            "attack": _animation("", 0.0), "hit": _animation("", 0.0),
            "down": _animation("", 0.0), "death": _animation("", 0.0),
        },
        "springBones": {"enabled": True, "unitScale": 100.0,
                        "chains": []},
    }


def default_config():
    """ゲームの既定挙動と一致する設定を返す。"""
    return {
        "player": {
            "modelPath": "assets/models/mirai2.mv1",
            "modelSourcePath": "",
            "scale": 0.024,
            "offset": _vec(),
            "yawOffsetDegrees": 180.0,
            "moveSpeed": 9.6,
            "aimingMoveSpeed": 8.6,
            "jumpVelocity": 10.5,
            "dashSpeedScale": 1.55,
            "aimUpperYawOffsetDegrees": 0.0,
            "aimUpperPitchOffsetDegrees": 0.0,
            "aimUpperPitchScale": 0.55,
            "aimUpperTwistLimitDegrees": 60.0,
            "shootUpperYawOffsetDegrees": 0.0,
            "shootUpperPitchOffsetDegrees": 0.0,
            "armSpaceOffset": _vec(),
            "armSpaceYawOffsetDegrees": 0.0,
            "armSpacePitchOffsetDegrees": 0.0,
            "armSpaceRollOffsetDegrees": 0.0,
            "maxHitPoints": 100.0,
            "capsuleRadius": 0.42,
            "capsuleHeight": 1.8,
            "capsuleAutoFit": True,
            "springBones": {"enabled": True, "unitScale": 100.0,
                            "chains": []},
            "animations": {
                "idle": _animation("assets/models/mirai_Idle.mv1", 2.0),
                "move": _animation("assets/models/mirai_move2.mv1", 2.0),
                "jump": _animation("assets/models/mirai_jump.mv1", 0.65),
                "dodge": _animation("assets/models/mirai_dodge.mv1", 0.45),
                "aim": _animation("assets/models/mirai_Aim.mv1", 1.0),
                "shoot": _animation("", 0.35),
                "coinThrow": _animation("", 0.45),
                "reload": _animation("", 1.1),
                "dash": _animation("", 0.8),
            },
        },
        "enemy": {
            "modelPath": "assets/models/NX.mv1",
            "modelSourcePath": "",
            "yawOffsetDegrees": 0.0,
            "pitchOffsetDegrees": 0.0,
            "rollOffsetDegrees": 0.0,
            "meleeAttackTokenLimit": 2,
            "shooterAttackTokenLimit": 2,
            "playerSeparationGap": 0.35,
            "enemySeparationGap": 0.35,
            "springBones": {"enabled": True, "unitScale": 100.0,
                            "chains": []},
            "animations": {
                "idle": _animation("assets/models/NX_idle.mv1", 0.0),
                "move": _animation("assets/models/NX_move2.mv1", 0.0),
                "attack": _animation("assets/models/NX_attack.mv1", 0.0),
                "hit": _animation("", 0.0),
                "down": _animation("", 0.0),
                "death": _animation("", 0.0),
            },
            "types": {
                "melee": _enemy_type(0.024, 70.0, 4.7, 12.0, 1.35,
                                     0.45, 1.85),
                "shooter": _enemy_type(0.025, 85.0, 3.4, 10.0, 2.2,
                                       0.45, 1.85, 0.40),
                "heavy": _enemy_type(0.037, 280.0, 2.3, 26.0, 2.0,
                                     0.75, 2.7, 0.50),
                # 盾は近接、ボスは大型を土台にする従来挙動に合わせる。
                "shield": _enemy_type(0.024, 70.0, 4.7, 12.0, 1.35,
                                      0.45, 1.85),
                "boss": _enemy_type(0.037, 280.0, 2.3, 26.0, 2.0,
                                    0.75, 2.7, 0.50),
            },
        },
        "gun": {
            "modelPath": "",
            "modelSourcePath": "",
            "texturePaths": [],
            "offset": _vec(),
            "rotationDegrees": _vec(),
            "scale": 1.0,
            "muzzleOffset": _vec(),
            "attachToHand": True,
            "handBoneName": "",
            "handOffset": _vec(),
            "handRotationDegrees": _vec(),
            "handFingertipAxis": _vec(),
            "autoFitToHand": True,
            "targetLengthMeters": 0.18,
            "modelMuzzleAxis": {"x": 0.0, "y": 0.0, "z": 1.0},
            "modelUpAxis": {"x": 0.0, "y": 1.0, "z": 0.0},
            "gripAnchorRates": {"x": 0.5, "y": 0.35, "z": 0.18},
            "orientationYawOffsetDegrees": 0.0,
            "orientationPitchOffsetDegrees": 0.0,
            "orientationRollOffsetDegrees": 0.0,
            "magazineCapacity": 6,
            "reloadSeconds": 1.1,
            "fireIntervalSeconds": 0.1,
            "damage": 14.0,
            "hipSpreadDegrees": 3.2,
            "aimInitialSpreadDegrees": 1.6,
            "aimMinimumSpreadDegrees": 0.12,
            "spreadConvergencePerSecond": 2.8,
            "spreadBloomPerShotDegrees": 0.55,
            "moveSpreadDegrees": 1.4,
            "recoilStrength": 1.0,
        },
        "camera": {
            "normalDistance": 9.5,
            "normalHeight": 1.35,
            "normalSideOffset": 0.0,
            "normalFieldOfViewDegrees": 58.0,
            "lockOnMinimumDistance": 6.5,
            "lockOnMaximumDistance": 10.0,
            "lockOnHeight": 2.2,
            "lockOnSideOffset": 1.1,
            "lockOnFieldOfViewDegrees": 56.0,
            "mouseSensitivity": 0.0028,
            "stickYawSpeed": 3.0,
            "stickPitchSpeed": 2.3,
            "pitchMinimumDegrees": -31.51267873219528,
            "pitchMaximumDegrees": 54.4309905374282,
            "aimDistance": 3.4,
            "aimHeightOffset": 0.0,
            "aimSideOffset": 0.0,
            "aimFieldOfViewDegrees": 50.0,
            "aimSensitivityScale": 0.55,
            "aimMoveSpeedScale": 0.55,
            "aimBlendSeconds": 0.14,
            "aimAutoShoulder": True,
            "aimShoulderSideScale": 1.0,
            "collisionReleaseSpeed": 3.0,
            "collisionClearance": 0.35,
            "collisionEnemyScale": 0.55,
            "collisionHoldSeconds": 0.22,
        },
        "coin": {
            "maxCount": 5,
            "damage": 38.0,
            "justDamageScale": 2.0,
            "slowTimescale": 0.3,
            "radius": 0.34,
            "throwOffset": _vec(0.55, 1.55, 1.2),
            "throwInputWindowSeconds": 0.28,
            "throwSpreadSpeed": 0.55,
            "throwRandomSpreadSpeed": 0.12,
            "chainDamageScalePerCoin": 0.35,
            "chainTracerDelaySeconds": 0.045,
            "activeReloadSeconds": 0.8,
            "activeReloadJustCenter": 0.72,
            "activeReloadJustHalfWidth": 0.085,
            "activeReloadFailRecovery": 1,
            "forwardSpeed": 4.2,
            "upwardSpeed": 7.5,
            "gravity": 9.5,
            "timescale": 0.55,
            "aimSlowTimescaleScale": 0.55,
            "justVerticalSpeedThreshold": 1.2,
            "autoRecoverySeconds": 2.6,
            "autoZoomFieldOfViewDegrees": 10.0,
            "autoZoomDistance": 1.2,
            "shardCount": 7,
            "shardJustCount": 12,
            "shardDamage": 16.0,
            "shardJustDamageScale": 1.8,
            "shardRadius": 2.6,
            "shardDelaySeconds": 0.09,
            "placedHoldSeconds": 0.35,
            "placedForwardDistance": 2.6,
            "placedLifetimeSeconds": 12.0,
            "placedExplosionRadius": 3.2,
            "placedExplosionDamage": 45.0,
            "weakMarkThrowSpeed": 26.0,
            "weakMarkDurationSeconds": 6.0,
            "weakMarkCriticalScale": 2.0,
            "bulletReflectRadius": 0.9,
            "chainDetonationDelaySeconds": 0.12,
            "explosionEffectScale": 1.0,
            "denseWavePackSize": 4,
            "denseWavePackRadius": 2.2,
            "coinKillBonusScore": 300,
            "coinKillHeal": 3.0,
            "coinKillStylePoints": 40.0,
            "coinKillRecoveryBoostSeconds": 0.8,
        },
        "audio": {
            "bgm": {"title": _audio(), "battle": _audio()},
            "effects": {key: _audio() for key, _label in AUDIO_EFFECT_KEYS},
            "slowLowPassStrength": 1.0,
            "omenTempoSyncEnabled": True,
        },
        "voice": {
            "enabled": True, "subtitlesEnabled": True, "volume": 1.0,
            "subtitleScale": 1.0, "subtitleOffsetY": 0.0,
            "subtitleSecondsScale": 1.0, "minIntervalSeconds": 0.35,
            "positionalEnabled": True, "panStrength": 1.0,
            "distanceAttenuation": 1.0, "enemyIntervalSeconds": 2.5,
            "maxSimultaneousVoices": 1, "pendingSeconds": 2.5,
            "lines": {key: _voice_line(key)
                      for key, _label in VOICE_LINE_KEYS},
        },
        "effects": {key: _effect() for key, _label in EFFECT_KEYS},
        "arena": {
            "pillars": [
                {"x": -12.0, "z": -20.0, "halfWidth": 1.1, "halfDepth": 1.1, "height": 7},
                {"x": 12.0, "z": -20.0, "halfWidth": 1.1, "halfDepth": 1.1, "height": 7},
                {"x": -12.0, "z": 16.0, "halfWidth": 1.1, "halfDepth": 1.1, "height": 7},
                {"x": 12.0, "z": 16.0, "halfWidth": 1.1, "halfDepth": 1.1, "height": 7},
                {"x": -18.0, "z": -12.0, "halfWidth": 1, "halfDepth": 1, "height": 6},
                {"x": 18.0, "z": -12.0, "halfWidth": 1, "halfDepth": 1, "height": 6},
                {"x": -20.0, "z": 27.0, "halfWidth": 1.1, "halfDepth": 1.1, "height": 7},
                {"x": 20.0, "z": 27.0, "halfWidth": 1.1, "halfDepth": 1.1, "height": 7},
            ],
            "covers": [
                {"x": -7.0, "z": -16.0, "halfWidth": 0.7, "halfDepth": 3, "height": 1.15},
                {"x": 7.0, "z": -16.0, "halfWidth": 0.7, "halfDepth": 3, "height": 1.15},
                {"x": -15.0, "z": -18.0, "halfWidth": 3, "halfDepth": 0.7, "height": 1.1},
                {"x": 16.0, "z": 6.0, "halfWidth": 0.7, "halfDepth": 3, "height": 1.1},
                {"x": -10.0, "z": 20.0, "halfWidth": 2.5, "halfDepth": 0.7, "height": 1.1},
                {"x": 10.0, "z": 20.0, "halfWidth": 2.5, "halfDepth": 0.7, "height": 1.1},
            ],
            "floorColor": _color(39, 37, 35),
            "wallColor": _color(55, 50, 46),
            "neonCyanColor": _color(0, 205, 180),
            "neonMagentaColor": _color(255, 52, 32),
            "fogColor": _color(20, 13, 11),
            "fogStart": 48.0,
            "fogEnd": 150.0,
            "texturesEnabled": True,
            "textureStrength": 0.88,
            "wetness": 0.65,
            "materialReliefStrength": 1.0,
            "materialTextureSize": 512,
            "roughnessVariationStrength": 1.0,
            "materialSpecularStrength": 1.0,
            "tutorialStageEnabled": True,
            "tutorialStageHalfSize": 24.0,
        },
        "lights": {
            "ambientColor": _color(255, 226, 205),
            "ambientIntensity": 0.96,
            "directionalYawDegrees": -35.0,
            "directionalPitchDegrees": 50.0,
            "directionalColor": _color(255, 190, 150),
            "directionalIntensity": 0.98,
            "neonColor": _color(255, 235, 220),
            "emergencyLightIntensity": 1.0,
            "contactShadowStrength": 0.72,
            "bakedOcclusionStrength": 1.3,
            "dynamicLightingEnabled": True,
            "shadowEnabled": True,
            "shadowResolution": 2048,
            "shadowAreaSize": 44.0,
            "softShadowEnabled": True,
            "softShadowRadiusTexels": 1.5,
            "softShadowSampleCount": 9,
            "softShadowDarkness": 0.5,
            "softShadowBiasTexels": 1.0,
            "reflectionEnabled": True,
            "reflectionStrength": 0.85,
            "reflectionMetalStrength": 0.35,
            "reflectionRoughness": 0.35,
            "reflectionResolutionScale": 0.5,
            "volumetricEnabled": True,
            "volumetricDensity": 0.01,
            "volumetricScatteringStrength": 1.0,
            "volumetricAmbientStrength": 1.0,
            "volumetricAnisotropy": 0.35,
            "volumetricHeightScale": 7.0,
            "volumetricMaxDistance": 110.0,
            "volumetricStepCount": 32,
            "volumetricResolutionScale": 0.5,
            "pointLightIntensity": 0.85,
            "pointLightRange": 30.0,
            "brightness": 1.15,
            "shadowStrength": 0.30,
            "shadowFloor": 0.45,
            "modelRimLightStrength": 0.35,
            "textureFilterEnabled": True,
            "materialSpecularStrength": 0.45,
            "materialRoughness": 0.55,
            "shaderLightingEnabled": True,
            "hemisphereLightStrength": 0.55,
            "environmentReflectionStrength": 0.45,
            "materialMetalness": 0.35,
            "toonEnabled": True,
            "toonSteps": 3,
            "toonStrength": 0.75,
            "toonOutlineWidth": 1.0,
            "toonOutlineColor": _color(18, 16, 24),
            "toonShaderEnabled": True,
            "toonShadeBrightness": 0.55,
            "toonMaxBrightness": 0.92,
            "toonShadowSoftness": 0.08,
            "hairHighlightStrength": 0.5,
            "clothSoftness": 0.5,
            "eyeGlowStrength": 0.35,
            "skinWarmth": 0.3,
        },
        "spawnPoints": [
            _vec(0, 0.8, 31), _vec(25.5, 2.4, 14),
            _vec(-24, 1.6, 4), _vec(30, 0, -28),
            _vec(-30, 0, -14), _vec(-28, 0, 28),
            _vec(28, 0, 28), _vec(0, 0.45, -31),
        ],
        "waves": [
            {"meleeCount": 4, "shooterCount": 1, "heavyCount": 0,
             "shieldCount": 0, "bossCount": 0},
            {"meleeCount": 2, "shooterCount": 2, "heavyCount": 0,
             "shieldCount": 2, "bossCount": 0},
            {"meleeCount": 2, "shooterCount": 1, "heavyCount": 1,
             "shieldCount": 1, "bossCount": 1},
        ],
        "ui": _ui_defaults(),
        "title": {
            "useClassicTitle": False, "accentLightStrength": 1.0,
            "showSubtitle": True,
            "subtitleText": "投げた運命を、撃ち抜け。",
            "logoPath": "", "selectionImagePath": "",
            "logoOffsetX": 0.0, "logoOffsetY": 0.0,
            "logoScale": 1.0, "logoOpacity": 1.0,
            "introSeconds": 2.2, "introSkippable": True,
            "bootLogoEnabled": False, "bootLogoSeconds": 2.0,
            "cameraOrbitSpeed": 0.055,
            "cameraDistanceScale": 1.0, "cameraHeightScale": 1.0,
            "particleCount": 160,
            "menuOffsetX": 0.0, "menuOffsetY": 0.0,
            "menuTextScale": 1.0,
            "menuColor": _color(190, 170, 155),
            "menuSelectedColor": _color(255, 240, 225),
            "transitionSeconds": 0.45,
            "rushWaveCount": 5, "rushEnemyScale": 1.0,
            "rushTimeLimitSeconds": 240.0, "rushScoreScale": 2.0,
        },
        "loading": {
            "progressOffsetX": 0.0, "progressOffsetY": 0.0,
            "progressWidthScale": 1.0, "progressHeightScale": 1.0,
            "progressColor": _color(255, 205, 70),
            "showTips": True, "minimumSeconds": 1.4,
            "stallTimeoutSeconds": 4.0, "itemTimeoutSeconds": 10.0,
            "absoluteTimeoutSeconds": 15.0,
        },
        "gameplay": {
            "stylePointScale": 1.0, "enemyHitPointScale": 1.0,
            "enemyDamageScale": 1.0, "playerDamageScale": 1.0,
            "scorePerDefeat": 1000, "scorePerJust": 500,
            "scorePerCombo": 100, "hitStopScale": 1.0, "shakeScale": 1.0,
            "impactFeedbackScale": 1.25, "knockbackScale": 1.0,
            "killChainWindowSeconds": 2.5,
            "shootTriggerThreshold": 0.9, "footstepVibrationScale": 0.5,
            "coinThrowVibrationScale": 1.0,
            "triggerStiffness": 1.6, "vibrationEnabled": True,
            "vibrationGain": 1.0, "vibrationPreset": "standard",
            "showDebugHud": False, "showFps": False,
            "showDebugColliders": True,
            "enemyTelegraphStrength": 1.0,
        },
        "options": {
            "masterVolume": 0.8, "bgmVolume": 1.0, "seVolume": 1.0,
            "keyJump": "Space", "keyDash": "Shift", "keyCoinThrow": "F",
            "keyReload": "R", "keyCoinReload": "G", "keyLockOn": "Q",
            "padJump": 1, "padDash": 2, "padCoinThrow": 4,
            "padReload": 0, "padCoinReload": 5, "padLockOn": 3,
        },
        "animator": {
            # 敵は従来ブレンド無しで切り替えていたため0にする。
            "player": _character_animator(0.139),
            "enemy": _character_animator(0.0),
            "enemyTypes": {
                "melee": _character_animator(0.0),
                "shooter": _character_animator(0.0),
                "heavy": _character_animator(0.0),
                "shield": _character_animator(0.0),
                "boss": _character_animator(0.0),
            },
            # ブレンド確認（アニメーションプレビュー中だけ有効）。
            "blendPreview": {
                "enabled": False, "target": "player",
                "fromState": "idle", "toState": "move",
                "blendRate": 0.5, "playTransition": False,
            },
        },
        "shader": {
            "enabled": True,
            "path": "shaders/postprocess.pso",
            "sourcePath": "shaders/postprocess.hlsl",
            "strength": 1.0,
            "threshold": 0.58,
            "vignette": 0.34,
            "tintColor": _color(255, 255, 255),
            "quality": 1,
            "resolutionScale": 0.5,
            "autoQuality": True,
            "bloomEnabled": True,
            "bloomStrength": 0.65,
            "chromaticEnabled": True,
            "chromaticStrength": 0.35,
            "vignetteEnabled": True,
            "gradeEnabled": True,
            "saturation": 1.05,
            "contrast": 1.04,
            "temperature": 0.14,
            "grainEnabled": True,
            "grainStrength": 0.05,
            "distortionEnabled": True,
            "distortionStrength": 0.35,
            "eventStrength": 1.0,
            "justEffectStrength": 1.0,
            "slowMotionEffectStrength": 1.0,
            "damageEffectStrength": 1.0,
            "styleEffectStrength": 1.0,
            "titleEffectStrength": 1.0,
            "vfxAmount": 1.0,
            "vfxTrailStrength": 1.0,
            "wipeoutStrength": 1.0,
            "wipeoutTextColor": _color(255, 196, 24),
            "wipeoutOutlineColor": _color(24, 30, 30),
            "justInvertStrength": 1.0,
            "toneMappingEnabled": True,
            "exposure": 1.0,
            "depthOfFieldEnabled": True,
            "depthOfFieldStrength": 0.35,
            "motionBlurEnabled": True,
            "motionBlurStrength": 0.5,
            "sharpenStrength": 0.35,
            "splitToneStrength": 0.35,
            "antiAliasingSamples": 4,
        },
    }


UI_ELEMENT_KEYS = [
    ("hitPointBar", "HPバー", (22, 22, 332, 124), (0, 215, 190)),
    ("coinStock", "コイン所持", (22, 70, 332, 76), (255, 205, 70)),
    ("waveDisplay", "ウェーブ表示", (514, 22, 252, 64), (255, 72, 40)),
    ("enemyCount", "残り敵数", (640, 55, 126, 30), (255, 72, 40)),
    ("styleRank", "スタイルランク", (1020, 22, 238, 108), (255, 205, 70)),
    ("combo", "コンボ", (1076, 142, 182, 58), (255, 205, 70)),
    ("crosshair", "照準", (610, 330, 60, 60), (0, 215, 190)),
    ("justDisplay", "ジャスト表示", (528, 234, 224, 56), (255, 205, 70)),
    ("waveBanner", "ウェーブ開始バナー", (360, 162, 560, 98), (255, 205, 70)),
    ("controlHint", "操作説明", (370, 642, 540, 56), (0, 215, 190)),
    ("result", "リザルト画面", (296, 136, 688, 448), (255, 205, 70)),
    ("title", "タイトル画面の文字", (60, 70, 420, 110), (0, 215, 190)),
]

FONT_CANDIDATES = [
    "", "Yu Gothic UI", "游ゴシック", "Meiryo UI", "メイリオ",
    "MS Gothic", "MS ゴシック", "Yu Mincho", "游明朝", "MS Mincho",
    "MS 明朝", "Consolas", "Segoe UI", "Impact", "Arial Black",
]


def _font_group():
    return {
        "fontFamily": "", "sizeScale": 1.0, "thicknessScale": 1.0,
        "outlineWidth": 0.0, "outlineColor": _color(8, 4, 3),
        "hasShadow": True,
    }


KEY_ICON_KEYS = (
    ("psCross", "PS5 ×"), ("psCircle", "PS5 ○"),
    ("psTriangle", "PS5 △"), ("psSquare", "PS5 □"),
    ("psL1", "PS5 L1"), ("psR1", "PS5 R1"),
    ("psL1R1", "PS5 L1／R1"), ("psL2", "PS5 L2"),
    ("psR2", "PS5 R2"), ("psL3", "PS5 L3"), ("psR3", "PS5 R3"),
    ("psLeftStick", "PS5 左スティック"),
    ("psRightStick", "PS5 右スティック"),
    ("psCircleOptions", "PS5 ○／Options"),
    ("psCircleL3", "PS5 ○／L3"), ("psTriangleR3", "PS5 △／R3"),
    ("psOptions", "PS5 Options"), ("psCreate", "PS5 Create"),
    ("psDpad", "PS5 十字キー"),
    ("psDpadLeftRight", "PS5 十字キー ←→"),
    ("psTouchpad", "PS5 タッチパッド"),
    ("keyEnter", "キー Enter"), ("keyEsc", "キー ESC"),
    ("keyArrowsUpDown", "キー ↑↓"),
    ("keyArrowsLeftRight", "キー ←→"), ("keyQE", "キー Q／E"),
    ("keySpace", "キー Space"), ("keyShift", "キー Shift"),
    ("keyF", "キー F"), ("keyR", "キー R"), ("keyG", "キー G"),
    ("keyQ", "キー Q"), ("keyWasd", "キー WASD"),
    ("mouseClick", "マウス クリック"),
    ("mouseTabClick", "マウス タブをクリック"),
    ("mouseRightClick", "マウス 右クリック"),
    ("mouseHover", "マウス ホバー"), ("mouseWheel", "マウス ホイール"),
    ("mouseMove", "マウス 移動"),
)


RESULT_IMAGE_KEYS = (
    ("player", "プレイヤー"), ("melee", "近接型"),
    ("shooter", "射撃型"), ("heavy", "大型"),
    ("shield", "盾持ち"), ("boss", "ボス"),
)


def _ui_defaults():
    elements = {}
    for key, _label, _rect, accent in UI_ELEMENT_KEYS:
        elements[key] = {
            "visible": True, "offsetX": 0.0, "offsetY": 0.0,
            "scale": 1.0, "opacity": 1.0,
            "baseColor": _color(18, 14, 13),
            "accentColor": _color(*accent),
            "fontFamily": "", "fontSizeScale": 1.0,
        }
    return {
        "fontScale": 1.0, "panelCornerCut": 1.0, "panelEdgeStrength": 1.0,
        "vignetteStrength": 1.0, "lowHitPointEdgeStrength": 1.0,
        "fontFamily": "", "fontFilePath": "", "fontFileFamily": "",
        "headingFont": _font_group(), "hudFont": _font_group(),
        "numbersFont": _font_group(), "captionFont": _font_group(),
        "elements": elements,
        "keyIcons": {key: f"assets/ui/key_icons/{key}.png"
                         for key, _label in KEY_ICON_KEYS},
        "keyIconHeightScale": 1.0,
        "tutorialGuideSeconds": 3.0,
        "tutorialGuideScale": 1.0,
        "showCoinThrowCount": True,
        "coinThrowCountScale": 1.0,
        "showOccludedOutline": True,
        "occludedOutlineStrength": 1.0,
        "occludedEnemyColor": _color(255, 72, 40),
        "occludedPlayerColor": _color(64, 224, 255),
        "resultImages": {key: "" for key, _label in RESULT_IMAGE_KEYS},
        "resultImageFraming": {
            key: {"offsetX": 0.0, "offsetY": -0.7, "scale": 1.0}
            for key, _label in RESULT_IMAGE_KEYS},
    }


def merge_defaults(loaded, defaults):
    """読み込んだ設定へ、欠けた項目だけ既定値を補う。"""
    if isinstance(defaults, dict):
        result = {}
        source = loaded if isinstance(loaded, dict) else {}
        for key, value in defaults.items():
            result[key] = merge_defaults(source.get(key), value)
        for key, value in source.items():
            if key not in result:
                result[key] = value
        return result
    if loaded is None:
        return copy.deepcopy(defaults)
    return loaded


def migrate_enemy_types(loaded, config):
    """盾・ボスの種類別項目が無い旧設定を、従来の土台から移行する。

    盾は近接、ボスは大型の設定をそのまま使っていたため、数値だけを
    継ぐ。モデル欄は空欄のままにして敵共通モデルへのフォールバックを
    保つ。種類別アニメーターが無い場合は敵共通アニメーターを継ぐ。
    """
    changed = False
    try:
        loaded_types = loaded.get("enemy", {}).get("types", {})
        types = config["enemy"]["types"]
        for key, base_key in (("shield", "melee"), ("boss", "heavy")):
            if key not in loaded_types and base_key in types:
                for field in ("scale", "offset", "hitPoints", "moveSpeed",
                              "attackDamage", "attackCooldownSeconds",
                              "capsuleRadius", "capsuleHeight",
                              "capsuleAutoFit"):
                    types[key][field] = copy.deepcopy(
                        types[base_key][field])
                changed = True
        loaded_animator = loaded.get("animator", {})
        if "enemyTypes" not in loaded_animator:
            for key in config["animator"]["enemyTypes"]:
                config["animator"]["enemyTypes"][key] = copy.deepcopy(
                    config["animator"]["enemy"])
            changed = True
    except (AttributeError, KeyError, TypeError):
        return False
    return changed


def migrate_legacy_scale_and_camera(config):
    """旧既定値のままの設定だけ、新しい寸法とカメラへ移す。

    1つでも手で変えた値があれば、その設定を尊重して触らない。
    """
    try:
        legacy = (
            config["player"]["scale"] == 0.04
            and config["enemy"]["types"]["melee"]["scale"] == 0.04
            and config["enemy"]["types"]["shooter"]["scale"] == 0.042
            and config["enemy"]["types"]["heavy"]["scale"] == 0.066
            and config["camera"]["normalDistance"] == 14.5
            and config["camera"]["normalHeight"] == 1.7
            and config["camera"]["lockOnMinimumDistance"] == 9.5
            and config["camera"]["lockOnMaximumDistance"] == 13.0)
    except (KeyError, TypeError):
        return False
    if not legacy:
        return False
    defaults = default_config()
    config["player"]["scale"] = defaults["player"]["scale"]
    for key in ("melee", "shooter", "heavy"):
        config["enemy"]["types"][key]["scale"] = \
            defaults["enemy"]["types"][key]["scale"]
    config["camera"] = defaults["camera"]
    return True


def migrate_legacy_magazine_capacity(config):
    """旧既定値12発のままの設定だけ6発へ移す。

    銃の他項目も既定値のままであることを条件にし、
    手で変えた設定は尊重する。
    """
    try:
        gun = config["gun"]
        legacy = (
            gun["magazineCapacity"] == 12
            and gun["reloadSeconds"] == 1.35
            and gun["fireIntervalSeconds"] == 0.12
            and gun["damage"] == 14.0
            and gun["hipSpreadDegrees"] == 3.2
            and gun["aimMinimumSpreadDegrees"] == 0.12
            and gun["recoilStrength"] == 1.0)
    except (KeyError, TypeError):
        return False
    if not legacy:
        return False
    gun["magazineCapacity"] = default_config()["gun"]["magazineCapacity"]
    return True


def find_repository_root():
    """ツールの配置からリポジトリのルートを自動検出する。"""
    here = Path(__file__).resolve()
    for parent in [here.parent, *here.parents]:
        if (parent / "ThroallIn.vcxproj").exists() or (
            (parent / "config").is_dir() and (parent / "Game").is_dir()
        ):
            return parent
    # tools/ThroallInTuner/ の2つ上を既定とする。
    return here.parents[2]


# 色はUnity Editor風のダークグレー基調。ロゴや商標素材は使わない。
COLORS = {
    "window": "#383838",
    "panel": "#2b2b2b",
    "panel_light": "#3f3f3f",
    "header": "#2f2f2f",
    "text": "#d6d6d6",
    "muted": "#9a9a9a",
    "accent": "#4c7dff",
    "warning": "#ffb454",
    "error": "#ff6b6b",
    "ok": "#7dd87d",
    "entry": "#1e1e1e",
    "border": "#1a1a1a",
}


class TunerApp:
    """Hierarchy / Scene / Inspector / Project / Console のエディタ画面。"""

    def __init__(self, root):
        self.root = root
        self.root.title("THROALL`IN Editor")
        self.root.protocol("WM_DELETE_WINDOW", self._on_close)
        self.root.geometry("1440x900")
        self.root.configure(bg=COLORS["window"])
        self.repository_root = find_repository_root()
        self.config_path = self.repository_root / "config" / "tuning.json"
        self.editor_settings_path = (
            Path(__file__).resolve().parent / "editor_settings.json"
        )
        self.config = default_config()
        self.is_dirty = False
        self.undo_stack = []
        self.redo_stack = []
        self.selected_node = "player"
        self.selected_obstacle = ("pillars", 0)
        self.selected_spawn_index = 0
        self.selected_wave_index = 0
        self.selected_ui_element = "hitPointBar"
        # 揺れもの一覧の選択・検索状態（Inspector再描画でも保つ）。
        self.spring_selected_index = {"player": 0, "enemy": 0}
        self.spring_search_text = {"player": "", "enemy": ""}
        self.spring_group_filter = {"player": "すべて", "enemy": "すべて"}
        self.drag_target = None
        self.scene_view_mode = "3d"
        self.scene_orbit_yaw = 0.62
        self.scene_orbit_pitch = 0.58
        self.scene_orbit_distance = 64.0
        self.scene_orbit_target = [0.0, 1.0, 0.0]
        self.scene_drag_mode = None
        self.scene_drag_last = (0, 0)
        self.scene_pick_items = []
        self.scene_gizmo_axes = []
        self.scene_gizmo_drag = None
        self.selected_enemy_type = "melee"
        self.model_preview_cache_dir = (
            Path(__file__).resolve().parent / "cache" / "model_previews")
        self.model_preview_in_progress = set()
        self.model_preview_failed = set()
        self.model_preview_images = {}
        self.model_preview_log_keys = set()
        self.model_mesh_cache_dir = (
            Path(__file__).resolve().parent / "cache" / "model_meshes")
        self.model_mesh_in_progress = set()
        self.model_mesh_failed = set()
        self.model_meshes = {}
        # 実モデル生成は明示操作でのみ許可する。起動直後やScene描画では
        # ゲーム実行ファイルを自動実行しない。生成要求は単一キューで
        # 順番に処理し、描画のたびに積み上がらないようにする。
        # （積み上がると、Escapeで1つ閉じても次の生成が起動して
        #   再起動し続けるように見える。）
        self.model_generation_enabled = set()
        self.model_generation_queue = []
        self.model_generation_current = None
        self.model_generation_process = None
        self.model_generation_worker_running = False
        self.model_generation_stop_requested = False
        # 古い実行ファイル等で生成が成立しない場合の理由。
        # 同じ実行ファイルのまま生成を繰り返さないための歯止め。
        self.model_generation_blocked_reason = ""
        self.model_generation_blocked_executable = ""
        # 失敗したモデル（種類＋モデルファイルの更新情報）。
        self.model_generation_failed_kinds = set()
        # ワーカースレッドからTkを直接触らないための受け渡しキュー。
        self._ui_queue = queue.Queue()
        self.exe_status_label = None
        self._exe_stale_warned_key = None
        self.pose_mesh_timer = None
        self.pose_mesh_last_request = 0.0
        self.inspector_preview_kind = None
        self.inspector_preview_animation = ""
        self.inspector_preview_time = 0.0
        self.inspector_preview_playing = False
        self.inspector_preview_label = None
        self.inspector_preview_canvas = None
        self.inspector_preview_zoom = 1.0
        self.inspector_preview_offset = [0.0, 0.0]
        self.inspector_preview_drag_last = None
        self.inspector_preview_zoom_label = None
        self.inspector_preview_status = None
        self.inspector_preview_time_var = None
        self.preview_phase = 0.0
        self.is_preview_paused = False
        # Scene表示品質。実モデルは合計ポリゴン数で上限を決め、
        # ドラッグ中はさらに粗くして操作の軽さを優先する。
        self.scene_quality = "standard"
        self.scene_show_real_models = True
        self.scene_quality_var = None
        self.scene_real_models_var = None
        self.scene_draw_stats = {"milliseconds": 0.0, "modelPolygons": 0,
                                 "primitives": 0}
        self._scene_model_polygon_count = 0
        self._scene_model_budgets = {}
        self._config_revision = 0
        self._last_scene_signature = None
        self._last_scene_draw_at = 0.0
        self._scene_redraw_timer = None
        self._scene_redraw_pending_force = False
        # Play／ゲーム起動で開いたプロセスは1つだけ管理する。
        # 多重起動するとEscapeで1つ閉じても次のウィンドウが残り、
        # 勝手に再起動したように見えるため。
        self.vrm_conversion_process = None
        self.vrm_conversion_running = False
        self.fbx_conversion_running = False
        # VRMポン入れの進行状態。変換は明示操作のときだけ始める。
        self.vrm_job = None
        self.vrm_job_cancelled = False
        self.vrm_status_label = None
        self.vrm_progress = None
        self.vrm_cancel_button = None
        self.vrm_preview_button = None
        self.vrm_flip_button = None
        self.game_process = None
        self.game_process_kind = ""
        self.play_button = None
        self.display_mode_var = None
        self.window_resolution_var = None
        self.window_resolution_combo = None
        self.waveform_path = ""
        self.editor_settings = self.load_editor_settings()
        self._history_timer = None
        self._autosave_timer = None

        self._setup_styles()
        self._build_layout()
        self._register_vrm_drop_target()
        self.load_config()
        self._build_hierarchy()
        self.select_node("player")
        self.log(f"リポジトリ: {self.repository_root}")
        self._update_executable_status()
        self.log("モデル／アニメーション／音声／エフェクトのパス変更は、"
                 "ゲーム再起動かプレビューのF5キー再読み込みで反映されます。")
        self.root.after(120, self._tick_preview)

    # ------------------------------------------------------------------
    # 基本設定・ログ・履歴
    # ------------------------------------------------------------------
    def _setup_styles(self):
        style = ttk.Style()
        try:
            style.theme_use("clam")
        except tk.TclError:
            pass
        style.configure(".", background=COLORS["window"],
                        foreground=COLORS["text"], font=("Yu Gothic UI", 9))
        style.configure("TFrame", background=COLORS["window"])
        style.configure("Panel.TFrame", background=COLORS["panel"])
        style.configure("TLabel", background=COLORS["panel"],
                        foreground=COLORS["text"])
        style.configure("Muted.TLabel", background=COLORS["panel"],
                        foreground=COLORS["muted"])
        style.configure("Header.TLabel", background=COLORS["header"],
                        foreground=COLORS["text"], font=("Yu Gothic UI", 9, "bold"))
        style.configure("TButton", background=COLORS["panel_light"],
                        foreground=COLORS["text"], borderwidth=1, padding=3)
        style.map("TButton", background=[("active", "#4a4a4a")])
        style.configure("TEntry", fieldbackground=COLORS["entry"],
                        foreground=COLORS["text"], insertcolor=COLORS["text"])
        style.configure("TCheckbutton", background=COLORS["panel"],
                        foreground=COLORS["text"])
        style.configure("Treeview", background=COLORS["panel"],
                        fieldbackground=COLORS["panel"],
                        foreground=COLORS["text"], borderwidth=0)
        style.map("Treeview", background=[("selected", "#2c5f8a")])
        style.configure("TScale", background=COLORS["panel"])
        style.configure("TScrollbar", background=COLORS["panel_light"])

    def log(self, message, level="info"):
        timestamp = datetime.now().strftime("%H:%M:%S")
        self.console_list.insert(tk.END, f"[{timestamp}] {message}")
        color = {"info": COLORS["text"], "warning": COLORS["warning"],
                 "error": COLORS["error"], "ok": COLORS["ok"]}.get(level)
        self.console_list.itemconfig(tk.END, foreground=color)
        self.console_list.see(tk.END)

    def _post_to_ui(self, func, *args):
        """ワーカースレッドからUI処理を依頼する（Tkはメインスレッド専用）。"""
        self._ui_queue.put((func, args))

    def _drain_ui_queue(self):
        while True:
            try:
                func, args = self._ui_queue.get_nowait()
            except queue.Empty:
                return
            try:
                func(*args)
            except tk.TclError:
                pass

    def load_editor_settings(self):
        try:
            return json.loads(
                self.editor_settings_path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return {}

    def save_editor_settings(self):
        try:
            self.editor_settings_path.write_text(
                json.dumps(self.editor_settings, ensure_ascii=False, indent=2),
                encoding="utf-8")
        except OSError as error:
            self.log(f"エディタ設定を保存できません: {error}", "warning")

    def get_value(self, path):
        value = self.config
        for key in path:
            value = value[key]
        return value

    def set_value(self, path, value, record_history=True):
        target = self.config
        for key in path[:-1]:
            target = target[key]
        if target[path[-1]] == value:
            return
        target[path[-1]] = value
        self.mark_dirty()
        self.draw_preview()
        if record_history:
            self.schedule_history()

    def mark_dirty(self):
        self.is_dirty = True
        self._config_revision += 1
        self.save_state_label.configure(text="● 未保存の変更")
        self.schedule_autosave()

    def schedule_autosave(self):
        # 数値スライダー等は保存ボタンを押さなくても、操作が落ち着いた
        # 時点で設定ファイルへ書き、実行中のゲームへ反映する。
        if self._autosave_timer is not None:
            self.root.after_cancel(self._autosave_timer)
        self._autosave_timer = self.root.after(500, self._autosave)

    def _autosave(self):
        self._autosave_timer = None
        if self.is_dirty:
            self.save_config(create_backup=False, quiet=True,
                             record_history=False)

    def schedule_history(self):
        # スライダー操作の途中経過を履歴へ積みすぎないよう少し待つ。
        if self._history_timer is not None:
            self.root.after_cancel(self._history_timer)
        self._history_timer = self.root.after(600, self.push_history)

    def push_history(self):
        self._history_timer = None
        snapshot = copy.deepcopy(self.config)
        if self.undo_stack and self.undo_stack[-1] == snapshot:
            return
        self.undo_stack.append(snapshot)
        if len(self.undo_stack) > 100:
            self.undo_stack.pop(0)
        self.redo_stack.clear()
        self._update_history_buttons()

    def _on_undo_key(self, event):
        # シェーダー編集などのテキスト欄では、その欄自身のUndoを優先する。
        if event.widget.winfo_class() == "Text":
            return None
        self.undo()
        return "break"

    def _on_redo_key(self, event):
        if event.widget.winfo_class() == "Text":
            return None
        self.redo()
        return "break"

    def undo(self):
        # 直近の変更が履歴へ入る前でも、まず確定してから戻す。
        if self._history_timer is not None:
            self.root.after_cancel(self._history_timer)
            self.push_history()
        if len(self.undo_stack) < 2:
            return
        self.redo_stack.append(self.undo_stack.pop())
        self.config = copy.deepcopy(self.undo_stack[-1])
        self.mark_dirty()
        self.refresh_inspector()
        self.draw_preview()
        self._update_history_buttons()
        self.log("元に戻しました。")

    def redo(self):
        if not self.redo_stack:
            return
        snapshot = self.redo_stack.pop()
        self.undo_stack.append(snapshot)
        self.config = copy.deepcopy(snapshot)
        self.mark_dirty()
        self.refresh_inspector()
        self.draw_preview()
        self._update_history_buttons()
        self.log("やり直しました。")

    def _update_history_buttons(self):
        self.undo_button.configure(
            state=tk.NORMAL if len(self.undo_stack) >= 2 else tk.DISABLED)
        self.redo_button.configure(
            state=tk.NORMAL if self.redo_stack else tk.DISABLED)

    # ------------------------------------------------------------------
    # レイアウト
    # ------------------------------------------------------------------
    def _build_layout(self):
        self.root.bind_all("<Control-z>", self._on_undo_key)
        self.root.bind_all("<Control-Z>", self._on_undo_key)
        self.root.bind_all("<Control-y>", self._on_redo_key)
        self.root.bind_all("<Control-Y>", self._on_redo_key)
        self.root.bind_all("<Control-Shift-z>", self._on_redo_key)
        self.root.bind_all("<Control-Shift-Z>", self._on_redo_key)
        toolbar = ttk.Frame(self.root)
        toolbar.pack(side=tk.TOP, fill=tk.X, padx=4, pady=4)
        self.play_button = ttk.Button(
            toolbar, text="▶ Play", command=self.toggle_play)
        self.play_button.pack(side=tk.LEFT)
        self.pause_button = ttk.Button(
            toolbar, text="❚❚ Pause", command=self.toggle_preview_pause)
        self.pause_button.pack(side=tk.LEFT, padx=2)
        ttk.Button(toolbar, text="▶| Step", command=self.step_preview).pack(side=tk.LEFT)
        ttk.Separator(toolbar, orient=tk.VERTICAL).pack(
            side=tk.LEFT, fill=tk.Y, padx=6)
        ttk.Button(toolbar, text="保存", command=self.save_config).pack(side=tk.LEFT)
        self.undo_button = ttk.Button(toolbar, text="Undo (Ctrl+Z)", command=self.undo)
        self.undo_button.pack(side=tk.LEFT, padx=2)
        self.redo_button = ttk.Button(toolbar, text="Redo (Ctrl+Y)", command=self.redo)
        self.redo_button.pack(side=tk.LEFT)
        ttk.Button(toolbar, text="プリセット保存",
                   command=self.save_preset).pack(side=tk.LEFT, padx=(8, 2))
        ttk.Button(toolbar, text="プリセット読込",
                   command=self.load_preset).pack(side=tk.LEFT)
        ttk.Button(toolbar, text="既定値へ戻す",
                   command=self.reset_defaults).pack(side=tk.LEFT, padx=2)
        ttk.Button(toolbar, text="ゲーム起動",
                   command=self.launch_game).pack(side=tk.LEFT, padx=(8, 2))
        ttk.Button(toolbar, text="VRMを入れる",
                   command=self.choose_vrm_pon_ire).pack(
                       side=tk.LEFT, padx=(8, 2))
        ttk.Button(toolbar, text="Mixamoアニメーションを入れる",
                   command=self.choose_mixamo_animation).pack(
                       side=tk.LEFT, padx=2)
        ttk.Button(toolbar, text="アニメーションプレビュー",
                   command=self.launch_animation_preview).pack(
                       side=tk.LEFT, padx=2)
        ttk.Label(toolbar, text="表示").pack(side=tk.LEFT, padx=(8, 2))
        display_mode = self.editor_settings.get("displayMode", "windowed")
        if display_mode not in ("windowed", "fullscreen"):
            display_mode = "windowed"
        self.display_mode_var = tk.StringVar(
            value="フルスクリーン" if display_mode == "fullscreen"
            else "ウィンドウ")
        display_combo = ttk.Combobox(
            toolbar, textvariable=self.display_mode_var, state="readonly",
            values=("ウィンドウ", "フルスクリーン"), width=14)
        display_combo.pack(side=tk.LEFT)
        display_combo.bind("<<ComboboxSelected>>",
                           lambda _e: self._on_display_setting_changed())
        resolution = self.editor_settings.get(
            "windowResolution", "1280x720")
        if resolution not in ("1280x720", "1600x900", "1920x1080"):
            resolution = "1280x720"
        self.window_resolution_var = tk.StringVar(value=resolution)
        self.window_resolution_combo = ttk.Combobox(
            toolbar, textvariable=self.window_resolution_var,
            state="readonly",
            values=("1280x720", "1600x900", "1920x1080"), width=11)
        self.window_resolution_combo.pack(side=tk.LEFT, padx=2)
        self.window_resolution_combo.bind(
            "<<ComboboxSelected>>",
            lambda _e: self._on_display_setting_changed())
        self._update_display_controls()
        ttk.Button(toolbar, text="フォルダを開く",
                   command=lambda: self.open_folder(self.repository_root)).pack(side=tk.LEFT)
        self.exe_status_label = ttk.Label(toolbar, text="")
        self.exe_status_label.pack(side=tk.LEFT, padx=(8, 2))
        self.save_state_label = ttk.Label(toolbar, text="保存済み")
        self.save_state_label.pack(side=tk.RIGHT)

        vrm_bar = ttk.Frame(self.root, style="Panel.TFrame")
        vrm_bar.pack(side=tk.TOP, fill=tk.X, padx=4, pady=(0, 4))
        dnd_note = ("VRMファイルをこのウィンドウへドラッグ＆ドロップ、"
                    "または「VRMを入れる」から選んでください"
                    if TkinterDnD is not None else
                    "「VRMを入れる」からVRMファイルを選んでください"
                    "（ドラッグ＆ドロップは tkinterdnd2 導入時のみ）")
        self.vrm_status_label = ttk.Label(
            vrm_bar, text=f"VRMポン入れ: {dnd_note}")
        self.vrm_status_label.pack(side=tk.LEFT, padx=6)
        self.vrm_progress = ttk.Progressbar(
            vrm_bar, mode="determinate", maximum=100, length=180)
        self.vrm_progress.pack(side=tk.LEFT, padx=6)
        self.vrm_cancel_button = ttk.Button(
            vrm_bar, text="変換をキャンセル",
            command=self.cancel_vrm_pon_ire, state=tk.DISABLED)
        self.vrm_cancel_button.pack(side=tk.LEFT, padx=2)
        self.vrm_flip_button = ttk.Button(
            vrm_bar, text="向きを180°反転",
            command=self.flip_vrm_yaw, state=tk.DISABLED)
        self.vrm_flip_button.pack(side=tk.LEFT, padx=2)
        self.vrm_preview_button = ttk.Button(
            vrm_bar, text="プレビューで確認",
            command=self.launch_preview, state=tk.DISABLED)
        self.vrm_preview_button.pack(side=tk.LEFT, padx=2)

        main = ttk.PanedWindow(self.root, orient=tk.HORIZONTAL)
        main.pack(fill=tk.BOTH, expand=True, padx=4)

        hierarchy_panel = ttk.Frame(main, style="Panel.TFrame", width=220)
        ttk.Label(hierarchy_panel, text="Hierarchy", style="Header.TLabel").pack(
            fill=tk.X, padx=6, pady=4)
        self.hierarchy = ttk.Treeview(hierarchy_panel, show="tree")
        self.hierarchy.pack(fill=tk.BOTH, expand=True)
        self.hierarchy.bind("<<TreeviewSelect>>", self._on_hierarchy_select)
        main.add(hierarchy_panel, weight=1)

        center = ttk.Frame(main, style="Panel.TFrame")
        scene_header = ttk.Frame(center, style="Panel.TFrame")
        scene_header.pack(fill=tk.X, padx=6, pady=4)
        self.scene_header_label = ttk.Label(
            scene_header,
            text="Scene 3D（ドラッグ: 回転 / 右・中ドラッグ: パン / "
                 "ホイール: 前後 / F: フォーカス / Home: カメラを戻す）",
            style="Header.TLabel")
        self.scene_header_label.pack(side=tk.LEFT, fill=tk.X, expand=True)
        self.scene_view_button = ttk.Button(
            scene_header, text="2D上面図", command=self.toggle_scene_view)
        self.scene_view_button.pack(side=tk.RIGHT, padx=2)
        quality = self.editor_settings.get("sceneQuality", "standard")
        if quality not in ("light", "standard", "detail"):
            quality = "standard"
        self.scene_quality = quality
        self.scene_show_real_models = bool(
            self.editor_settings.get("sceneShowRealModels", True))
        self.scene_quality_var = tk.StringVar(value={
            "light": "軽量", "standard": "標準", "detail": "詳細"}[quality])
        quality_combo = ttk.Combobox(
            scene_header, textvariable=self.scene_quality_var,
            state="readonly", values=("軽量", "標準", "詳細"), width=7)
        quality_combo.pack(side=tk.RIGHT, padx=2)
        quality_combo.bind(
            "<<ComboboxSelected>>",
            lambda _e: self._on_scene_quality_changed())
        ttk.Label(scene_header, text="品質").pack(side=tk.RIGHT)
        self.scene_real_models_var = tk.BooleanVar(
            value=self.scene_show_real_models)
        ttk.Checkbutton(
            scene_header, text="実モデル",
            variable=self.scene_real_models_var,
            command=self._on_scene_quality_changed).pack(side=tk.RIGHT)
        ttk.Button(scene_header, text="カメラを戻す",
                   command=self.reset_scene_view).pack(side=tk.RIGHT)
        ttk.Button(scene_header, text="F フォーカス",
                   command=self.focus_scene_selection).pack(side=tk.RIGHT, padx=2)
        self.scene_canvas = tk.Canvas(center, bg="#211a17", highlightthickness=0,
                                      takefocus=True)
        self.scene_canvas.pack(fill=tk.BOTH, expand=True)
        self.scene_canvas.bind("<Button-1>", self._on_scene_click)
        self.scene_canvas.bind("<B1-Motion>", self._on_scene_drag)
        self.scene_canvas.bind("<ButtonRelease-1>", self._on_scene_release)
        self.scene_canvas.bind("<Button-2>", self._on_scene_orbit_start)
        self.scene_canvas.bind("<B2-Motion>", self._on_scene_orbit_drag)
        self.scene_canvas.bind("<ButtonRelease-2>", self._on_scene_orbit_release)
        self.scene_canvas.bind("<Button-3>", self._on_scene_orbit_start)
        self.scene_canvas.bind("<B3-Motion>", self._on_scene_orbit_drag)
        self.scene_canvas.bind("<ButtonRelease-3>", self._on_scene_orbit_release)
        self.scene_canvas.bind("<MouseWheel>", self._on_scene_wheel)
        self.scene_canvas.bind("<Button-4>", self._on_scene_wheel)
        self.scene_canvas.bind("<Button-5>", self._on_scene_wheel)
        self.scene_canvas.bind("<KeyPress-f>", lambda _e: self.focus_scene_selection())
        self.scene_canvas.bind("<KeyPress-F>", lambda _e: self.focus_scene_selection())
        self.scene_canvas.bind("<KeyPress-Home>", lambda _e: self.reset_scene_view())
        self.scene_canvas.bind("<Configure>", lambda _event: self.draw_preview())
        ttk.Label(center, text="Side（側面図）", style="Header.TLabel").pack(
            fill=tk.X, padx=6, pady=2)
        self.side_canvas = tk.Canvas(center, bg="#211a17", height=150,
                                     highlightthickness=0)
        self.side_canvas.pack(fill=tk.X)
        self.side_canvas.bind("<Configure>", lambda _event: self.draw_preview())
        main.add(center, weight=3)

        inspector_panel = ttk.Frame(main, style="Panel.TFrame", width=380)
        ttk.Label(inspector_panel, text="Inspector", style="Header.TLabel").pack(
            fill=tk.X, padx=6, pady=4)
        inspector_container = ttk.Frame(inspector_panel, style="Panel.TFrame")
        inspector_container.pack(fill=tk.BOTH, expand=True)
        self.inspector_canvas = tk.Canvas(
            inspector_container, bg=COLORS["panel"], highlightthickness=0)
        scrollbar = ttk.Scrollbar(inspector_container, orient=tk.VERTICAL,
                                  command=self.inspector_canvas.yview)
        self.inspector_canvas.configure(yscrollcommand=scrollbar.set)
        scrollbar.pack(side=tk.RIGHT, fill=tk.Y)
        self.inspector_canvas.pack(side=tk.LEFT, fill=tk.BOTH, expand=True)
        self.inspector_frame = ttk.Frame(self.inspector_canvas, style="Panel.TFrame")
        self.inspector_window = self.inspector_canvas.create_window(
            (0, 0), window=self.inspector_frame, anchor="nw")
        self.inspector_frame.bind(
            "<Configure>",
            lambda _e: self.inspector_canvas.configure(
                scrollregion=self.inspector_canvas.bbox("all")))
        self.inspector_canvas.bind(
            "<Configure>",
            lambda e: self.inspector_canvas.itemconfigure(
                self.inspector_window, width=e.width))
        self.inspector_canvas.bind_all("<MouseWheel>", self._on_mouse_wheel)
        main.add(inspector_panel, weight=2)

        bottom = ttk.PanedWindow(self.root, orient=tk.HORIZONTAL, height=170)
        bottom.pack(fill=tk.X, padx=4, pady=4)
        project_panel = ttk.Frame(bottom, style="Panel.TFrame")
        ttk.Label(project_panel, text="Project", style="Header.TLabel").pack(
            fill=tk.X, padx=6, pady=4)
        self.project_text = tk.Text(
            project_panel, height=6, bg=COLORS["panel"], fg=COLORS["text"],
            insertbackground=COLORS["text"], relief=tk.FLAT, wrap=tk.WORD)
        self.project_text.pack(fill=tk.BOTH, expand=True)
        self.project_text.configure(state=tk.DISABLED)
        bottom.add(project_panel, weight=1)

        console_panel = ttk.Frame(bottom, style="Panel.TFrame")
        ttk.Label(console_panel, text="Console", style="Header.TLabel").pack(
            fill=tk.X, padx=6, pady=4)
        self.console_list = tk.Listbox(
            console_panel, bg=COLORS["panel"], fg=COLORS["text"],
            relief=tk.FLAT, height=6)
        self.console_list.pack(fill=tk.BOTH, expand=True)
        bottom.add(console_panel, weight=2)

    def _on_mouse_wheel(self, event):
        # Inspector上にポインタがあるときだけスクロールする。
        # 実モデルプレビュー上ではプレビュー側のズームを優先する。
        widget = self.root.winfo_containing(event.x_root, event.y_root)
        if widget is not None and \
                self.inspector_preview_canvas is not None and \
                str(widget) == str(self.inspector_preview_canvas):
            return
        if widget is not None and str(widget).startswith(
                str(self.inspector_canvas)):
            self.inspector_canvas.yview_scroll(
                -1 if event.delta > 0 else 1, "units")

    def _build_hierarchy(self):
        tree = self.hierarchy
        for item in tree.get_children():
            tree.delete(item)
        scene = tree.insert("", tk.END, iid="scene", text="Scene", open=True)
        nodes = [
            ("player", "Player"), ("gun", "Gun"),
            ("animator", "Animator"),
            ("camera", "Camera"), ("controller", "Controller / コントローラー"),
            ("coin", "Coin"), ("arena", "Arena"),
            ("lights", "Lights"), ("spawn", "SpawnPoints"),
            ("waves", "Waves"), ("audio", "Audio"),
            ("voice", "Voice / ボイス・字幕"), ("effects", "Effects"),
            ("ui", "UI"), ("keyicons", "KeyIcons / キー表示画像"),
            ("resultimages", "Result / リザルト画像"),
            ("title", "Title"), ("loading", "Loading"),
            ("shaders", "Shaders"), ("assets", "Assets"),
            ("build", "Build"), ("library", "Library / DxLib"),
        ]
        # 敵は種類ごとにインスペクターを分ける。共通設定は親の
        # Enemies、各種類はその子を選んで編集する。
        for node_id, label in nodes:
            tree.insert(scene, tk.END, iid=node_id, text=label)
            if node_id == "player":
                enemies = tree.insert(scene, tk.END, iid="enemy",
                                      text="Enemies（敵共通）", open=True)
                for type_key, type_label in self.ENEMY_TYPE_LABELS:
                    tree.insert(enemies, tk.END,
                                iid=f"enemy:{type_key}",
                                text=f"{type_label}（{type_key}）")
        tree.selection_set("player")
        tree.focus("player")

    def _on_hierarchy_select(self, _event):
        selection = self.hierarchy.selection()
        if selection and selection[0] != self.selected_node:
            self.select_node(selection[0])

    def select_node(self, node_id):
        self.selected_node = node_id
        if self.hierarchy.exists(node_id) and \
                self.hierarchy.selection() != (node_id,):
            self.hierarchy.selection_set(node_id)
        self.refresh_inspector()
        self.draw_preview()
        self.update_project_panel()

    def toggle_preview_pause(self):
        self.is_preview_paused = not self.is_preview_paused
        self.pause_button.configure(
            text="▶ Resume" if self.is_preview_paused else "❚❚ Pause")

    def step_preview(self):
        self.preview_phase += 0.1
        self.draw_preview()

    def _tick_preview(self):
        self._drain_ui_queue()
        self._poll_game_process()
        # 変化がないのにScene全体を描き直さない。コインの回転だけの
        # ために数千ポリゴンを再描画すると、実モデル表示時に
        # エディタ全体が重くなるため、アニメーション再生中だけ描く。
        if not self.is_preview_paused and \
                self.inspector_preview_playing and \
                self.inspector_preview_kind is not None:
            self.preview_phase += 0.05
            duration = self._inspector_preview_duration(
                self.inspector_preview_kind)
            self.inspector_preview_time = (
                self.inspector_preview_time + 0.12) % max(duration, 0.1)
            if self.inspector_preview_time_var is not None:
                self.inspector_preview_time_var.set(
                    self.inspector_preview_time)
            self._update_inspector_model_preview()
            self.draw_preview()
        self.root.after(120, self._tick_preview)

    # ------------------------------------------------------------------
    # Inspector部品
    # ------------------------------------------------------------------
    def refresh_inspector(self):
        for child in self.inspector_frame.winfo_children():
            child.destroy()
        builder = {
            "scene": self._inspector_scene,
            "player": self._inspector_player,
            "enemy": self._inspector_enemy_common,
            "gun": self._inspector_gun,
            "animator": self._inspector_animator,
            "camera": self._inspector_camera,
            "controller": self._inspector_controller,
            "coin": self._inspector_coin,
            "arena": self._inspector_arena,
            "lights": self._inspector_lights,
            "spawn": self._inspector_spawn,
            "waves": self._inspector_waves,
            "audio": self._inspector_audio,
            "voice": self._inspector_voice,
            "effects": self._inspector_effects,
            "ui": self._inspector_ui,
            "keyicons": self._inspector_key_icons,
            "resultimages": self._inspector_result_images,
            "title": self._inspector_title,
            "loading": self._inspector_loading,
            "assets": self._inspector_assets,
            "build": self._inspector_build,
            "library": self._inspector_library,
            "shaders": self._inspector_shaders,
        }.get(self.selected_node)
        if builder is None and self.selected_node.startswith("enemy:"):
            type_key = self.selected_node.split(":", 1)[1]
            if type_key in dict(self.ENEMY_TYPE_LABELS):
                self.selected_enemy_type = type_key
                builder = lambda parent, key=type_key: \
                    self._inspector_enemy_type(parent, key)
        if builder is None:
            builder = self._inspector_scene
        builder(self.inspector_frame)
        self.inspector_canvas.yview_moveto(0)

    def _section(self, parent, title):
        frame = ttk.Frame(parent, style="Panel.TFrame")
        frame.pack(fill=tk.X, padx=6, pady=(6, 0))
        header = ttk.Button(frame, text=f"▼ {title}")
        header.pack(fill=tk.X)
        body = ttk.Frame(frame, style="Panel.TFrame")
        body.pack(fill=tk.X, padx=4, pady=2)

        def toggle():
            if body.winfo_ismapped():
                body.pack_forget()
                header.configure(text=f"▶ {title}")
            else:
                body.pack(fill=tk.X, padx=4, pady=2)
                header.configure(text=f"▼ {title}")

        header.configure(command=toggle)
        return body

    def _note(self, parent, text):
        ttk.Label(parent, text=text, style="Muted.TLabel",
                  wraplength=340).pack(fill=tk.X, pady=2)

    def _number_row(self, parent, label, path, minimum, maximum, step=0.01):
        row = ttk.Frame(parent, style="Panel.TFrame")
        row.pack(fill=tk.X, pady=1)
        label_widget = ttk.Label(row, text=label, width=16)
        label_widget.pack(side=tk.LEFT)
        variable = tk.DoubleVar(value=float(self.get_value(path)))
        entry = ttk.Entry(row, width=9)
        entry.pack(side=tk.LEFT)
        entry.insert(0, self._format_number(variable.get()))

        def apply_value(value, record=True):
            value = max(minimum, min(maximum, float(value)))
            variable.set(value)
            entry.delete(0, tk.END)
            entry.insert(0, self._format_number(value))
            self.set_value(path, value, record_history=record)

        scale = ttk.Scale(
            row, from_=minimum, to=maximum, variable=variable,
            command=lambda raw: apply_value(float(raw), record=False))
        scale.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=4)
        scale.bind("<ButtonRelease-1>", lambda _e: self.push_history())

        def commit_entry(_event=None):
            try:
                apply_value(float(entry.get()))
            except ValueError:
                entry.delete(0, tk.END)
                entry.insert(0, self._format_number(variable.get()))
                self.log(f"{label} の数値を読み取れませんでした。", "warning")

        entry.bind("<Return>", commit_entry)
        entry.bind("<FocusOut>", commit_entry)

        # ラベルを左右へドラッグすると値を増減できるスクラブ操作。
        drag_state = {"x": 0, "value": 0.0}

        def scrub_start(event):
            drag_state["x"] = event.x_root
            drag_state["value"] = variable.get()

        def scrub_move(event):
            apply_value(drag_state["value"] +
                        (event.x_root - drag_state["x"]) * step, record=False)

        label_widget.bind("<Button-1>", scrub_start)
        label_widget.bind("<B1-Motion>", scrub_move)
        label_widget.bind("<ButtonRelease-1>", lambda _e: self.push_history())
        label_widget.configure(cursor="sb_h_double_arrow")
        return variable


    def _scale_row(self, parent, label, path, maximum=1.0):
        """モデルScale専用の対数スライダー行。

        既定値が0.024前後と小さいため、線形スライダーでは小さい側の
        調整が効かなかった。0.00001〜1.0を対数で割り当て、数値入力でも
        細かく指定できるようにする。単位の大きいモデルでも十分小さく
        できるよう下限を従来の0.001から下げている。
        """
        minimum = 0.00001
        log_min = math.log10(minimum)
        log_span = math.log10(maximum) - log_min
        row = ttk.Frame(parent, style="Panel.TFrame")
        row.pack(fill=tk.X, pady=1)
        label_widget = ttk.Label(row, text=label, width=16)
        label_widget.pack(side=tk.LEFT)
        entry = ttk.Entry(row, width=9)
        entry.pack(side=tk.LEFT)

        def clamp_value(value):
            return max(minimum, min(maximum, float(value)))

        def to_position(value):
            return (math.log10(clamp_value(value)) - log_min) / log_span

        position = tk.DoubleVar(
            value=to_position(float(self.get_value(path))))
        entry.insert(0, self._format_number(
            clamp_value(float(self.get_value(path)))))

        def apply_value(value, record=True):
            value = clamp_value(value)
            position.set(to_position(value))
            entry.delete(0, tk.END)
            entry.insert(0, self._format_number(value))
            self.set_value(path, value, record_history=record)

        scale = ttk.Scale(
            row, from_=0.0, to=1.0, variable=position,
            command=lambda raw: apply_value(
                10.0 ** (log_min + float(raw) * log_span), record=False))
        scale.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=4)
        scale.bind("<ButtonRelease-1>", lambda _e: self.push_history())

        def commit_entry(_event=None):
            try:
                apply_value(float(entry.get()))
            except ValueError:
                entry.delete(0, tk.END)
                entry.insert(0, self._format_number(
                    float(self.get_value(path))))
                self.log(f"{label} の数値を読み取れませんでした。",
                         "warning")

        entry.bind("<Return>", commit_entry)
        entry.bind("<FocusOut>", commit_entry)

        # ラベルドラッグは倍率で増減する（小さい値でも同じ手応え）。
        drag_state = {"x": 0, "value": 0.0}

        def scrub_start(event):
            drag_state["x"] = event.x_root
            drag_state["value"] = float(self.get_value(path))

        def scrub_move(event):
            apply_value(drag_state["value"] * math.exp(
                (event.x_root - drag_state["x"]) * 0.005), record=False)

        label_widget.bind("<Button-1>", scrub_start)
        label_widget.bind("<B1-Motion>", scrub_move)
        label_widget.bind("<ButtonRelease-1>",
                          lambda _e: self.push_history())
        label_widget.configure(cursor="sb_h_double_arrow")
        return position

    @staticmethod
    def _format_number(value):
        return f"{value:.6g}"

    def _vector_rows(self, parent, label, path, minimum=-20.0, maximum=20.0,
                     step=0.01):
        ttk.Label(parent, text=label).pack(anchor=tk.W)
        for axis, axis_label in (("x", "  X"), ("y", "  Y"), ("z", "  Z")):
            self._number_row(parent, axis_label, (*path, axis),
                             minimum, maximum, step)

    def _color_row(self, parent, label, path):
        ttk.Label(parent, text=label).pack(anchor=tk.W)
        row = ttk.Frame(parent, style="Panel.TFrame")
        row.pack(fill=tk.X, pady=1)
        swatch = tk.Label(row, width=3, relief=tk.SUNKEN)
        swatch.pack(side=tk.LEFT, padx=(0, 4))

        def refresh_swatch():
            color = self.get_value(path)
            swatch.configure(bg="#%02x%02x%02x" % (
                color["red"], color["green"], color["blue"]))

        for channel, channel_label in (("red", "R"), ("green", "G"),
                                       ("blue", "B")):
            ttk.Label(row, text=channel_label).pack(side=tk.LEFT)
            variable = tk.IntVar(value=int(self.get_value((*path, channel))))
            entry = ttk.Entry(row, width=5, textvariable=variable)
            entry.pack(side=tk.LEFT, padx=2)

            def commit(channel=channel, variable=variable):
                try:
                    value = max(0, min(255, int(variable.get())))
                except (tk.TclError, ValueError):
                    return
                variable.set(value)
                self.set_value((*path, channel), value)
                refresh_swatch()

            entry.bind("<Return>", lambda _e, c=commit: c())
            entry.bind("<FocusOut>", lambda _e, c=commit: c())

        def choose():
            color = self.get_value(path)
            chosen = colorchooser.askcolor(
                color="#%02x%02x%02x" % (color["red"], color["green"],
                                         color["blue"]),
                title=label)
            if chosen[0] is None:
                return
            for channel, value in zip(("red", "green", "blue"), chosen[0]):
                self.set_value((*path, channel), int(value),
                               record_history=False)
            self.push_history()
            self.refresh_inspector()

        ttk.Button(row, text="色を選ぶ", command=choose).pack(side=tk.LEFT)
        refresh_swatch()

    def _path_row(self, parent, label, path, file_types, source_path=None,
                  allow_fbx=False, allow_vrm=False, import_dir=None,
                  attach_label=None, import_stem=None, auto_save=False,
                  is_animation_slot=False):
        ttk.Label(parent, text=label).pack(anchor=tk.W, pady=(4, 0))
        row = ttk.Frame(parent, style="Panel.TFrame")
        row.pack(fill=tk.X, pady=1)
        variable = tk.StringVar(value=self.get_value(path))
        entry = ttk.Entry(row, textvariable=variable)
        entry.pack(side=tk.LEFT, fill=tk.X, expand=True)
        status = ttk.Label(row, text="", width=3)
        status.pack(side=tk.LEFT)

        def refresh_status():
            value = variable.get().strip()
            if not value:
                status.configure(text="－", foreground=COLORS["muted"])
            elif self.resolve_path(value).exists():
                status.configure(text="✓", foreground=COLORS["ok"])
            else:
                status.configure(text="⚠", foreground=COLORS["warning"])

        def commit(_event=None):
            self.set_value(path, variable.get().strip())
            refresh_status()
            self.update_project_panel(variable.get().strip(),
                                      self._source_value(source_path))

        entry.bind("<Return>", commit)
        entry.bind("<FocusOut>", commit)
        # 貼り付け・手入力もその場で設定へ入れる。Inspectorを切り替えると
        # 入力欄が破棄され、FocusOutが来ないまま入力が消える場合があるため。
        variable.trace_add("write", lambda *_args: commit())
        entry.bind("<FocusIn>", lambda _e: self.update_project_panel(
            variable.get().strip(), self._source_value(source_path)))

        def browse():
            # 例外が起きても無言で失敗しないよう、必ずConsoleへ出す。
            try:
                current = variable.get().strip()
                initial_dir = self.repository_root
                if current:
                    current_path = self.resolve_path(current)
                    if current_path.parent.is_dir():
                        initial_dir = current_path.parent
                elif import_dir is not None and \
                        (self.repository_root / import_dir).is_dir():
                    initial_dir = self.repository_root / import_dir
                chosen = filedialog.askopenfilename(
                    parent=self.root,
                    title=attach_label or label,
                    initialdir=str(initial_dir),
                    filetypes=file_types)
                if not chosen:
                    return
                source = Path(chosen)
                if not source.is_file():
                    self.log(f"アタッチ失敗（{attach_label or label}）: "
                             f"ファイルが見つかりません: {chosen}", "error")
                    return
                if allow_fbx and source_path is not None and \
                        source.suffix.lower() in (".glb", ".gltf"):
                    # GLB/glTFはゲームが直接読めないため、モデル欄へ
                    # そのまま入れず、取込からMV1変換まで進める。
                    if self.import_fbx(path, source_path,
                                       chosen=str(source)):
                        self.convert_fbx(path, source_path)
                    return
                attached = source
                if import_dir is not None:
                    # プロジェクト内へ取り込んで相対パスで保持する。
                    # 外部フォルダへの絶対パス参照のままだと、配布時や
                    # 作業フォルダが違う起動でゲーム側が読めず、
                    # アタッチされていないように見えるため。
                    # 日本語や空白を含む名前は、ゲーム側の文字コードで
                    # 読めない場合があるため、項目名ベースの名前へ変える。
                    try:
                        folder = self.repository_root / import_dir
                        folder.mkdir(parents=True, exist_ok=True)
                        safe_stem = re.sub(r"[^A-Za-z0-9_-]+", "_",
                                           source.stem).strip("_")
                        if not safe_stem or safe_stem != source.stem:
                            safe_stem = import_stem or safe_stem or "asset"
                        destination = folder / \
                            f"{safe_stem}{source.suffix.lower()}"
                        if source.resolve() != destination.resolve():
                            if destination.exists() and \
                                    destination.stat().st_size == \
                                    source.stat().st_size and \
                                    destination.read_bytes() == \
                                    source.read_bytes():
                                pass  # 同じ内容が既にあるので再利用する
                            else:
                                index = 2
                                while destination.exists():
                                    destination = folder / (
                                        f"{safe_stem}_{index}"
                                        f"{source.suffix.lower()}")
                                    index += 1
                                shutil.copy2(source, destination)
                        attached = destination
                    except OSError as error:
                        self.log(f"取り込み失敗（{attach_label or label}）: "
                                 f"{error}。元のパスをそのまま設定します。",
                                 "warning")
                value = self.to_relative_path(attached)
                variable.set(value)
                commit()
                if self.get_value(path) != value or \
                        not self.resolve_path(value).exists():
                    self.log(f"アタッチ失敗（{attach_label or label}）: "
                             f"設定へ反映できませんでした: {value}",
                             "error")
                    return
                if auto_save:
                    # アタッチした時点で設定ファイルへも残す。保存し忘れて
                    # エディタを閉じたりゲームを起動したりしても消えない。
                    if self.save_config(create_backup=False):
                        self.log(
                            f"アタッチして保存しました"
                            f"（{attach_label or label}）: {value}", "ok")
                    else:
                        self.log(
                            f"アタッチしました（{attach_label or label}）: "
                            f"{value}。ただし保存に失敗しました。", "warning")
                else:
                    self.log(f"アタッチしました（{attach_label or label}）: "
                             f"{value}。保存すると設定へ残ります。", "ok")
                if attached.suffix.lower() == ".mv1":
                    # 銃など変換後MV1でも、テクスチャ参照が同じ
                    # フォルダに揃っているか検証し、不足を補完する。
                    for message, level in self._verify_mv1_textures(
                            attached):
                        self.log(message, level)
                if is_animation_slot:
                    # 別モデルのアニメーションを直接入れるとボーン名が
                    # 合わず、Tポーズのまま浮いたり震えたりする。
                    self.log(
                        "注意: アニメーションを直接入れた場合、対象モデルと"
                        "ボーン名が合わないと動きません。Mixamoの場合は"
                        "上部の「Mixamoアニメーションを入れる」から"
                        "取り込んでください。", "warning")
            except Exception as error:  # noqa: BLE001 - 無言失敗を防ぐ
                self.log(f"アタッチ失敗（{attach_label or label}）: {error}",
                         "error")
                messagebox.showerror(
                    "アタッチ失敗",
                    f"{attach_label or label} のアタッチに失敗しました。\n"
                    f"{error}")

        def clear():
            variable.set("")
            commit()
            if auto_save:
                self.save_config(create_backup=False)
                self.log(f"空欄にして保存しました"
                         f"（{attach_label or label}）", "ok")

        ttk.Button(row, text="選択", command=browse).pack(side=tk.LEFT, padx=2)
        ttk.Button(row, text="空欄", command=clear).pack(side=tk.LEFT)
        refresh_status()

        if allow_fbx and source_path is not None:
            source_value = self.get_value(source_path)
            if source_value:
                lowered = source_value.lower()
                kind_label = "元VRM" if lowered.endswith(".vrm") else \
                    "元GLB" if lowered.endswith((".glb", ".gltf")) \
                    else "元FBX"
                self._note(parent, f"{kind_label}: {source_value}"
                                   "（再インポート後は再変換が必要です）")
            button_row = ttk.Frame(parent, style="Panel.TFrame")
            button_row.pack(fill=tk.X, pady=1)
            ttk.Button(
                button_row, text="FBX/GLB取込",
                command=lambda: self.import_fbx(path, source_path)).pack(side=tk.LEFT)
            ttk.Button(
                button_row, text="MV1へ変換",
                command=lambda: self.convert_fbx(path, source_path)).pack(
                    side=tk.LEFT, padx=2)
            ttk.Button(
                button_row, text="変換後MV1を選ぶ",
                command=browse).pack(side=tk.LEFT)
            if allow_vrm:
                vrm_row = ttk.Frame(parent, style="Panel.TFrame")
                vrm_row.pack(fill=tk.X, pady=1)
                ttk.Button(
                    vrm_row, text="VRoid取込（.vrm）",
                    command=lambda: self.import_vrm(
                        path, source_path)).pack(side=tk.LEFT)
                ttk.Button(
                    vrm_row, text="VRM→FBX変換（Blender）",
                    command=lambda: self.convert_vrm_to_fbx(
                        path, source_path)).pack(side=tk.LEFT, padx=2)
                self._note(parent, "VRoid（VRM）は静止メッシュとして"
                                   "Sceneへ表示できます。ゲームで使うには"
                                   "BlenderでFBXへ変換し、さらにMV1へ"
                                   "変換してください。")
        return variable

    def _source_value(self, source_path):
        return self.get_value(source_path) if source_path else ""

    def resolve_path(self, value):
        path = Path(value)
        return path if path.is_absolute() else self.repository_root / path

    def to_relative_path(self, path):
        try:
            return path.resolve().relative_to(
                self.repository_root.resolve()).as_posix()
        except ValueError:
            return str(path)

    def _animation_rows(self, parent, label, path, allow_zero_duration=False):
        body = self._section(parent, f"Animation: {label}")
        self._path_row(
            body, "モデル（.mv1）", (*path, "path"),
            [("DxLibモデル", "*.mv1"), ("すべてのファイル", "*.*")],
            source_path=(*path, "sourcePath"), allow_fbx=True,
            is_animation_slot=True)
        self._note(body, "別モデルのアニメーションを直接入れると、"
                         "ボーン名が合わずに動かない場合があります。"
                         "Mixamoの場合は上部の「Mixamoアニメーションを"
                         "入れる」から取り込んでください。")
        ttk.Button(
            body, text="Mixamoアニメーションを入れる",
            command=self.choose_mixamo_animation).pack(anchor=tk.W, pady=2)
        self._number_row(
            body, "再生時間（秒）", (*path, "durationSeconds"),
            0.0 if allow_zero_duration else 0.05, 10.0, 0.01)
        if allow_zero_duration:
            self._note(body, "0のときは従来の再生速度を使います。")

    def _apply_feel_preset(self, values):
        for key in ("justVerticalSpeedThreshold", "aimSlowTimescaleScale",
                    "gravity"):
            self.config["coin"][key] = values[key]
        for key in ("hitStopScale", "shakeScale"):
            self.config["gameplay"][key] = values[key]
        self.mark_dirty()
        self.push_history()
        self.refresh_inspector()

    def _apply_vibration_preset(self, name, enabled, gain):
        gameplay = self.config["gameplay"]
        gameplay["vibrationPreset"] = name
        gameplay["vibrationEnabled"] = enabled
        gameplay["vibrationGain"] = gain
        self.mark_dirty()
        self.push_history()
        self.refresh_inspector()

    def _inspector_controller(self, parent):
        controller = self._section(parent, "コントローラー")
        self._note(controller, "PS5コントローラー（DualSense）の"
                               "アダプティブトリガーと振動の設定です。"
                               "変更は自動保存され、実行中のゲームへ"
                               "反映されます。")
        self._number_row(controller, "トリガーの硬さ（0で抵抗なし、1.6が標準、3が最大）",
                         ("gameplay", "triggerStiffness"), 0, 3, 0.05)
        self._number_row(controller, "射撃トリガーしきい値（R2）",
                         ("gameplay", "shootTriggerThreshold"), 0.5, 1.0, 0.01)
        preset_names = {"off": "オフ", "weak": "弱",
                        "standard": "標準", "strong": "強",
                        "custom": "カスタム"}
        current_preset = preset_names.get(
            self.config["gameplay"].get("vibrationPreset", "standard"),
            "カスタム")
        self._note(controller, f"振動の強さプリセット（現在: {current_preset}）")
        preset_row = ttk.Frame(controller, style="Panel.TFrame")
        preset_row.pack(fill=tk.X, pady=2)
        for label, name, enabled, gain in (
                ("オフ", "off", False, 0.0),
                ("弱", "weak", True, 0.5),
                ("標準", "standard", True, 1.0),
                ("強", "strong", True, 1.5)):
            ttk.Button(
                preset_row, text=label,
                command=lambda name=name, enabled=enabled, gain=gain:
                    self._apply_vibration_preset(
                        name, enabled, gain)).pack(side=tk.LEFT, padx=2)
        self._number_row(controller, "振動ゲイン（全体の倍率）",
                         ("gameplay", "vibrationGain"), 0, 2, 0.05)
        vibration_variable = tk.BooleanVar(
            value=bool(self.config["gameplay"]["vibrationEnabled"]))
        ttk.Checkbutton(
            controller, text="振動を有効にする",
            variable=vibration_variable,
            command=lambda: self.set_value(
                ("gameplay", "vibrationEnabled"),
                bool(vibration_variable.get()))).pack(anchor=tk.W)
        self._number_row(controller, "足音振動の強さ（材質別）",
                         ("gameplay", "footstepVibrationScale"), 0, 2, 0.05)
        self._number_row(controller, "コイン投げ振動の強さ",
                         ("gameplay", "coinThrowVibrationScale"), 0, 2, 0.05)

    def _inspector_scene(self, parent):
        body = self._section(parent, "Scene")
        self._note(body, "左のHierarchyで対象を選ぶと、ここにその項目だけが"
                         "表示されます。Sceneの上面図では柱・遮蔽物・出現地点を"
                         "クリック選択してドラッグ移動できます。")
        self._note(body, "数値は保存すると実行中のゲームへ反映されます。"
                         "モデル／アニメーション／音声／エフェクトのパス変更は"
                         "再起動かプレビューのRキーで反映されます。")
        gameplay = self._section(parent, "ゲーム調整（スタイル・難易度・スコア）")
        self._number_row(gameplay, "スタイルポイント倍率",
                         ("gameplay", "stylePointScale"), 0, 10, 0.05)
        self._number_row(gameplay, "敵HP倍率（難易度）",
                         ("gameplay", "enemyHitPointScale"), 0.1, 10, 0.05)
        self._number_row(gameplay, "敵攻撃力倍率（難易度）",
                         ("gameplay", "enemyDamageScale"), 0, 10, 0.05)
        self._number_row(gameplay, "プレイヤー与ダメージ倍率",
                         ("gameplay", "playerDamageScale"), 0, 10, 0.05)
        self._number_row(gameplay, "撃破スコア",
                         ("gameplay", "scorePerDefeat"), 0, 100000, 100)
        self._number_row(gameplay, "ジャストスコア",
                         ("gameplay", "scorePerJust"), 0, 100000, 100)
        self._number_row(gameplay, "コンボスコア",
                         ("gameplay", "scorePerCombo"), 0, 100000, 100)
        self._number_row(gameplay, "ヒットストップ倍率",
                         ("gameplay", "hitStopScale"), 0, 3, 0.05)
        self._number_row(gameplay, "画面揺れ倍率",
                         ("gameplay", "shakeScale"), 0, 3, 0.05)
        self._number_row(gameplay, "爽快感（跳弾・ジャスト・撃破の返し）",
                         ("gameplay", "impactFeedbackScale"), 0, 3, 0.05)
        self._number_row(gameplay, "敵の吹き飛びの強さ",
                         ("gameplay", "knockbackScale"), 0, 3, 0.05)
        self._number_row(gameplay, "連続撃破の受付時間（秒）",
                         ("gameplay", "killChainWindowSeconds"), 0.5, 10, 0.1)
        self._number_row(gameplay, "射撃トリガーしきい値（R2／RT）",
                         ("gameplay", "shootTriggerThreshold"), 0.5, 1.0, 0.01)
        self._number_row(gameplay, "足音振動の強さ（材質別）",
                         ("gameplay", "footstepVibrationScale"), 0, 2, 0.05)
        self._number_row(gameplay, "コイン投げ振動の強さ",
                         ("gameplay", "coinThrowVibrationScale"), 0, 2, 0.05)
        feel = self._section(parent, "手触りプリセット")
        self._note(feel, "ジャスト窓・スロー・滞空・ヒットストップ・"
                         "画面揺れをまとめて切り替えます。保存すると"
                         "実行中のゲームへ反映されます。")
        preset_row = ttk.Frame(feel, style="Panel.TFrame")
        preset_row.pack(fill=tk.X, pady=2)
        for label, values in (
                ("標準", {"justVerticalSpeedThreshold": 1.2,
                          "aimSlowTimescaleScale": 0.55, "gravity": 9.5,
                          "hitStopScale": 1.0, "shakeScale": 1.0}),
                ("ジャスト厳しめ", {"justVerticalSpeedThreshold": 0.7,
                                    "aimSlowTimescaleScale": 0.7,
                                    "gravity": 11.0,
                                    "hitStopScale": 0.8,
                                    "shakeScale": 0.8}),
                ("爽快", {"justVerticalSpeedThreshold": 1.8,
                          "aimSlowTimescaleScale": 0.4, "gravity": 8.0,
                          "hitStopScale": 1.4, "shakeScale": 1.3})):
            ttk.Button(
                preset_row, text=label,
                command=lambda values=values:
                    self._apply_feel_preset(values)).pack(
                        side=tk.LEFT, padx=2)
        for key, label in (("showDebugHud", "デバッグ表示（Debugビルドのみ）"),
                           ("showFps", "FPS表示（Debugビルドのみ）"),
                           ("showDebugColliders",
                            "当たり判定の可視化（Debug／プレビューのみ）")):
            variable = tk.BooleanVar(
                value=bool(self.config["gameplay"][key]))
            ttk.Checkbutton(
                gameplay, text=label, variable=variable,
                command=lambda key=key, variable=variable: self.set_value(
                    ("gameplay", key), bool(variable.get()))).pack(anchor=tk.W)
        project = self._section(parent, "プロジェクト管理")
        self._note(project, "設定のバックアップは保存時に config/backups/ へ"
                            "作られます。プリセットは上部ボタンから保存・"
                            "読み込みできます。Git操作はGitHub Desktopで"
                            "行ってください（エディタからコミットはしません）。")
        ttk.Label(project, text=f"変更履歴: Undo {len(self.undo_stack)}件 / "
                                f"Redo {len(self.redo_stack)}件").pack(anchor=tk.W)
        backup_dir = self.repository_root / "config" / "backups"
        backups = sorted(backup_dir.glob("*.json"), reverse=True) \
            if backup_dir.is_dir() else []
        ttk.Label(project, text="バックアップ: " + (
            ", ".join(path.name for path in backups[:5])
            if backups else "まだありません")).pack(anchor=tk.W)
        ttk.Button(project, text="シーンプリセット保存",
                   command=self.save_preset).pack(anchor=tk.W, pady=2)
        ttk.Button(project, text="シーンプリセット読込",
                   command=self.load_preset).pack(anchor=tk.W)

    def _inspector_player(self, parent):
        self._model_preview_section(parent, "player")
        model = self._section(parent, "Model")
        self._path_row(model, "プレイヤーモデル（.mv1 / .vrm / .glb）",
                       ("player", "modelPath"),
                       [("モデル", "*.mv1 *.vrm *.glb *.gltf"),
                        ("DxLibモデル", "*.mv1"), ("GLB/glTFモデル", "*.glb *.gltf"),
                        ("VRoidモデル", "*.vrm"),
                        ("すべてのファイル", "*.*")],
                       source_path=("player", "modelSourcePath"),
                       allow_fbx=True, allow_vrm=True)
        transform = self._section(parent, "Transform")
        self._scale_row(transform, "Scale", ("player", "scale"))
        self._note(transform, "Scaleは対数スライダーです（0.00001〜1.0）。"
                              "数値入力でも細かく指定できます。")
        self._vector_rows(transform, "Position Offset", ("player", "offset"))
        self._number_row(transform, "Yaw Offset（度）",
                         ("player", "yawOffsetDegrees"), -360.0, 360.0, 1.0)
        params = self._section(parent, "Parameters")
        self._number_row(params, "移動速度", ("player", "moveSpeed"), 0, 30, 0.1)
        self._number_row(params, "射撃中移動速度",
                         ("player", "aimingMoveSpeed"), 0, 30, 0.1)
        self._number_row(params, "ジャンプ力",
                         ("player", "jumpVelocity"), 0, 30, 0.1)
        self._number_row(params, "ダッシュ速度倍率",
                         ("player", "dashSpeedScale"), 1.0, 3.0, 0.05)
        arm = self._section(parent, "構え・射撃の腕の向き")
        self._note(arm, "構え用と射撃用は別々に調整できます。"
                        "射撃モーション中は射撃用の数値へ"
                        "滑らかに切り替わります。"
                        "腕と銃はカメラへ追従せず、手の向きで決まります。"
                        "レティクルとのずれはここの補正で合わせてください。")
        ttk.Label(arm, text="構え用").pack(anchor=tk.W, pady=(4, 0))
        self._number_row(arm, "正面補正（度）",
                         ("player", "aimUpperYawOffsetDegrees"),
                         -90.0, 90.0, 1.0)
        self._number_row(arm, "上下補正（度）",
                         ("player", "aimUpperPitchOffsetDegrees"),
                         -90.0, 90.0, 1.0)
        ttk.Label(arm, text="射撃用").pack(anchor=tk.W, pady=(4, 0))
        self._number_row(arm, "正面補正（度）",
                         ("player", "shootUpperYawOffsetDegrees"),
                         -90.0, 90.0, 1.0)
        self._number_row(arm, "上下補正（度）",
                         ("player", "shootUpperPitchOffsetDegrees"),
                         -90.0, 90.0, 1.0)
        ttk.Label(arm, text="共通アームスペース").pack(
            anchor=tk.W, pady=(4, 0))
        self._note(arm, "構え・射撃の両方で両腕の付け根を同じだけ"
                        "ずらします。手に付く銃モデルも一緒に動くので、"
                        "銃が収まる空間の調整に使えます。"
                        "位置はメートル、X=左右 Y=上下 Z=前後です。")
        self._vector_rows(arm, "位置ずれ", ("player", "armSpaceOffset"),
                          -0.5, 0.5, 0.01)
        self._number_row(arm, "左右回転（度）",
                         ("player", "armSpaceYawOffsetDegrees"),
                         -90.0, 90.0, 1.0)
        self._number_row(arm, "上下回転（度）",
                         ("player", "armSpacePitchOffsetDegrees"),
                         -90.0, 90.0, 1.0)
        self._number_row(arm, "傾き（度）",
                         ("player", "armSpaceRollOffsetDegrees"),
                         -90.0, 90.0, 1.0)
        self._number_row(params, "HP", ("player", "maxHitPoints"), 1, 10000, 1)
        self._number_row(params, "当たり判定カプセル半径",
                         ("player", "capsuleRadius"), 0.05, 3.0, 0.01)
        self._number_row(params, "当たり判定カプセル高さ",
                         ("player", "capsuleHeight"), 0.1, 6.0, 0.01)
        self._checkbox_row(params, "カプセルをモデル実寸から自動決定",
                           ("player", "capsuleAutoFit"))
        self._note(params, "自動決定が有効な間は、半径と高さの"
                           "手動値は使われません。")
        for key, label in (("idle", "Idle"), ("move", "Move"),
                           ("jump", "Jump"), ("dodge", "Dodge"),
                           ("aim", "Aim（構え）"), ("shoot", "Shoot（射撃）"),
                           ("coinThrow", "CoinThrow（コイン投げ）"),
                           ("reload", "Reload（リロード）"),
                           ("dash", "Dash（ダッシュ）")):
            self._animation_rows(parent, label, ("player", "animations", key))
        self._spring_bones_section(parent, "player")

    # 揺れものの分類キーワード。名前とボーン名の両方を見る。
    _SPRING_GROUP_KEYWORDS = (
        ("髪", ("hair", "髪", "ahoge", "アホ毛", "ponytail", "ポニーテール",
                "twin", "ツインテール", "braid", "三つ編み", "bang",
                "前髪", "sidehair", "backhair", "fronthair", "j_sec_hair")),
        ("アクセサリー", ("accessor", "アクセ", "ribbon", "リボン", "bow",
                          "ear", "耳", "tail", "尻尾", "しっぽ", "wing",
                          "羽", "hat", "帽子", "glasses", "メガネ",
                          "necklace", "earring", "ピアス", "choker",
                          "チョーカー", "bell", "鈴")),
        ("スカート・服", ("skirt", "スカート", "cloth", "dress", "ドレス",
                          "sleeve", "袖", "coat", "コート", "cape",
                          "マント", "frill", "フリル", "apron",
                          "エプロン", "j_sec_skirt", "j_sec_cloth")),
    )
    _SPRING_PRESETS = {
        "弱め": {"stiffness": 1.5, "dragPower": 0.6,
                 "gravityPower": 0.5, "angleLimitDegrees": 45.0},
        "標準": {"stiffness": 1.0, "dragPower": 0.4,
                 "gravityPower": 1.0, "angleLimitDegrees": 70.0},
        "強め": {"stiffness": 0.5, "dragPower": 0.25,
                 "gravityPower": 1.2, "angleLimitDegrees": 90.0},
    }
    _SPRING_LIMITS = {"stiffness": (0.0, 4.0), "dragPower": (0.0, 0.95),
                      "gravityPower": (0.0, 4.0),
                      "angleLimitDegrees": (1.0, 179.0)}

    @classmethod
    def _spring_chain_group(cls, chain):
        text = " ".join([str(chain.get("name", ""))]
                        + [str(b) for b in chain.get("bones", [])]).lower()
        for group, keywords in cls._SPRING_GROUP_KEYWORDS:
            if any(keyword in text for keyword in keywords):
                return group
        return "その他"

    @staticmethod
    def _spring_chain_position(chain):
        text = " ".join([str(chain.get("name", ""))]
                        + [str(b) for b in chain.get("bones", [])])
        lowered = text.lower()
        side = ""
        if re.search(r"(?<![a-z])l(?![a-z])|left|左", lowered):
            side = "左"
        elif re.search(r"(?<![a-z])r(?![a-z])|right|右", lowered):
            side = "右"
        depth = ""
        if "front" in lowered or "前" in text:
            depth = "前"
        elif "back" in lowered or "後" in text or "rear" in lowered:
            depth = "後"
        elif "side" in lowered or "横" in text:
            depth = "横"
        elif "center" in lowered or "中央" in text:
            depth = "中央"
        return side + depth or "位置不明"

    @classmethod
    def _spring_chain_label(cls, chains, index):
        chain = chains[index]
        bones = [str(b) for b in chain.get("bones", [])]
        name = str(chain.get("name") or (bones[0] if bones else "?"))
        same = [i for i, other in enumerate(chains)
                if str(other.get("name") or "") == name]
        duplicate = ""
        if len(same) > 1:
            duplicate = f" 同名{len(same)}件中{same.index(index) + 1}番目"
        parent = str(chain.get("parentBone") or "")
        path = ""
        if bones:
            path = bones[0] if len(bones) == 1 else \
                f"{bones[0]} → {bones[-1]}"
        return (f"#{index + 1} {cls._spring_chain_group(chain)}・"
                f"{cls._spring_chain_position(chain)} {name}{duplicate}"
                f"（{len(bones)}ボーン）"
                + (f" 親: {parent}" if parent else "")
                + (f" 経路: {path}" if path else ""))

    def _spring_apply(self, kind, indices, values=None, multipliers=None,
                      strength=None, description="", base=None):
        """複数チェーンへ一括適用する。Undo可能な1操作にする。"""
        spring = self.get_value(base or (kind, "springBones")) or {}
        chains = spring.get("chains", [])
        targets = [chains[i] for i in indices
                   if 0 <= i < len(chains) and isinstance(chains[i], dict)]
        if not targets:
            return 0
        if self._history_timer is not None:
            self.root.after_cancel(self._history_timer)
            self.push_history()
        for chain in targets:
            for key, (low, high) in self._SPRING_LIMITS.items():
                current = float(chain.get(key, 0.0) or 0.0)
                if values is not None and key in values:
                    current = float(values[key])
                if multipliers is not None and key in multipliers:
                    current *= float(multipliers[key])
                if strength is not None:
                    factor = max(0.05, float(strength))
                    if key in ("stiffness", "dragPower"):
                        current /= factor
                    else:
                        current *= factor
                chain[key] = max(low, min(high, current))
        self.mark_dirty()
        self.push_history()
        self.log(f"揺れもの{description}を{len(targets)}チェーンへ"
                 "適用しました（Ctrl+Zで戻せます）。", "ok")
        scroll = self.inspector_canvas.yview()[0]
        self.refresh_inspector()
        self.inspector_canvas.yview_moveto(scroll)
        self.draw_preview(force=True)
        return len(targets)

    def _spring_bones_section(self, parent, kind, base=None):
        """揺れもの調整。一括・グループを中心に、個別は選択時のみ。

        kindは選択状態のキー、baseは設定上の場所。敵の種類別では
        kind="enemy:melee"、base=("enemy","types","melee","springBones")
        のように渡す。
        """
        self.spring_selected_index.setdefault(kind, 0)
        self.spring_search_text.setdefault(kind, "")
        self.spring_group_filter.setdefault(kind, "すべて")
        body = self._section(parent, "揺れもの（SpringBone）")
        base = base or (kind, "springBones")
        spring = self.get_value(base) or {}
        chains = spring.get("chains", []) if isinstance(spring, dict) else []
        self._number_row(body, "揺れの滑らかさ",
                         base + ("motionSmoothness",), 0, 1, 0.05)
        self._number_row(body, "先端の遅れ（髪・服の追従）",
                         base + ("tipFollow",), 0, 1, 0.05)
        self._note(body, "滑らかさと先端の遅れは全体へ効きます。"
                         "チェーンごとの一括・グループ調整は"
                         "従来どおり使えます。")
        if not chains:
            self._note(body, "チェーンがありません。VRoid（.vrm）を"
                             "取り込むと、髪やスカート等の揺れもの設定が"
                             "ここへ入ります。設定が無いモデルでは"
                             "従来どおりアニメーションだけで動きます。")
            return
        groups = {}
        for index, chain in enumerate(chains):
            if isinstance(chain, dict):
                groups.setdefault(self._spring_chain_group(chain),
                                  []).append(index)
        summary = " / ".join(f"{name} {len(items)}件"
                              for name, items in groups.items())
        self._note(body, f"全{len(chains)}チェーン（{summary}）。"
                         "まず全体かグループで調整し、必要なときだけ"
                         "一覧から選んで個別に直してください。"
                         "保存すると実行中のゲームへも反映されます。")

        # ---- 全体の一括調整（最上部） ----
        ttk.Label(body, text="全体の揺れ具合（一括）",
                  style="Muted.TLabel").pack(anchor=tk.W, pady=(4, 0))
        preset_row = ttk.Frame(body, style="Panel.TFrame")
        preset_row.pack(fill=tk.X, pady=2)
        ttk.Label(preset_row, text="プリセット").pack(side=tk.LEFT)
        for preset_name, preset in self._SPRING_PRESETS.items():
            ttk.Button(
                preset_row, text=preset_name,
                command=lambda name=preset_name, values=preset:
                    self._spring_apply(
                        kind, list(range(len(chains))), values=values,
                        description=f"プリセット「{name}」",
                        base=base)).pack(
                            side=tk.LEFT, padx=2)
        multiplier_vars = {}
        for key, label in (("stiffness", "硬さ×"), ("dragPower", "減衰×"),
                           ("gravityPower", "重力×"),
                           ("angleLimitDegrees", "角度制限×")):
            row = ttk.Frame(body, style="Panel.TFrame")
            row.pack(fill=tk.X, pady=1)
            ttk.Label(row, text=label, width=12).pack(side=tk.LEFT)
            variable = tk.DoubleVar(value=1.0)
            multiplier_vars[key] = variable
            value_label = ttk.Label(row, text="1.00", width=6)
            ttk.Scale(row, from_=0.25, to=2.0, variable=variable,
                      command=lambda raw, label=value_label:
                          label.configure(
                              text=f"{float(raw):.2f}")).pack(
                                  side=tk.LEFT, fill=tk.X, expand=True,
                                  padx=4)
            value_label.pack(side=tk.LEFT)
        ttk.Button(
            body, text=f"倍率を全{len(chains)}チェーンへ適用",
            command=lambda: self._spring_apply(
                kind, list(range(len(chains))),
                multipliers={key: var.get()
                             for key, var in multiplier_vars.items()},
                description="倍率", base=base)).pack(
                            anchor=tk.W, pady=3)

        # ---- グループ単位 ----
        ttk.Label(body, text="グループごとに調整",
                  style="Muted.TLabel").pack(anchor=tk.W, pady=(6, 0))
        for group_name, indices in groups.items():
            row = ttk.Frame(body, style="Panel.TFrame")
            row.pack(fill=tk.X, pady=1)
            ttk.Label(row, text=f"{group_name}（{len(indices)}件）",
                      width=20).pack(side=tk.LEFT)
            ttk.Button(row, text="弱く",
                       command=lambda items=list(indices), name=group_name:
                           self._spring_apply(
                               kind, items, strength=0.8,
                               description=f"グループ「{name}」弱く",
                               base=base)).pack(
                                   side=tk.LEFT, padx=1)
            ttk.Button(row, text="強く",
                       command=lambda items=list(indices), name=group_name:
                           self._spring_apply(
                               kind, items, strength=1.25,
                               description=f"グループ「{name}」強く",
                               base=base)).pack(
                                   side=tk.LEFT, padx=1)
            variable = tk.DoubleVar(value=1.0)
            value_label = ttk.Label(row, text="×1.00", width=7)
            ttk.Scale(row, from_=0.25, to=2.0, variable=variable,
                      command=lambda raw, label=value_label:
                          label.configure(
                              text=f"×{float(raw):.2f}")).pack(
                                  side=tk.LEFT, fill=tk.X, expand=True,
                                  padx=3)
            value_label.pack(side=tk.LEFT)
            ttk.Button(row, text="適用",
                       command=lambda items=list(indices), name=group_name,
                       var=variable: self._spring_apply(
                           kind, items, strength=var.get(),
                           description=f"グループ「{name}」倍率",
                           base=base)).pack(
                               side=tk.LEFT)
        self._note(body, "グループ倍率は、大きいほど揺れます"
                         "（硬さ・減衰は下がり、重力・角度制限は上がります）。")

        # ---- 検索・絞り込みと一覧 ----
        ttk.Label(body, text="チェーン一覧（選ぶとSceneで強調表示）",
                  style="Muted.TLabel").pack(anchor=tk.W, pady=(6, 0))
        search_row = ttk.Frame(body, style="Panel.TFrame")
        search_row.pack(fill=tk.X, pady=2)
        ttk.Label(search_row, text="検索").pack(side=tk.LEFT)
        search_var = tk.StringVar(value=self.spring_search_text[kind])
        ttk.Entry(search_row, textvariable=search_var).pack(
            side=tk.LEFT, fill=tk.X, expand=True, padx=3)
        filter_var = tk.StringVar(value=self.spring_group_filter[kind])
        filter_box = ttk.Combobox(
            search_row, textvariable=filter_var, state="readonly",
            values=["すべて"] + list(groups), width=14)
        filter_box.pack(side=tk.LEFT)
        list_frame = ttk.Frame(body, style="Panel.TFrame")
        list_frame.pack(fill=tk.X)
        scrollbar = ttk.Scrollbar(list_frame, orient=tk.VERTICAL)
        listbox = tk.Listbox(list_frame, height=8, exportselection=False,
                             yscrollcommand=scrollbar.set)
        scrollbar.configure(command=listbox.yview)
        listbox.pack(side=tk.LEFT, fill=tk.X, expand=True)
        scrollbar.pack(side=tk.RIGHT, fill=tk.Y)
        count_label = ttk.Label(body, text="", style="Muted.TLabel")
        count_label.pack(anchor=tk.W)
        visible_indices = []

        # ---- 個別調整（折りたたみ） ----
        individual_toggle = ttk.Button(body, text="▶ 個別調整")
        individual_toggle.pack(anchor=tk.W, pady=(4, 0))
        individual = ttk.Frame(body, style="Panel.TFrame")
        individual_open = {"value": False}

        def rebuild_individual():
            for child in individual.winfo_children():
                child.destroy()
            index = self.spring_selected_index[kind]
            if not (0 <= index < len(chains)):
                self._note(individual, "一覧からチェーンを選んでください。")
                return
            self._note(individual,
                       self._spring_chain_label(chains, index))
            chain_base = (*base, "chains", index)
            self._number_row(individual, "硬さ",
                             (*chain_base, "stiffness"), 0, 4, 0.05)
            self._number_row(individual, "減衰",
                             (*chain_base, "dragPower"), 0, 0.95, 0.01)
            self._number_row(individual, "重力",
                             (*chain_base, "gravityPower"), 0, 4, 0.05)
            self._number_row(individual, "半径（m）",
                             (*chain_base, "hitRadius"), 0, 0.5, 0.005)
            self._number_row(individual, "角度制限（度）",
                             (*chain_base, "angleLimitDegrees"),
                             1, 179, 1)

        def toggle_individual():
            individual_open["value"] = not individual_open["value"]
            if individual_open["value"]:
                individual.pack(fill=tk.X, padx=4, pady=2)
                individual_toggle.configure(text="▼ 個別調整")
                rebuild_individual()
            else:
                individual.pack_forget()
                individual_toggle.configure(text="▶ 個別調整")

        individual_toggle.configure(command=toggle_individual)

        def rebuild_list(*_args):
            self.spring_search_text[kind] = search_var.get()
            self.spring_group_filter[kind] = filter_var.get()
            query = search_var.get().strip().lower()
            group_filter = filter_var.get()
            visible_indices.clear()
            listbox.delete(0, tk.END)
            for index, chain in enumerate(chains):
                if not isinstance(chain, dict):
                    continue
                label = self._spring_chain_label(chains, index)
                if group_filter != "すべて" and \
                        self._spring_chain_group(chain) != group_filter:
                    continue
                if query and query not in label.lower() and query not in \
                        " ".join(str(b) for b in
                                 chain.get("bones", [])).lower():
                    continue
                visible_indices.append(index)
                listbox.insert(tk.END, label)
            count_label.configure(
                text=f"{len(visible_indices)}件表示 / 全{len(chains)}件")
            selected = self.spring_selected_index[kind]
            if selected in visible_indices:
                position = visible_indices.index(selected)
                listbox.selection_set(position)
                listbox.see(position)

        def on_select(_event=None):
            selection = listbox.curselection()
            if not selection:
                return
            self.spring_selected_index[kind] = \
                visible_indices[selection[0]]
            if individual_open["value"]:
                rebuild_individual()
            self.draw_preview(force=True)

        listbox.bind("<<ListboxSelect>>", on_select)
        search_var.trace_add("write", rebuild_list)
        filter_box.bind("<<ComboboxSelected>>", rebuild_list)
        rebuild_list()
        self._number_row(body, "単位換算（m→モデル単位）",
                         (*base, "unitScale"), 0.01, 1000, 1)
        self._note(body, "ボーン名が変換後のMV1と一致しないチェーンは"
                         "ゲーム側で自動的に無効化されます。")

    # 敵の種類キーと表示名。ゲーム側 EnemyType の並びと一致させる。
    ENEMY_TYPE_LABELS = (
        ("melee", "近接型"), ("shooter", "射撃型"), ("heavy", "大型"),
        ("shield", "盾持ち"), ("boss", "ボス"),
    )
    ENEMY_ANIMATION_LABELS = (
        ("idle", "待機（Idle）"), ("move", "移動（Move）"),
        ("attack", "攻撃（Attack）"), ("hit", "被弾（Hit）"),
        ("down", "ダウン（Down）"), ("death", "死亡（Death）"),
    )

    def attach_enemy_textures(self, type_key):
        """種類別モデルへ後からテクスチャ画像を付ける。

        画像はプロジェクトへ取り込んで相対パスを設定へ保存し、
        ゲーム側で順にモデルのテクスチャ枠へ差し替える。
        """
        label = dict(self.ENEMY_TYPE_LABELS)[type_key]
        base = ("enemy", "types", type_key)
        model_value = str(self.get_value((*base, "modelPath")) or "")
        if not model_value:
            self.log(f"テクスチャ後入れ失敗（{label}）: 先に種類別"
                     "モデルを選んでください。", "error")
            messagebox.showerror(
                "テクスチャを付ける",
                f"先に{label}の種類別モデルを選んでください。")
            return
        chosen = filedialog.askopenfilenames(
            parent=self.root, title=f"{label}へ付けるテクスチャ画像を選ぶ",
            filetypes=[("画像", "*.png *.jpg *.jpeg *.bmp *.tga "
                        "*.dds *.gif"), ("すべてのファイル", "*.*")])
        if not chosen:
            return
        folder = (self.repository_root / "assets" / "models" /
                  "imported" / "enemy_textures" / type_key)
        try:
            folder.mkdir(parents=True, exist_ok=True)
            relative_paths = []
            for chosen_path in chosen:
                source = Path(chosen_path)
                safe_stem = re.sub(r"[^A-Za-z0-9_-]+", "_",
                                   source.stem).strip("_") or "texture"
                destination = folder / f"{safe_stem}{source.suffix.lower()}"
                if source.resolve() != destination.resolve():
                    shutil.copy2(source, destination)
                relative_paths.append(self.to_relative_path(destination))
        except OSError as error:
            self.log(f"テクスチャを取り込めません（{label}）: {error}",
                     "error")
            messagebox.showerror("テクスチャを付ける",
                                 f"取り込めませんでした。\n{error}")
            return
        self.set_value((*base, "texturePaths"), relative_paths)
        if self.save_config(create_backup=False):
            self.log(f"{label}へテクスチャ{len(relative_paths)}件を"
                     "付けて保存しました。ゲーム再起動で反映されます。",
                     "ok")
        self.refresh_inspector()

    def _enemy_model_rotation_rows(self, parent, base, is_type):
        """敵モデルの向き補正（ヨー／ピッチ／ロール）と起こすボタン。"""
        self._note(parent, "モデルの向き補正（度）")
        self._number_row(parent, "Yaw Offset（正面）",
                         (*base, "yawOffsetDegrees"), -360.0, 360.0, 1.0)
        self._number_row(parent, "Pitch Offset（前後倒れ）",
                         (*base, "pitchOffsetDegrees"), -180.0, 180.0, 1.0)
        self._number_row(parent, "Roll Offset（左右倒れ）",
                         (*base, "rollOffsetDegrees"), -180.0, 180.0, 1.0)
        if is_type:
            self._note(parent, "横倒しモデルは下のボタンで90°回して"
                               "起き上がる組み合わせを選んでください。"
                               "種類別モデルが空欄の敵には敵共通の"
                               "回転が効きます。回転の基準はモデルの"
                               "原点で、浮く／めり込む場合はPosition "
                               "OffsetのYで合わせてください。実行中の"
                               "ゲームへ反映されます。")
        else:
            self._note(parent, "横倒しモデルは下のボタンで90°回して"
                               "起き上がる組み合わせを選んでください。"
                               "種類別モデルが入っている敵には、その"
                               "種類の回転が効きます。回転の基準は"
                               "モデルの原点で、浮く／めり込む場合は"
                               "各種類のPosition OffsetのYで合わせて"
                               "ください。実行中のゲームへ反映されます。")
        preset_row = ttk.Frame(parent, style="Panel.TFrame")
        preset_row.pack(fill=tk.X, pady=1)
        presets = (
            ("Pitch -90°", -90.0, 0.0),
            ("Pitch +90°", 90.0, 0.0),
            ("Roll +90°", 0.0, 90.0),
            ("Roll -90°", 0.0, -90.0),
            ("倒れ補正を0に戻す", 0.0, 0.0),
        )
        for label, pitch, roll in presets:
            ttk.Button(
                preset_row, text=label,
                command=lambda pitch=pitch, roll=roll:
                    self._apply_enemy_rotation_preset(base, pitch, roll)
            ).pack(side=tk.LEFT, padx=1)

    def _apply_enemy_rotation_preset(self, base, pitch, roll):
        self.set_value((*base, "pitchOffsetDegrees"), pitch)
        self.set_value((*base, "rollOffsetDegrees"), roll)
        self.save_config(create_backup=False)
        self.log(f"敵モデルの倒れ補正を Pitch {pitch:.0f}° / "
                 f"Roll {roll:.0f}° にして保存しました。"
                 "実行中のゲームへ反映されます。", "ok")
        self.refresh_inspector()

    def _inspector_enemy_common(self, parent):
        """敵共通のインスペクター。各種類は左の子項目で編集する。"""
        self._model_preview_section(parent, "enemy")
        model = self._section(parent, "Model（敵共通）")
        self._note(model, "種類別モデルが空欄の敵は、この共通モデルと"
                          "共通アニメーションを使います。近接・射撃・"
                          "大型・盾持ち・ボスの設定は、左メニュー"
                          "Enemiesの下の各種類を選んで編集して"
                          "ください。モデルとアニメーションの差し替えは"
                          "ゲーム再起動で反映されます。")
        self._path_row(model, "敵共通モデル（.mv1 / .vrm / .glb）",
                       ("enemy", "modelPath"),
                       [("モデル", "*.mv1 *.vrm *.glb *.gltf"),
                        ("DxLibモデル", "*.mv1"), ("GLB/glTFモデル", "*.glb *.gltf"),
                        ("VRoidモデル", "*.vrm"),
                        ("すべてのファイル", "*.*")],
                       source_path=("enemy", "modelSourcePath"),
                       allow_fbx=True, allow_vrm=True, auto_save=True)
        self._enemy_model_rotation_rows(model, ("enemy",), is_type=False)
        for key, label in self.ENEMY_ANIMATION_LABELS:
            self._animation_rows(
                parent, f"敵共通 {label}", ("enemy", "animations", key),
                allow_zero_duration=True)
        telegraph = self._section(parent, "攻撃予兆・ダウン表示")
        self._number_row(telegraph, "予兆・ダウン表示の強さ",
                         ("gameplay", "enemyTelegraphStrength"),
                         0, 2, 0.05)
        self._note(telegraph, "攻撃の予備動作では地面の危険範囲と"
                              "頭上の進行表示が判定直前に強くなり、"
                              "WEAK・ダウン中は残り時間と追撃の合図を"
                              "出します。0で追加表示を消します。"
                              "実行中のゲームへ反映されます。")
        behavior = self._section(parent, "攻撃権と間合い")
        self._number_row(behavior, "近接の同時攻撃上限",
                         ("enemy", "meleeAttackTokenLimit"), 1, 16, 1)
        self._number_row(behavior, "射撃の同時攻撃上限",
                         ("enemy", "shooterAttackTokenLimit"), 1, 16, 1)
        self._number_row(behavior, "プレイヤーとの隙間",
                         ("enemy", "playerSeparationGap"), 0, 2.0, 0.05)
        self._number_row(behavior, "敵同士の隙間",
                         ("enemy", "enemySeparationGap"), 0, 2.0, 0.05)
        self._spring_bones_section(parent, "enemy")

    def _inspector_enemy_type(self, parent, key):
        """敵1種類だけのインスペクター。"""
        label = dict(self.ENEMY_TYPE_LABELS)[key]
        self._model_preview_section(parent, f"enemy:{key}")
        self._note(parent, f"{label}だけの設定です。モデルや"
                           "アニメーションが空欄の項目は敵共通を"
                           "使います。Scaleは対数スライダー"
                           "（0.00001〜1.0）で、数値入力でも細かく"
                           "指定できます。差し替えはゲーム再起動で"
                           "反映されます。")
        body = self._section(parent, f"{label}（{key}）")
        base = ("enemy", "types", key)
        self._path_row(
            body, f"{label}モデル（.mv1 / .vrm / .glb、空欄は敵共通）",
            (*base, "modelPath"),
            [("モデル", "*.mv1 *.vrm *.glb *.gltf"),
             ("DxLibモデル", "*.mv1"),
             ("GLB/glTFモデル", "*.glb *.gltf"),
             ("VRoidモデル", "*.vrm"),
             ("すべてのファイル", "*.*")],
            source_path=(*base, "modelSourcePath"),
            allow_fbx=True, allow_vrm=True, auto_save=True,
            attach_label=f"{label}モデル")
        self._enemy_model_rotation_rows(body, base, is_type=True)
        self._number_row(body, "モデルの明るさ",
                         (*base, "modelBrightness"), 0.05, 2.0, 0.05)
        self._note(body, "1.0で素材そのまま。明るく浮いて見える"
                         "モデルは0.6〜0.8へ下げてください。"
                         "実行中のゲームへ反映されます。")
        texture_paths = self.get_value((*base, "texturePaths")) or []
        self._note(body, "後入れテクスチャ: "
                         + (", ".join(texture_paths)
                            if texture_paths else "（なし）"))
        texture_row = ttk.Frame(body, style="Panel.TFrame")
        texture_row.pack(fill=tk.X, pady=1)
        ttk.Button(
            texture_row, text="テクスチャを付ける",
            command=lambda key=key: self.attach_enemy_textures(
                key)).pack(side=tk.LEFT)
        ttk.Button(
            texture_row, text="テクスチャを外す",
            command=lambda base=base: (
                self.set_value((*base, "texturePaths"), []),
                self.save_config(create_backup=False),
                self.refresh_inspector())).pack(side=tk.LEFT, padx=2)
        self._scale_row(body, "Scale", (*base, "scale"))
        self._vector_rows(body, "Position Offset", (*base, "offset"))
        self._number_row(body, "死亡時の接地オフセット",
                         (*base, "deathGroundOffset"), -2.0, 2.0, 0.01)
        self._note(body, "倒れた姿勢が浮く場合は負の値で沈ませ、"
                         "めり込む場合は正の値で上げてください。"
                         "死亡モーションの進行に合わせて効き、"
                         "実行中のゲームへ反映されます。")
        self._number_row(body, "ダウン時の接地オフセット",
                         (*base, "downGroundOffset"), -2.0, 2.0, 0.01)
        self._note(body, "ダウン中の倒れた姿勢が浮く場合は負の値で"
                         "沈ませ、めり込む場合は正の値で上げて"
                         "ください。ダウンの入りと終わりに滑らかに"
                         "効き、実行中のゲームへ反映されます。")
        self._number_row(body, "HP", (*base, "hitPoints"), 1, 10000, 1)
        self._number_row(body, "移動速度", (*base, "moveSpeed"),
                         0, 30, 0.1)
        self._number_row(body, "攻撃力", (*base, "attackDamage"),
                         0, 1000, 1)
        self._number_row(body, "攻撃間隔（秒）",
                         (*base, "attackCooldownSeconds"),
                         0.05, 10, 0.05)
        self._number_row(body, "攻撃判定のタイミング（クリップ割合）",
                         (*base, "attackHitTimingRate"),
                         0.05, 0.95, 0.01)
        self._note(body, "攻撃モーション全体に対する判定発生の位置"
                         "です。0.45なら45%地点で判定が1回だけ発生"
                         "します。振り下ろしや発射の見た目の瞬間に"
                         "合わせてください。実行中のゲームへ反映"
                         "されます。")
        self._number_row(body, "攻撃が当たる正面の半角（度、0で自動）",
                         (*base, "attackHalfAngleDegrees"), 0, 180, 5)
        self._note(body, "70なら正面±70度だけ当たります。0の自動では"
                         "近接・盾持ちが70度、大型・ボスは衝撃波として"
                         "全周（180度）です。予兆の扇も同じ角度に"
                         "なります。実行中のゲームへ反映されます。")
        self._number_row(body, "旋回速度（rad/秒、0で自動）",
                         (*base, "turnSpeed"), 0, 16, 0.1)
        self._note(body, "0の自動では盾持ちだけ遅く（2.6）、背後を取る"
                         "駆け引きが成立します。他の種類は8です。"
                         "実行中のゲームへ反映されます。")
        if key == "shooter":
            shot = self._section(parent, "弾の発生位置")
            self._checkbox_row(shot, "手ボーン基準にする",
                               (*base, "shotOriginUseHand"))
            self._vector_rows(shot, "発生位置のずれ（m）",
                              (*base, "shotOriginOffset"),
                              -3.0, 3.0, 0.01)
            self._note(shot, "既定は胸の位置から弾が出ます。"
                             "手ボーン基準にすると、選んだ手"
                             "（攻撃の軌跡の手の選択、自動は右手優先）"
                             "の現在位置から出るようになり、モデルや"
                             "モーションに追従します。手が取れない"
                             "モデルでは胸の位置へ戻ります。ずれは"
                             "Xが敵から見て右、Yが上、Zが正面方向です。"
                             "予備動作中は発生位置に光が出るので、"
                             "それを見ながら合わせてください。"
                             "予兆の帯も発生位置から引かれます。"
                             "実行中のゲームへ反映されます。")
        if key == "shield":
            shield = self._section(parent, "盾の見た目")
            self._number_row(shield, "盾の濃さ",
                             (*base, "shieldOpacity"), 0, 1.0, 0.01)
            self._color_row(shield, "盾の色1",
                            (*base, "shieldColor"))
            self._color_row(shield, "盾の色2",
                            (*base, "shieldColor2"))
            self._number_row(shield, "盾の大きさ倍率",
                             (*base, "shieldSizeScale"), 0.2, 3.0, 0.05)
            self._number_row(shield, "盾の発光の強さ",
                             (*base, "shieldGlowStrength"), 0, 3.0, 0.05)
            self._note(shield, "盾は半透明のもや状に描かれ、色1と"
                               "色2が層と上下位置で混ざります。"
                               "濃さ0で見えなくなりますが、正面を"
                               "受け止める判定は変わりません。"
                               "大きさ倍率は見た目の幅・高さと、"
                               "受け止める正面の角度の両方に効きます"
                               "（1で従来どおり）。"
                               "盾はライティングを受けない発光として"
                               "描くので、見えにくいときは発光の強さを"
                               "上げてください（既定1.5、0で発光なし）。"
                               "実行中のゲームへ反映されます。")
        trail = self._section(parent, "攻撃の軌跡")
        self._checkbox_row(trail, "近接攻撃の軌跡を出す",
                           (*base, "attackTrailEnabled"))
        self._checkbox_row(trail, "武器を持っている（武器の軌跡）",
                           (*base, "attackTrailHasWeapon"))
        self._choice_row(trail, "軌跡を付ける部位",
                         (*base, "attackTrailHand"),
                         {"auto": "自動（右手優先）",
                          "right": "右手",
                          "left": "左手",
                          "autoFoot": "足・自動（右足優先）",
                          "rightFoot": "右足",
                          "leftFoot": "左足"})
        self._number_row(trail, "手／足から先端までの長さ（m）",
                         (*base, "attackTrailReachMeters"),
                         0.05, 3.0, 0.01)
        self._number_row(trail, "軌跡の太さ倍率",
                         (*base, "attackTrailWidthScale"),
                         0.1, 3.0, 0.05)
        self._number_row(trail, "軌跡が残る時間（秒）",
                         (*base, "attackTrailLifetimeSeconds"),
                         0.05, 1.0, 0.01)
        self._number_row(trail, "軌跡の濃さ",
                         (*base, "attackTrailOpacity"),
                         0, 1.5, 0.05)
        self._color_row(trail, "軌跡の色",
                        (*base, "attackTrailColor"))
        self._note(trail, "選んだ手・足の軌跡になります（自動は"
                          "右優先、足を選ぶと蹴りモーションでも"
                          "軌跡が出ます）。武器持ちは武器フレームが"
                          "あれば武器の先の軌跡になりますが、足を"
                          "選んだ場合は足が優先です。素手・素足は"
                          "長さ0.3前後、"
                          "武器持ちは武器の長さ（0.8〜1.2程度）に"
                          "合わせてください。予備動作では薄く、"
                          "振りが速い区間ほど濃くなります。"
                          "射撃型には出ません。実行中のゲームへ"
                          "反映されます。")
        self._number_row(body, "被弾カプセル半径",
                         (*base, "capsuleRadius"), 0.05, 3.0, 0.01)
        self._number_row(body, "被弾カプセル高さ",
                         (*base, "capsuleHeight"), 0.1, 6.0, 0.01)
        self._checkbox_row(
            body, "カプセルをモデル実寸から自動決定",
            (*base, "capsuleAutoFit"))
        self._note(body, "自動決定が有効な間は、半径と高さの"
                         "手動値は使われません。頭上表示もモデル"
                         "実寸の頭頂へ追従します。")
        self._number_row(body, "移動半径（0で自動）",
                         (*base, "moveRadius"), 0, 1.5, 0.01)
        self._note(body, "移動・壁の押し出し・敵同士の分離に使う"
                         "半径です。被弾カプセル（頭まで含む実寸）"
                         "とは別で、0のときは種類ごとの上限で自動"
                         "決定します。大きくすると壁や入口で"
                         "引っ掛かりやすくなります。実行中の"
                         "ゲームへ反映されます。")
        self._note(body, f"{label}のアニメーション（空欄は敵共通を"
                         "使います。被弾・ダウン・死亡が未設定なら"
                         "従来どおりの見た目になります）")
        for anim_key, anim_label in self.ENEMY_ANIMATION_LABELS:
            self._animation_rows(
                parent, f"{label} {anim_label}",
                (*base, "animations", anim_key),
                allow_zero_duration=True)
        self._spring_bones_section(
            parent, f"enemy:{key}", base=(*base, "springBones"))

    def _inspector_animator(self, parent):
        body = self._section(parent, "Animator（ビヘイビアツリー）")
        self._note(body, "ステート選択はセレクタ／シーケンス／条件ノードの"
                         "ツリーで評価します。優先順位は上から順です。"
                         "数値は保存すると実行中のゲームと"
                         "アニメーションプレビューへ反映されます。")
        tree_lines = (
            "Selector（優先順位順）",
            "  1. Sequence: 死亡条件 -> Death（敵）",
            "  2. Sequence: ダウン条件 -> Down（敵）",
            "  3. Sequence: 被弾条件 -> Hit（敵）",
            "  4. Sequence: 回避条件 -> Dodge",
            "  5. Sequence: ジャンプ条件 -> Jump",
            "  6. Sequence: 攻撃条件 -> Attack（敵）",
            "  7. Sequence: 空中 -> 現在ステート保持",
            "  8. Sequence: 接地＋ダッシュ中 -> Dash",
            "  9. Sequence: 接地＋移動入力 -> Move",
            "  10. Sequence: 常時 -> Idle",
            "並行: Reload > CoinThrow > Shoot > Aim（上半身）",
        )
        for line in tree_lines:
            ttk.Label(body, text=line).pack(anchor=tk.W)
        ttk.Button(body, text="アニメーションプレビューを起動",
                   command=self.launch_animation_preview).pack(
                       anchor=tk.W, pady=4)
        # ---- ブレンド確認（モデルを見ながら遷移を調整する） ----
        blend = self._section(parent, "ブレンド確認（モデルで見る）")
        self._note(blend, "アニメーションプレビューを起動した状態で"
                          "有効にすると、選んだ2ステートを指定の"
                          "ブレンド率で混ぜて表示します。スライダーを"
                          "動かすと約0.5秒でプレビューへ反映されます。"
                          "下の各ステートのブレンド時間を変えながら"
                          "「遷移を繰り返し再生」で違和感を確認して"
                          "ください。確認が終わったら無効に戻します"
                          "（本編の遷移には影響しません）。")
        blend_base = ("animator", "blendPreview")
        self._checkbox_row(blend, "ブレンド確認を有効にする",
                           (*blend_base, "enabled"))
        state_choices = (
            ("idle", "Idle（待機）"), ("move", "Move（移動）"),
            ("jump", "Jump（ジャンプ）"), ("dodge", "Dodge（回避）"),
            ("aim", "Aim（構え）"), ("attack", "Attack（攻撃）"),
            ("shoot", "Shoot（射撃）"),
            ("coinThrow", "CoinThrow（コイン投げ）"),
            ("reload", "Reload（リロード）"),
            ("dash", "Dash（ダッシュ）"),
            ("hit", "Hit（被弾・敵）"), ("down", "Down（ダウン・敵）"),
            ("death", "Death（死亡・敵）"),
        )
        key_to_label = {key: label for key, label in state_choices}

        def _choice_row(parent, label, path, choices):
            row = ttk.Frame(parent, style="Panel.TFrame")
            row.pack(fill=tk.X, pady=1)
            ttk.Label(row, text=label, width=16).pack(side=tk.LEFT)
            combo = ttk.Combobox(row, values=list(choices),
                                 state="readonly", width=22)
            current = str(self.get_value(path))
            combo.set(choices.get(current, next(iter(choices.values()))))
            combo.pack(side=tk.LEFT, padx=4)

            def on_selected(_event, combo=combo, path=path,
                            choices=choices):
                selected = combo.get()
                for key, text in choices.items():
                    if text == selected:
                        self.set_value(path, key)
                        break

            combo.bind("<<ComboboxSelected>>", on_selected)
            return combo

        _choice_row(blend, "対象", (*blend_base, "target"),
                    {"player": "Player（プレイヤー）",
                     "enemy": "Enemy（敵・近接型）",
                     "enemy:melee": "Enemy 近接型",
                     "enemy:shooter": "Enemy 射撃型",
                     "enemy:heavy": "Enemy 大型",
                     "enemy:shield": "Enemy 盾持ち",
                     "enemy:boss": "Enemy ボス"})
        _choice_row(blend, "遷移元", (*blend_base, "fromState"),
                    key_to_label)
        _choice_row(blend, "遷移先", (*blend_base, "toState"),
                    key_to_label)
        self._number_row(blend, "ブレンド率（0〜1）",
                         (*blend_base, "blendRate"), 0.0, 1.0, 0.01)
        self._checkbox_row(
            blend, "遷移を繰り返し再生する（遷移先のブレンド時間で）",
            (*blend_base, "playTransition"))
        self._note(blend, "敵はIdle／Move／Attack／Hit／Down／Deathに"
                          "対応します。種類を選ぶと、その種類のモデルと"
                          "アニメーター設定で確認できます。上半身"
                          "ステート（Aim等）は全身表示で確認します。")
        self._note(body, "ルートモーションを有効にしたステートでは、"
                         "アニメーションの腰の移動量でキャラクターが"
                         "実際に動きます（コード側の移動は止まります）。"
                         "既定は無効で、その場再生です。上下動も"
                         "位置へ反映する場合は別途チェックしてください。"
                         "保存すると実行中へ反映されます。Aimは上半身レイヤーのため"
                         "ルートモーションは適用されません。")
        self._note(body, "プレビュー操作: WASD移動 / Spaceジャンプ / "
                         "X回避 / 右クリック構え / 左クリック射撃 / "
                         "F・中クリックコイン / Rリロード / "
                         "Tabでプレイヤー・敵5種類切替 / 敵対象時H被弾・"
                         "Jダウン・K死亡 / P一時停止 / Nコマ送り / "
                         "1〜4再生速度 / T位置リセット / 中ドラッグ・Q/Eカメラ / "
                         "ホイールズーム / F5再読み込み / Esc終了")
        state_labels = (
            ("idle", "Idle（待機）"), ("move", "Move（移動）"),
            ("jump", "Jump（ジャンプ）"), ("dodge", "Dodge（回避）"),
            ("aim", "Aim（構え・上半身）"), ("attack", "Attack（攻撃）"),
            ("shoot", "Shoot（射撃・上半身）"),
            ("coinThrow", "CoinThrow（コイン投げ・上半身）"),
            ("reload", "Reload（リロード・上半身）"),
            ("dash", "Dash（ダッシュ）"),
            ("hit", "Hit（被弾・敵）"), ("down", "Down（ダウン・敵）"),
            ("death", "Death（死亡・敵）"),
        )
        condition_labels = (
            ("dodgeEnabled", "回避条件を有効にする"),
            ("jumpEnabled", "ジャンプ条件を有効にする"),
            ("aimEnabled", "照準条件を有効にする"),
            ("attackEnabled", "攻撃条件を有効にする"),
            ("moveEnabled", "移動条件を有効にする"),
            ("dashEnabled", "ダッシュ条件を有効にする"),
            ("hitEnabled", "被弾条件を有効にする（敵）"),
            ("downEnabled", "ダウン条件を有効にする（敵）"),
            ("deathEnabled", "死亡条件を有効にする（敵）"),
        )
        animator_targets = (
            (("animator", "player"), "Player"),
            (("animator", "enemy"), "Enemy（敵共通・移行用）"),
        ) + tuple(
            (("animator", "enemyTypes", key), f"Enemy {label}")
            for key, label in self.ENEMY_TYPE_LABELS)
        for base, target_label in animator_targets:
            section = self._section(parent, f"Animator: {target_label}")
            self._number_row(section, "移動入力しきい値",
                             (*base, "moveInputThreshold"), 0.0, 1.0, 0.01)
            for key, label in condition_labels:
                self._checkbox_row(section, label, (*base, key))
            for state_key, state_label in state_labels:
                ttk.Label(section, text=state_label).pack(
                    anchor=tk.W, pady=(6, 0))
                state_base = (*base, "states", state_key)
                self._number_row(section, "  ブレンド時間（秒）",
                                 (*state_base, "blendSeconds"),
                                 0.0, 2.0, 0.01)
                self._number_row(section, "  再生速度",
                                 (*state_base, "playbackSpeed"),
                                 0.01, 10.0, 0.05)
                self._checkbox_row(section, "  ループ再生",
                                   (*state_base, "loop"))
                self._checkbox_row(
                    section, "  ルートモーション（移動量で動く）",
                    (*state_base, "rootMotion"))
                self._number_row(section, "  ルート移動量の倍率",
                                 (*state_base, "rootMotionScale"),
                                 0.0, 5.0, 0.05)
                self._checkbox_row(
                    section, "  上下動も位置へ反映する",
                    (*state_base, "rootMotionVertical"))


    def attach_gun_textures(self):
        """銃モデルへ後からテクスチャ画像を付ける。

        MV1が参照するテクスチャ名が分かる場合は、その名前で
        モデル横へ置く（ゲームとプレビューの両方で読まれる）。
        あわせて assets 配下へ取り込んだ相対パスを設定へ保存し、
        ゲーム側でも同じ順番でテクスチャを差し替える。
        """
        try:
            model_value = str(self.get_value(("gun", "modelPath")) or "")
            model_path = self.resolve_path(model_value) if model_value else None
            if model_path is None or not model_path.is_file():
                self.log("テクスチャ後入れ失敗: 先に銃モデル（.mv1）を"
                         "選んでください。", "error")
                messagebox.showerror(
                    "テクスチャを付ける",
                    "先に銃モデル（.mv1）を選んでください。")
                return
            chosen = filedialog.askopenfilenames(
                parent=self.root, title="銃へ付けるテクスチャ画像を選ぶ",
                initialdir=str(model_path.parent),
                filetypes=[("画像", "*.png *.jpg *.jpeg *.bmp *.tga "
                            "*.dds *.gif"), ("すべてのファイル", "*.*")])
            if not chosen:
                return
            references = []
            if model_path.suffix.lower() == ".mv1":
                references = self._mv1_texture_references(model_path)
            import_folder = (self.repository_root / "assets" / "models" /
                             "imported" / "gun_textures")
            import_folder.mkdir(parents=True, exist_ok=True)
            attached = []
            used_references = set()
            for index, chosen_path in enumerate(chosen):
                source = Path(chosen_path)
                if not source.is_file():
                    self.log(f"テクスチャ後入れ失敗: 見つかりません: "
                             f"{chosen_path}", "error")
                    continue
                # 取り込み名は非ASCIIを英数字化する。
                safe_stem = re.sub(r"[^A-Za-z0-9_-]+", "_",
                                   source.stem).strip("_") or \
                    f"gun_texture_{index + 1}"
                imported = import_folder / \
                    f"{safe_stem}{source.suffix.lower()}"
                if source.resolve() != imported.resolve():
                    shutil.copy2(source, imported)
                attached.append(self.to_relative_path(imported))
                # MV1の参照名へ合わせる。名前が合う参照を優先し、
                # 無ければ未使用の参照を順に使う。
                reference = None
                for candidate in references:
                    if candidate in used_references:
                        continue
                    if Path(candidate.replace("\\", "/")).stem.lower() == \
                            source.stem.lower():
                        reference = candidate
                        break
                if reference is None:
                    for candidate in references:
                        if candidate not in used_references:
                            reference = candidate
                            break
                if reference is not None:
                    used_references.add(reference)
                    relative = reference.replace("\\", "/")
                    if ":" in relative or relative.startswith("/"):
                        relative = relative.split("/")[-1]
                    relative = relative.lstrip("./")
                    if not relative or ".." in relative.split("/"):
                        relative = Path(relative).name
                    target = model_path.parent / relative
                    target.parent.mkdir(parents=True, exist_ok=True)
                    if source.resolve() != target.resolve():
                        shutil.copy2(source, target)
                    self.log(f"テクスチャをMV1の参照名で置きました: "
                             f"{self.to_relative_path(target)}", "ok")
            if not attached:
                self.log("テクスチャ後入れ失敗: 付けられる画像が"
                         "ありませんでした。", "error")
                return
            if not references:
                self.log("注意: MV1の中にテクスチャ参照が見つかり"
                         "ません。設定へ保存した画像をゲーム側で"
                         "差し替えますが、マテリアルにテクスチャ枠が"
                         "無い場合は変換し直しが必要です。", "warning")
            self.config.setdefault("gun", {})["texturePaths"] = attached
            self.mark_dirty()
            self.push_history()
            if self.save_config(create_backup=False):
                self.log(f"銃テクスチャを{len(attached)}枚付けて"
                         f"保存しました: {'、'.join(attached)}。"
                         "ゲーム再起動かプレビュー再生成で反映されます。",
                         "ok")
            else:
                self.log("銃テクスチャを付けましたが、保存に失敗"
                         "しました。", "warning")
            self.refresh_inspector()
            self.draw_preview(force=True)
        except Exception as error:  # noqa: BLE001 - 無言失敗を防ぐ
            self.log(f"テクスチャ後入れ失敗: {error}", "error")
            messagebox.showerror("テクスチャを付ける",
                                 f"付けられませんでした。\n{error}")

    def clear_gun_textures(self):
        """後入れテクスチャの設定を外す（置いた画像自体は残す）。"""
        self.config.setdefault("gun", {})["texturePaths"] = []
        self.mark_dirty()
        self.push_history()
        self.save_config(create_backup=False)
        self.log("銃の後入れテクスチャ設定を外しました。"
                 "モデル横へ置いた画像は残っています。", "ok")
        self.refresh_inspector()

    def _inspector_gun(self, parent):
        self._model_preview_section(parent, "gun")
        model = self._section(parent, "Model")
        self._path_row(model, "銃モデル（.mv1 / .vrm / .glb、空欄でコード描画銃）",
                       ("gun", "modelPath"),
                       [("モデル", "*.mv1 *.vrm *.glb *.gltf"),
                        ("DxLibモデル", "*.mv1"), ("GLB/glTFモデル", "*.glb *.gltf"),
                        ("VRoidモデル", "*.vrm"),
                        ("すべてのファイル", "*.*")],
                       source_path=("gun", "modelSourcePath"), allow_fbx=True,
                       allow_vrm=True)
        texture_row = ttk.Frame(model, style="Panel.TFrame")
        texture_row.pack(fill=tk.X, pady=1)
        ttk.Button(texture_row, text="テクスチャを付ける",
                   command=self.attach_gun_textures).pack(side=tk.LEFT)
        ttk.Button(texture_row, text="テクスチャを外す",
                   command=self.clear_gun_textures).pack(side=tk.LEFT, padx=2)
        gun_textures = self.config.get("gun", {}).get("texturePaths") or []
        self._note(model, "後入れテクスチャ: " + (
            "、".join(gun_textures) if gun_textures else "（なし）") +
            "。変換後にテクスチャが無くても、画像を選ぶと"
            "MV1の参照名でモデル横へ置き、設定へも保存します。"
            "複数選択で複数マテリアルへ順に付けられます。")
        fit = self._section(parent, "向き・大きさ・手への付き方（自動フィット）")
        self._checkbox_row(
            fit, "自動フィット（実寸・グリップ位置・銃口の向き）",
            ("gun", "autoFitToHand"))
        self._number_row(fit, "銃の全長（m）",
                         ("gun", "targetLengthMeters"), 0.01, 0.6, 0.005)
        self._scale_row(fit, "大きさ倍率", ("gun", "scale"), maximum=3.0)
        self._note(fit, "大きさ倍率は対数スライダーです"
                        "（0.00001〜3.0、数値入力も可）。自動フィット中は"
                        "全長へ掛かる倍率、切っている場合はそのままの"
                        "表示スケールになります。")
        muzzle_axis = self.get_value(("gun", "modelMuzzleAxis")) or {}
        axis_label = {(0, 0, 1): "+Z", (0, 0, -1): "-Z",
                      (1, 0, 0): "+X", (-1, 0, 0): "-X",
                      (0, 1, 0): "+Y", (0, -1, 0): "-Y"}.get(
            tuple(int(round(float(muzzle_axis.get(k, 0))))
                  for k in ("x", "y", "z")), "カスタム")
        self._note(fit, f"モデルで銃口が向いている軸: {axis_label}。"
                        "選んだ軸が指先の向きへ一致するよう"
                        "自動で回転します。向きが逆なら反対の軸を"
                        "押してください。")
        axis_row = ttk.Frame(fit, style="Panel.TFrame")
        axis_row.pack(fill=tk.X, pady=1)
        for label, axis, up in (
                ("銃口 +Z", (0, 0, 1), (0, 1, 0)),
                ("銃口 -Z", (0, 0, -1), (0, 1, 0)),
                ("銃口 +X", (1, 0, 0), (0, 1, 0)),
                ("銃口 -X", (-1, 0, 0), (0, 1, 0)),
                ("銃口 +Y", (0, 1, 0), (0, 0, -1)),
                ("銃口 -Y", (0, -1, 0), (0, 0, 1))):
            def apply_axis(axis=axis, up=up):
                for key, value in zip(("x", "y", "z"), axis):
                    self.set_value(("gun", "modelMuzzleAxis", key),
                                   float(value))
                for key, value in zip(("x", "y", "z"), up):
                    self.set_value(("gun", "modelUpAxis", key), float(value))
                self.refresh_inspector()
            ttk.Button(axis_row, text=label,
                       command=apply_axis).pack(side=tk.LEFT, padx=1)
        fingertip_axis = self.get_value(("gun", "handFingertipAxis")) or {}
        fingertip_label = {(0, 0, 0): "自動（指ボーン）",
                           (1, 0, 0): "+X", (-1, 0, 0): "-X",
                           (0, 1, 0): "+Y", (0, -1, 0): "-Y",
                           (0, 0, 1): "+Z", (0, 0, -1): "-Z"}.get(
            tuple(int(round(float(fingertip_axis.get(k, 0))))
                  for k in ("x", "y", "z")), "カスタム")
        self._note(fit, f"指先方向の決め方: {fingertip_label}。"
                        "銃口は構え・射撃・通常時のすべてで指先方向へ"
                        "一致します。自動でずれる場合は、手ボーン空間で"
                        "指先が向く軸を選んでください。")
        fingertip_row = ttk.Frame(fit, style="Panel.TFrame")
        fingertip_row.pack(fill=tk.X, pady=1)
        for label, axis in (("指先 自動", (0, 0, 0)),
                            ("指先 +X", (1, 0, 0)), ("指先 -X", (-1, 0, 0)),
                            ("指先 +Y", (0, 1, 0)), ("指先 -Y", (0, -1, 0)),
                            ("指先 +Z", (0, 0, 1)), ("指先 -Z", (0, 0, -1))):
            def apply_fingertip(axis=axis):
                for key, value in zip(("x", "y", "z"), axis):
                    self.set_value(("gun", "handFingertipAxis", key),
                                   float(value))
                self.refresh_inspector()
            ttk.Button(fingertip_row, text=label,
                       command=apply_fingertip).pack(side=tk.LEFT, padx=1)
        self._vector_rows(
            fit, "グリップ位置（割合 X横 Y上下 Z前後、0=下端・後端）",
            ("gun", "gripAnchorRates"), 0, 1, 0.01)
        self._note(fit, "グリップ位置が右手ボーンへ来ます。銃が手より"
                        "前へ出過ぎる場合はZを大きく、下へ沈む場合は"
                        "Yを小さくしてください。変更は約0.5秒で"
                        "実行中のゲームへ反映されます。")
        ttk.Label(fit, text="銃の向きの微調整（指先方向が基準）").pack(
            anchor=tk.W, pady=(4, 0))
        self._note(fit, "0で銃口は手の指先方向そのままです。"
                        "カメラを回しても手が動かなければ"
                        "銃の向きは変わりません。構え・射撃・通常時・"
                        "アニメーションプレビューすべてに効きます。")
        self._number_row(fit, "左右回転（度、+で右）",
                         ("gun", "orientationYawOffsetDegrees"),
                         -180.0, 180.0, 0.5)
        self._number_row(fit, "上下回転（度、+で上）",
                         ("gun", "orientationPitchOffsetDegrees"),
                         -180.0, 180.0, 0.5)
        self._number_row(fit, "傾き（度、+で右側が上）",
                         ("gun", "orientationRollOffsetDegrees"),
                         -180.0, 180.0, 0.5)
        transform = self._section(parent, "Transform（微調整）")
        self._vector_rows(transform, "手からの位置（X右 Y上 Z前）",
                          ("gun", "offset"), -5, 5, 0.01)
        self._vector_rows(transform, "Rotation Offset（度、手なし時のみ）",
                          ("gun", "rotationDegrees"), -180, 180, 1)
        self._vector_rows(transform, "Muzzle Offset",
                          ("gun", "muzzleOffset"), -5, 5, 0.01)
        hand = self._section(parent, "Hand Attachment（手持ち）")
        self._checkbox_row(hand, "右手ボーンへ追従する",
                           ("gun", "attachToHand"))
        bone_row = ttk.Frame(hand, style="Panel.TFrame")
        bone_row.pack(fill=tk.X, pady=1)
        ttk.Label(bone_row, text="手ボーン名（空欄で自動）",
                  width=16).pack(side=tk.LEFT)
        bone_entry = ttk.Entry(bone_row)
        bone_entry.pack(side=tk.LEFT, fill=tk.X, expand=True)
        bone_entry.insert(0, str(self.get_value(("gun", "handBoneName"))))
        bone_entry.bind(
            "<FocusOut>",
            lambda _e: self.set_value(("gun", "handBoneName"),
                                      bone_entry.get().strip()))
        bone_entry.bind(
            "<Return>",
            lambda _e: self.set_value(("gun", "handBoneName"),
                                      bone_entry.get().strip()))
        self._vector_rows(hand, "手へのオフセット（X右 Y上 Z前）",
                          ("gun", "handOffset"), -5, 5, 0.01)
        self._vector_rows(hand, "手への回転（度）",
                          ("gun", "handRotationDegrees"), -180, 180, 1)
        self._note(hand, "VRM・Mixamo・一般名・MMD名の右手ボーンを"
                         "自動で探します。見つからない場合は従来の"
                         "固定位置へ戻ります。コインは左手から投げます。")
        firing = self._section(parent, "Firing / Reload（射撃・リロード）")
        self._number_row(firing, "マガジン容量",
                         ("gun", "magazineCapacity"), 1, 999, 1)
        self._number_row(firing, "リロード時間（秒）",
                         ("gun", "reloadSeconds"), 0.05, 10, 0.05)
        self._number_row(firing, "射撃間隔（秒）",
                         ("gun", "fireIntervalSeconds"), 0.01, 5, 0.01)
        self._number_row(firing, "威力", ("gun", "damage"), 0, 10000, 1)
        self._number_row(firing, "反動の強さ",
                         ("gun", "recoilStrength"), 0, 5, 0.05)
        spread = self._section(parent, "Reticle Spread（レティクル拡散）")
        self._number_row(spread, "腰撃ち拡散（度）",
                         ("gun", "hipSpreadDegrees"), 0, 30, 0.05)
        self._number_row(spread, "構え直後拡散（度）",
                         ("gun", "aimInitialSpreadDegrees"), 0, 30, 0.05)
        self._number_row(spread, "構え最小拡散（度）",
                         ("gun", "aimMinimumSpreadDegrees"), 0, 30, 0.01)
        self._number_row(spread, "収束速度（/秒）",
                         ("gun", "spreadConvergencePerSecond"), 0, 30, 0.1)
        self._number_row(spread, "射撃で開く量（度）",
                         ("gun", "spreadBloomPerShotDegrees"), 0, 30, 0.05)
        self._number_row(spread, "移動で開く量（度）",
                         ("gun", "moveSpreadDegrees"), 0, 30, 0.05)
        self._note(transform, "位置・回転・大きさは保存すると実行中の"
                              "ゲームへも反映されます（約0.5秒）。"
                              "Play／ゲーム起動時は自動で保存されます。"
                              "Visual Studioから直接起動する場合は、"
                              "先にエディタで保存してください。")

    def _inspector_camera(self, parent):
        normal = self._section(parent, "Camera: 通常")
        self._number_row(normal, "距離", ("camera", "normalDistance"), 1, 40, 0.1)
        self._number_row(normal, "高さ", ("camera", "normalHeight"), -2, 10, 0.05)
        self._number_row(normal, "左右オフセット",
                         ("camera", "normalSideOffset"), -10, 10, 0.05)
        self._number_row(normal, "FOV（度）",
                         ("camera", "normalFieldOfViewDegrees"), 20, 140, 0.5)
        self._number_row(normal, "障害物から戻る速さ",
                         ("camera", "collisionReleaseSpeed"), 0.5, 12, 0.1)
        self._number_row(normal, "壁・柱から空ける距離",
                         ("camera", "collisionClearance"), 0.1, 0.8, 0.05)
        self._number_row(normal, "敵判定の倍率",
                         ("camera", "collisionEnemyScale"), 0, 1, 0.05)
        self._number_row(normal, "寄せ後の保持時間（秒）",
                         ("camera", "collisionHoldSeconds"), 0, 0.6, 0.02)
        self._note(normal, "カメラ判定は壁・柱・大きな構造物だけに反応し、"
                           "敵・小物・低い遮蔽物・手すりには引っ掛かり"
                           "ません。壁・柱から空ける距離を大きくすると"
                           "角で距離が跳びにくくなります。敵判定の倍率は"
                           "敵の内側へ入ったときの押し出しの強さで、0で"
                           "敵を無視します。保持時間は寄せた直後に戻しを"
                           "止める時間です。変更は自動保存され、実行中の"
                           "ゲームへ反映されます。")
        lock = self._section(parent, "Camera: ロックオン")
        self._number_row(lock, "最小距離",
                         ("camera", "lockOnMinimumDistance"), 1, 40, 0.1)
        self._number_row(lock, "最大距離",
                         ("camera", "lockOnMaximumDistance"), 1, 40, 0.1)
        self._number_row(lock, "高さ", ("camera", "lockOnHeight"), -2, 10, 0.05)
        self._number_row(lock, "左右オフセット",
                         ("camera", "lockOnSideOffset"), -10, 10, 0.05)
        self._number_row(lock, "FOV（度）",
                         ("camera", "lockOnFieldOfViewDegrees"), 20, 140, 0.5)
        aim = self._section(parent, "Camera: 構え（肩越し）")
        self._checkbox_row(aim, "肩・頭ボーンから自動で決める",
                           ("camera", "aimAutoShoulder"))
        self._number_row(aim, "距離", ("camera", "aimDistance"), 0.5, 30, 0.1)
        self._number_row(aim, "高さ手動オフセット",
                         ("camera", "aimHeightOffset"), -5, 5, 0.05)
        self._number_row(aim, "横手動オフセット",
                         ("camera", "aimSideOffset"), -5, 5, 0.05)
        self._number_row(aim, "肩幅の倍率",
                         ("camera", "aimShoulderSideScale"), 0, 3, 0.05)
        self._number_row(aim, "FOV（度）",
                         ("camera", "aimFieldOfViewDegrees"), 10, 150, 0.5)
        self._number_row(aim, "感度倍率",
                         ("camera", "aimSensitivityScale"), 0.01, 3, 0.01)
        self._number_row(aim, "移動速度倍率",
                         ("camera", "aimMoveSpeedScale"), 0.01, 3, 0.01)
        self._number_row(aim, "寄る時間（秒）",
                         ("camera", "aimBlendSeconds"), 0.01, 2, 0.01)
        self._note(aim, "自動では頭・肩ボーン（VRM・Mixamo・一般名・"
                        "MMD名）から身長と肩位置を推定します。"
                        "ボーンが無い場合は身長推定へ戻ります。"
                        "手動オフセットは自動値へ加算されます。")
        control = self._section(parent, "操作")
        self._number_row(control, "マウス感度",
                         ("camera", "mouseSensitivity"), 0.0001, 0.02, 0.0001)
        self._number_row(control, "スティック横感度",
                         ("camera", "stickYawSpeed"), 0, 10, 0.1)
        self._number_row(control, "スティック縦感度",
                         ("camera", "stickPitchSpeed"), 0, 10, 0.1)
        self._number_row(control, "ピッチ最小（度）",
                         ("camera", "pitchMinimumDegrees"), -90, 90, 1)
        self._number_row(control, "ピッチ最大（度）",
                         ("camera", "pitchMaximumDegrees"), -90, 90, 1)

    def _inspector_coin(self, parent):
        body = self._section(parent, "Coin")
        self._note(body, "武器ステータス（パラメータシート）: "
                         "威力・最大枚数・スロー倍率はここでまとめて調整します。")
        self._number_row(body, "最大枚数（2〜5）",
                         ("coin", "maxCount"), 2, 5, 1)
        self._number_row(body, "コイン反射の威力",
                         ("coin", "damage"), 0, 500, 1)
        self._number_row(body, "ジャスト威力倍率",
                         ("coin", "justDamageScale"), 0, 10, 0.1)
        self._number_row(body, "スロー倍率（世界時間）",
                         ("coin", "slowTimescale"), 0.05, 1, 0.01)
        self._number_row(body, "半径", ("coin", "radius"), 0.05, 2.0, 0.01)
        self._vector_rows(body, "投げ位置オフセット（X右 Y上 Z前）",
                          ("coin", "throwOffset"), -5, 5, 0.01)
        self._note(body, "左手ボーンが見つかる場合は手元から投げ、"
                         "このオフセットは見つからない場合に使います。")
        self._number_row(body, "連打受付時間（秒）",
                         ("coin", "throwInputWindowSeconds"), 0.05, 1.0, 0.01)
        self._number_row(body, "横方向の散らし幅",
                         ("coin", "throwSpreadSpeed"), 0, 3, 0.01)
        self._number_row(body, "ランダム誤差",
                         ("coin", "throwRandomSpreadSpeed"), 0, 1, 0.01)
        self._number_row(body, "連鎖1枚ごとの威力加算",
                         ("coin", "chainDamageScalePerCoin"), 0, 2, 0.01)
        self._number_row(body, "アクティブリロード片道秒",
                         ("coin", "activeReloadSeconds"), 0.2, 3, 0.01)
        self._number_row(body, "ジャストエリア中心",
                         ("coin", "activeReloadJustCenter"), 0, 1, 0.01)
        self._number_row(body, "ジャストエリア半幅",
                         ("coin", "activeReloadJustHalfWidth"), 0.01, 0.5, 0.01)
        self._number_row(body, "失敗時回復枚数",
                         ("coin", "activeReloadFailRecovery"), 0, 5, 1)
        self._number_row(body, "前方初速",
                         ("coin", "forwardSpeed"), 0, 20, 0.1)
        self._number_row(body, "上向き初速",
                         ("coin", "upwardSpeed"), 1, 20, 0.1)
        self._number_row(body, "コイン重力（小さいほど長く滞空）",
                         ("coin", "gravity"), 1, 40, 0.1)
        self._number_row(body, "コイン時間倍率",
                         ("coin", "timescale"), 0.05, 2, 0.01)
        self._number_row(body, "構えスロー中の追加倍率",
                         ("coin", "aimSlowTimescaleScale"), 0.05, 1, 0.01)
        self._number_row(body, "ジャスト判定の垂直速度上限",
                         ("coin", "justVerticalSpeedThreshold"), 0.1, 6, 0.1)
        self._number_row(body, "自動回復（秒／枚、0で無効）",
                         ("coin", "autoRecoverySeconds"), 0, 30, 0.1)
        self._number_row(body, "自動ズームアウト画角上限（度）",
                         ("coin", "autoZoomFieldOfViewDegrees"), 0, 30, 0.5)
        self._number_row(body, "自動ズームアウト距離上限（m）",
                         ("coin", "autoZoomDistance"), 0, 5, 0.1)
        self._number_row(body, "連鎖跳弾の弾道ディレイ（秒／区間）",
                         ("coin", "chainTracerDelaySeconds"), 0, 0.15, 0.005)
        self._note(body, "弾道がコインからコイン、最後に敵へ順に"
                         "現れる間隔です。ダメージは遅れません。"
                         "0で従来どおり全区間を同時表示します。")
        self._note(body, "連鎖後の破片: 空中コインを撃つと連鎖の順に"
                         "1枚ずつ砕け、破片が真下へ扇状に降り注ぎます。"
                         "ジャストで破片の数と威力が増えます。")
        self._number_row(body, "破片の数（1枚分）",
                         ("coin", "shardCount"), 0, 24, 1)
        self._number_row(body, "破片の数（ジャスト時）",
                         ("coin", "shardJustCount"), 0, 32, 1)
        self._number_row(body, "破片の威力（1枚分）",
                         ("coin", "shardDamage"), 0, 500, 1)
        self._number_row(body, "破片のジャスト威力倍率",
                         ("coin", "shardJustDamageScale"), 0, 10, 0.1)
        self._number_row(body, "破片が届く半径（m）",
                         ("coin", "shardRadius"), 0, 10, 0.1)
        self._number_row(body, "砕ける間隔（秒）",
                         ("coin", "shardDelaySeconds"), 0, 1, 0.01)
        self._note(body, "置きコイン: コイン投げ（L1／F）長押しで足元前方へ"
                         "置き、撃つと範囲起爆します。空中コインが地面に"
                         "落ちた場合も置きコインになります。")
        self._number_row(body, "長押しで置くまでの秒数",
                         ("coin", "placedHoldSeconds"), 0.1, 2, 0.05)
        self._number_row(body, "置く位置の前方距離（m）",
                         ("coin", "placedForwardDistance"), 0.5, 8, 0.1)
        self._number_row(body, "置きコインが残る秒数",
                         ("coin", "placedLifetimeSeconds"), 0, 60, 0.5)
        self._number_row(body, "起爆の半径（m）",
                         ("coin", "placedExplosionRadius"), 0, 12, 0.1)
        self._number_row(body, "起爆の威力",
                         ("coin", "placedExplosionDamage"), 0, 500, 1)
        self._note(body, "誘爆: 破片が当たった置きコインと、起爆範囲の"
                         "輪が重なる置きコインは、少し時間差で誘爆します。")
        self._number_row(body, "誘爆の間隔（秒）",
                         ("coin", "chainDetonationDelaySeconds"), 0, 1, 0.01)
        self._number_row(body, "爆発エフェクトの派手さ",
                         ("coin", "explosionEffectScale"), 0, 3, 0.1)
        self._note(body, "弱点マーク: 構え（L2／右クリック）ながら"
                         "コイン投げ（L1／F）で照準方向へ真っ直ぐ投げ、"
                         "直接当てた敵への銃撃がクリティカルになります。"
                         "飛行中コインに敵弾が当たると跳ね返します。")
        self._number_row(body, "弱点狙い投げの初速（m/s）",
                         ("coin", "weakMarkThrowSpeed"), 5, 60, 1)
        self._number_row(body, "弱点マークの持続秒数",
                         ("coin", "weakMarkDurationSeconds"), 0, 30, 0.5)
        self._number_row(body, "弱点マーク中の銃撃倍率",
                         ("coin", "weakMarkCriticalScale"), 1, 10, 0.1)
        self._number_row(body, "敵弾を跳ね返す距離（m）",
                         ("coin", "bulletReflectRadius"), 0, 3, 0.05)
        self._note(body, "コインは連打した枚数をまとめて投げ、"
                         "空中にあるときに構えるとスローになります。"
                         "ストックは自動回復し、G／RBの"
                         "アクティブリロード成功で全回復します。")
        self._note(body, "コインで倒したい場面作り: ウェーブの敵を"
                         "同じ出現地点へ固めて出し、連鎖跳弾と破片、"
                         "置きコイン起爆・誘爆がまとめて効く瞬間を作ります。"
                         "通常敵は銃だけでも倒せます。固める数の変更は"
                         "次のウェーブから、返しの数値は実行中に反映されます。")
        self._number_row(body, "密集ウェーブで固める数（0〜1で分散）",
                         ("coin", "denseWavePackSize"), 0, 8, 1)
        self._number_row(body, "密集ウェーブの広がり半径（m）",
                         ("coin", "denseWavePackRadius"), 0, 6, 0.1)
        self._note(body, "コイン撃破の返し: 連鎖跳弾・破片・置きコイン"
                         "起爆・敵弾反射・弱点マーク中の銃撃で倒すと、"
                         "銃だけの撃破より少し得になります。")
        self._number_row(body, "コイン撃破の追加スコア（1体）",
                         ("coin", "coinKillBonusScore"), 0, 5000, 50)
        self._number_row(body, "コイン撃破のHP回復（1体）",
                         ("coin", "coinKillHeal"), 0, 30, 0.5)
        self._number_row(body, "コイン撃破の追加スタイル（1体）",
                         ("coin", "coinKillStylePoints"), 0, 300, 5)
        self._number_row(body, "コイン撃破で回復を早める秒数",
                         ("coin", "coinKillRecoveryBoostSeconds"), 0, 3, 0.1)

    def _obstacle_editor(self, parent, title, key):
        body = self._section(parent, title)
        items = self.config["arena"][key]
        listbox = tk.Listbox(body, height=6, bg=COLORS["entry"],
                             fg=COLORS["text"], relief=tk.FLAT,
                             exportselection=False)
        listbox.pack(fill=tk.X)
        for index, item in enumerate(items):
            listbox.insert(tk.END, f"{index + 1}: x={item['x']:.1f} "
                                   f"z={item['z']:.1f} h={item['height']:.1f}")
        selected_kind, selected_index = self.selected_obstacle
        if selected_kind == key and items:
            listbox.selection_set(min(selected_index, len(items) - 1))

        def on_select(_event):
            selection = listbox.curselection()
            if selection:
                self.selected_obstacle = (key, selection[0])
                self.refresh_inspector()
                self.draw_preview()

        listbox.bind("<<ListboxSelect>>", on_select)
        button_row = ttk.Frame(body, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)

        def add_item():
            items.append({"x": 0.0, "z": 10.0, "halfWidth": 1.3,
                          "halfDepth": 1.3,
                          "height": 8.0 if key == "pillars" else 1.2})
            self.selected_obstacle = (key, len(items) - 1)
            self.mark_dirty()
            self.push_history()
            self.refresh_inspector()
            self.draw_preview()

        def delete_item():
            selection = listbox.curselection()
            if not selection:
                return
            del items[selection[0]]
            self.selected_obstacle = (key, 0)
            self.mark_dirty()
            self.push_history()
            self.refresh_inspector()
            self.draw_preview()

        ttk.Button(button_row, text="追加", command=add_item).pack(side=tk.LEFT)
        ttk.Button(button_row, text="削除", command=delete_item).pack(
            side=tk.LEFT, padx=2)
        if items:
            index = min(self.selected_obstacle[1]
                        if self.selected_obstacle[0] == key else 0,
                        len(items) - 1)
            base = ("arena", key, index)
            self._number_row(body, "X", (*base, "x"), -34, 34, 0.1)
            self._number_row(body, "Z", (*base, "z"), -34, 34, 0.1)
            self._number_row(body, "半幅", (*base, "halfWidth"), 0.05, 10, 0.05)
            self._number_row(body, "半奥行", (*base, "halfDepth"), 0.05, 10, 0.05)
            self._number_row(body, "高さ", (*base, "height"), 0.05, 30, 0.1)

    def _inspector_arena(self, parent):
        tutorial_stage = self._section(parent, "チュートリアル専用ステージ")
        self._note(tutorial_stage,
                   "チュートリアルは本編アリーナではなく、平坦で"
                   "密度の低い専用の練習場で行います。中央レーンと"
                   "的の輪だけを床に描き、柱・遮蔽物・スロープは"
                   "置きません。有効／無効の変更は次にチュートリアルを"
                   "始めたとき、広さの変更は実行中の境界にも"
                   "反映されます。変更は自動保存されます。")
        self._checkbox_row(tutorial_stage, "専用の練習場を使う",
                           ("arena", "tutorialStageEnabled"))
        self._number_row(tutorial_stage,
                         "練習場の広さ（境界までの半分・m）",
                         ("arena", "tutorialStageHalfSize"), 20, 30, 0.5)
        layout = self._section(parent, "固定レイアウト")
        self._note(layout, "中央基壇・反応炉、東の整備通路、西の搬入ドック、"
                           "北の炉門、南の搬入口、配管橋とスロープは"
                           "ゲーム側の固定レイアウトです。Sceneには模式図で"
                           "表示されます。ここで変えられるのは柱・遮蔽物・"
                           "色・霧です（スポーン地点はSpawnPoints）。")
        self._obstacle_editor(parent, "柱（Pillars）", "pillars")
        self._obstacle_editor(parent, "遮蔽物（Covers）", "covers")
        colors = self._section(parent, "色と霧")
        self._color_row(colors, "床の色", ("arena", "floorColor"))
        self._color_row(colors, "壁の色", ("arena", "wallColor"))
        self._color_row(colors, "端末光（ティール）", ("arena", "neonCyanColor"))
        self._color_row(colors, "非常灯（赤）",
                        ("arena", "neonMagentaColor"))
        self._color_row(colors, "霧の色", ("arena", "fogColor"))
        self._number_row(colors, "霧の開始距離", ("arena", "fogStart"), 0, 300, 1)
        self._number_row(colors, "霧の終了距離", ("arena", "fogEnd"), 1, 600, 1)
        material = self._section(parent, "材質と質感")
        self._checkbox_row(material, "材質テクスチャを使う",
                           ("arena", "texturesEnabled"))
        self._number_row(material, "材質の濃さ",
                         ("arena", "textureStrength"), 0, 1, 0.01)
        self._number_row(material, "濡れた床の反射",
                         ("arena", "wetness"), 0, 1, 0.01)
        self._number_row(material, "凹凸の陰影",
                         ("arena", "materialReliefStrength"), 0, 2, 0.05)
        self._number_row(material, "金属の反射光",
                         ("arena", "materialSpecularStrength"), 0, 2, 0.05)
        self._number_row(material, "材質テクスチャ解像度（256／512／1024）",
                         ("arena", "materialTextureSize"), 256, 1024, 256)
        self._number_row(material, "粗さのむら",
                         ("arena", "roughnessVariationStrength"), 0, 2, 0.05)
        self._note(material, "テクスチャは起動時に生成されます。"
                             "無効にすると頂点色だけの描画へ戻ります。")
        self._note(colors, "配置の変更は保存後、実行中にも反映されます。"
                           "敵の経路探索は再起動時に作り直されます。")

    def _inspector_lights(self, parent):
        ambient = self._section(parent, "環境光")
        self._color_row(ambient, "色", ("lights", "ambientColor"))
        self._number_row(ambient, "強さ", ("lights", "ambientIntensity"),
                         0, 3, 0.05)
        directional = self._section(parent, "方向光")
        self._number_row(directional, "向き（ヨー度）",
                         ("lights", "directionalYawDegrees"), -360, 360, 1)
        self._number_row(directional, "向き（ピッチ度）",
                         ("lights", "directionalPitchDegrees"), -90, 90, 1)
        self._color_row(directional, "色", ("lights", "directionalColor"))
        self._number_row(directional, "強さ",
                         ("lights", "directionalIntensity"), 0, 3, 0.05)
        neon = self._section(parent, "ネオン")
        self._color_row(neon, "ネオン色（全体へ掛ける）",
                        ("lights", "neonColor"))
        self._number_row(neon, "非常灯・端末光の光だまり",
                         ("lights", "emergencyLightIntensity"), 0, 3, 0.05)
        self._number_row(neon, "接地影と壁際の暗がり",
                         ("lights", "contactShadowStrength"), 0, 1, 0.01)
        self._number_row(neon, "焼き込み遮蔽（壁際・隅・足元）",
                         ("lights", "bakedOcclusionStrength"), 0, 2, 0.05)
        shadow = self._section(parent, "影と点光源")
        self._checkbox_row(shadow, "方向光・点光源・影を使う",
                           ("lights", "dynamicLightingEnabled"))
        self._checkbox_row(shadow, "シャドウマップの影",
                           ("lights", "shadowEnabled"))
        self._number_row(shadow, "影の解像度",
                         ("lights", "shadowResolution"), 512, 4096, 512)
        self._number_row(shadow, "影の範囲（m）",
                         ("lights", "shadowAreaSize"), 16, 90, 1)
        self._checkbox_row(shadow, "ソフトシャドウ（PCF）を使う",
                           ("lights", "softShadowEnabled"))
        self._number_row(shadow, "影の柔らかさ（半径・テクセル）",
                         ("lights", "softShadowRadiusTexels"), 0, 4, 0.1)
        self._number_row(shadow, "PCFサンプル数（4／9／16／25）",
                         ("lights", "softShadowSampleCount"), 4, 25, 1)
        self._number_row(shadow, "ソフトシャドウの濃さ",
                         ("lights", "softShadowDarkness"), 0, 0.9, 0.01)
        self._number_row(shadow, "影の縞・浮き補正（テクセル）",
                         ("lights", "softShadowBiasTexels"), 0, 4, 0.1)
        ttk.Button(shadow, text="ソフトシャドウ用シェーダーをコンパイル",
                   command=self.compile_soft_shadow_shaders).pack(
                       anchor=tk.W, pady=3)
        self._note(shadow, "ソフトシャドウの数値は自動保存され、"
                           "実行中のゲームへ約0.5秒で反映されます。"
                           "半径0は硬い影です。サンプル数が多いほど"
                           "滑らかですが重くなり、シェーダー品質で"
                           "上限が付きます。コンパイル済みシェーダーが"
                           "無い間は従来シャドウマップで描き、"
                           "コンパイル後はゲームの再起動で"
                           "ソフトシャドウになります。チェックを外すと"
                           "従来シャドウマップへ戻ります。深度"
                           "テクスチャは解像度設定が4096でも2048まで"
                           "です。縞が出る場合は補正を上げ、影が浮く"
                           "場合は下げてください。")
        self._number_row(shadow, "点光源の強さ",
                         ("lights", "pointLightIntensity"), 0, 3, 0.05)
        self._number_row(shadow, "点光源の有効距離（m）",
                         ("lights", "pointLightRange"), 4, 80, 1)
        self._number_row(shadow, "全体の明るさ",
                         ("lights", "brightness"), 0.2, 3, 0.05)
        self._number_row(shadow, "影の濃さ",
                         ("lights", "shadowStrength"), 0, 1, 0.01)
        self._number_row(shadow, "影の中の最小明るさ",
                         ("lights", "shadowFloor"), 0, 1, 0.01)
        self._note(shadow, "影の中でもテクスチャの質感が残るよう、"
                           "環境光の下限を決めます。0に近づくほど影が"
                           "真っ黒に近づきます。")
        self._number_row(shadow, "モデル輪郭光の強さ",
                         ("lights", "modelRimLightStrength"), 0, 1.5, 0.05)
        self._checkbox_row(shadow, "テクスチャ補間を滑らかにする",
                           ("lights", "textureFilterEnabled"))
        reflection = self._section(parent, "反射")
        self._checkbox_row(reflection, "床と金属の反射を使う",
                           ("lights", "reflectionEnabled"))
        self._number_row(reflection, "床の反射の強さ",
                         ("lights", "reflectionStrength"), 0, 1.5, 0.05)
        self._number_row(reflection, "金属・銃の反射の強さ",
                         ("lights", "reflectionMetalStrength"),
                         0, 1.5, 0.05)
        self._number_row(reflection, "反射の粗さ（ぼけ）",
                         ("lights", "reflectionRoughness"), 0, 1, 0.05)
        self._number_row(reflection, "反射の解像度倍率",
                         ("lights", "reflectionResolutionScale"),
                         0.25, 1, 0.05)
        ttk.Button(reflection, text="反射用シェーダーをコンパイル",
                   command=self.compile_reflection_shaders).pack(
                       anchor=tk.W, pady=3)
        self._note(reflection, "床は鏡像カメラで描いた反射テクスチャ"
                               "を投影して映す平面反射、金属面と銃は"
                               "法線と視線の反射方向で読む環境反射"
                               "です。数値は自動保存され、実行中の"
                               "ゲームへ約0.5秒で反映されます。床の"
                               "強さは Arena の「濡れた床の反射」と"
                               "掛け合います。粗さを上げるほどぼけ、"
                               "解像度倍率を下げるほど軽くなります"
                               "（シェーダー品質でも上限が付きます）。"
                               "コンパイル済みシェーダーが無い間は"
                               "従来表示で描き、コンパイル後はゲーム"
                               "の再起動で反射になります。チェックを"
                               "外すと従来表示へ戻ります。")
        volumetric = self._section(parent, "霧と光の滲み")
        self._checkbox_row(volumetric, "霧と光の滲みを使う",
                           ("lights", "volumetricEnabled"))
        self._number_row(volumetric, "霧の濃さ（消散係数）",
                         ("lights", "volumetricDensity"), 0, 0.06, 0.002)
        self._number_row(volumetric, "光の筋・滲みの強さ",
                         ("lights", "volumetricScatteringStrength"),
                         0, 2, 0.05)
        self._number_row(volumetric, "霧色の環境散乱",
                         ("lights", "volumetricAmbientStrength"),
                         0, 2, 0.05)
        self._number_row(volumetric, "前方散乱の寄り",
                         ("lights", "volumetricAnisotropy"),
                         -0.8, 0.8, 0.05)
        self._number_row(volumetric, "霧が薄くなる高さ（m）",
                         ("lights", "volumetricHeightScale"), 1, 40, 0.5)
        self._number_row(volumetric, "積分する最大距離（m）",
                         ("lights", "volumetricMaxDistance"), 20, 250, 5)
        self._number_row(volumetric, "レイマーチ段数",
                         ("lights", "volumetricStepCount"), 8, 64, 1)
        self._number_row(volumetric, "積分バッファの解像度倍率",
                         ("lights", "volumetricResolutionScale"),
                         0.25, 1, 0.05)
        ttk.Button(volumetric,
                   text="霧と光の滲み用シェーダーをコンパイル",
                   command=self.compile_volumetric_shaders).pack(
                       anchor=tk.W, pady=3)
        self._note(volumetric, "視線方向へレイマーチして霧の中の"
                               "散乱を積分し、指数霧の透過率と"
                               "合わせて合成します。方向光の光の筋は"
                               "ソフトシャドウの深度で遮蔽を判定"
                               "するため、ソフトシャドウが使える"
                               "ときに最もはっきり出ます。非常灯・"
                               "端末・反応炉・警告灯の滲みは点光源"
                               "5つ全てから計算しますが、点光源には"
                               "影マップが無いため壁の向こうへも"
                               "少し滲みます。数値は自動保存され、"
                               "実行中のゲームへ約0.5秒で反映"
                               "されます。段数と解像度倍率を下げる"
                               "ほど軽くなり、シェーダー品質でも"
                               "上限が付きます。コンパイル済み"
                               "シェーダーが無い間は従来の距離霧で"
                               "描き、コンパイル後はゲームの再起動で"
                               "霧と光の滲みになります。チェックを"
                               "外すと従来の距離霧へ戻ります。")
        shader_lighting = self._section(parent, "シェーダーライティング")
        self._checkbox_row(shader_lighting,
                           "ピクセル単位のライティングを使う",
                           ("lights", "shaderLightingEnabled"))
        self._number_row(shader_lighting, "空と地面の環境光",
                         ("lights", "hemisphereLightStrength"), 0, 2, 0.05)
        self._number_row(shader_lighting, "環境反射の強さ",
                         ("lights", "environmentReflectionStrength"),
                         0, 2, 0.05)
        self._number_row(shader_lighting, "金属感（反射へ素材色を混ぜる）",
                         ("lights", "materialMetalness"), 0, 1, 0.05)
        self._number_row(shader_lighting, "鏡面反射の強さ",
                         ("lights", "materialSpecularStrength"), 0, 2, 0.05)
        self._number_row(shader_lighting, "材質の粗さ（低いほど鋭い光）",
                         ("lights", "materialRoughness"), 0, 1, 0.05)
        self._note(shader_lighting,
                   "自動保存され、実行中のゲームへ約0.5秒で反映されます。"
                   "重い場合はこのチェックを外すか、シェーダー品質を"
                   "軽量にしてください。")
        toon = self._section(parent, "トゥーンレンダリング")
        self._checkbox_row(toon, "プレイヤーと敵をトゥーン表示にする",
                           ("lights", "toonEnabled"))
        self._number_row(toon, "明暗の段階数（2で一番平たい）",
                         ("lights", "toonSteps"), 2, 5, 1)
        self._number_row(toon, "トゥーンの強さ（0で従来表示）",
                         ("lights", "toonStrength"), 0, 1, 0.05)
        self._number_row(toon, "輪郭線の太さ（0でなし）",
                         ("lights", "toonOutlineWidth"), 0, 3, 0.1)
        self._color_row(toon, "輪郭線の色", ("lights", "toonOutlineColor"))
        self._checkbox_row(toon,
                           "段階シェーディング用シェーダーを使う",
                           ("lights", "toonShaderEnabled"))
        self._number_row(toon, "影側の明るさ（素材色に対する割合）",
                         ("lights", "toonShadeBrightness"), 0.05, 1, 0.05)
        self._number_row(toon, "明るさの上限（白飛び防止）",
                         ("lights", "toonMaxBrightness"), 0.5, 1.2, 0.02)
        self._number_row(toon, "明暗の境目の柔らかさ",
                         ("lights", "toonShadowSoftness"), 0, 0.5, 0.01)
        self._number_row(toon, "髪のハイライト帯の強さ",
                         ("lights", "hairHighlightStrength"), 0, 1.5, 0.05)
        self._number_row(toon, "布の柔らかさ",
                         ("lights", "clothSoftness"), 0, 1, 0.05)
        self._number_row(toon, "目の発光（0でなし）",
                         ("lights", "eyeGlowStrength"), 0, 1.5, 0.05)
        self._number_row(toon, "肌の暖かさ（頬の色寄せ）",
                         ("lights", "skinWarmth"), 0, 1, 0.05)
        self._note(toon, "目・肌はマテリアル名（eye / skin / face 等）で"
                         "見分けます。目の描き込みや頬の赤みの形は"
                         "モデル側テクスチャで決まります。")
        ttk.Button(toon, text="段階シェーディング用シェーダーをコンパイル",
                   command=self.compile_toon_shaders).pack(
                       anchor=tk.W, pady=3)
        self._note(toon, "自動保存され、実行中のゲームへ約0.5秒で"
                         "反映されます。輪郭線の太さは0で消え、"
                         "3で太くなります。服が白く飛ぶ場合は"
                         "明るさの上限を下げてください。チェックを"
                         "外すと従来表示へ戻ります。ステージの見た目は"
                         "変わりません。コンパイル済みシェーダーが"
                         "無い間は近似表示で、コンパイル後はゲームの"
                         "再起動で段階シェーディングになります。")
        self._note(shadow, "明るさと影の濃さは自動保存され、実行中の"
                           "ゲームへ約0.5秒で反映されます。")
        self._note(shadow, "重い場合は影の解像度を下げるか、影を切って"
                           "ください。点光源は非常灯・端末・反応炉のうち"
                           "プレイヤーに近い2つが有効になります。")

    def _inspector_spawn(self, parent):
        body = self._section(parent, "SpawnPoints")
        points = self.config["spawnPoints"]
        listbox = tk.Listbox(body, height=8, bg=COLORS["entry"],
                             fg=COLORS["text"], relief=tk.FLAT,
                             exportselection=False)
        listbox.pack(fill=tk.X)
        for index, point in enumerate(points):
            listbox.insert(tk.END, f"{index + 1}: x={point['x']:.1f} "
                                   f"z={point['z']:.1f}")
        if points:
            listbox.selection_set(min(self.selected_spawn_index,
                                      len(points) - 1))

        def on_select(_event):
            selection = listbox.curselection()
            if selection:
                self.selected_spawn_index = selection[0]
                self.refresh_inspector()
                self.draw_preview()

        listbox.bind("<<ListboxSelect>>", on_select)
        button_row = ttk.Frame(body, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)

        def add_point():
            points.append(_vec(0.0, 0.0, 20.0))
            self.selected_spawn_index = len(points) - 1
            self.mark_dirty()
            self.push_history()
            self.refresh_inspector()
            self.draw_preview()

        def delete_point():
            if len(points) <= 1:
                self.log("出現地点は最低1つ必要です。", "warning")
                return
            del points[min(self.selected_spawn_index, len(points) - 1)]
            self.selected_spawn_index = 0
            self.mark_dirty()
            self.push_history()
            self.refresh_inspector()
            self.draw_preview()

        ttk.Button(button_row, text="追加", command=add_point).pack(side=tk.LEFT)
        ttk.Button(button_row, text="削除", command=delete_point).pack(
            side=tk.LEFT, padx=2)
        if points:
            index = min(self.selected_spawn_index, len(points) - 1)
            self._vector_rows(body, "位置", ("spawnPoints", index),
                              -34, 34, 0.1)
        self._note(body, "ウェーブ開始時にプレイヤーから遠い順に使われます。"
                         "変更は次のウェーブ／再起動で反映されます。")

    def _inspector_waves(self, parent):
        body = self._section(parent, "Waves")
        waves = self.config["waves"]
        listbox = tk.Listbox(body, height=6, bg=COLORS["entry"],
                             fg=COLORS["text"], relief=tk.FLAT,
                             exportselection=False)
        listbox.pack(fill=tk.X)
        for index, wave in enumerate(waves):
            listbox.insert(tk.END, f"Wave {index + 1}: 近接{wave['meleeCount']} "
                                   f"射撃{wave['shooterCount']} "
                                   f"大型{wave['heavyCount']} "
                                   f"盾{wave.get('shieldCount', 0)} "
                                   f"ボス{wave.get('bossCount', 0)}")
        if waves:
            listbox.selection_set(min(self.selected_wave_index,
                                      len(waves) - 1))

        def on_select(_event):
            selection = listbox.curselection()
            if selection:
                self.selected_wave_index = selection[0]
                self.refresh_inspector()

        listbox.bind("<<ListboxSelect>>", on_select)
        button_row = ttk.Frame(body, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)

        def add_wave():
            waves.append({"meleeCount": 3, "shooterCount": 1, "heavyCount": 0,
                          "shieldCount": 0, "bossCount": 0})
            self.selected_wave_index = len(waves) - 1
            self.mark_dirty()
            self.push_history()
            self.refresh_inspector()

        def delete_wave():
            if len(waves) <= 1:
                self.log("ウェーブは最低1つ必要です。", "warning")
                return
            del waves[min(self.selected_wave_index, len(waves) - 1)]
            self.selected_wave_index = 0
            self.mark_dirty()
            self.push_history()
            self.refresh_inspector()

        ttk.Button(button_row, text="追加", command=add_wave).pack(side=tk.LEFT)
        ttk.Button(button_row, text="削除", command=delete_wave).pack(
            side=tk.LEFT, padx=2)
        if waves:
            index = min(self.selected_wave_index, len(waves) - 1)
            for key, label, maximum in (("meleeCount", "近接型の数", 30),
                                        ("shooterCount", "射撃型の数", 30),
                                        ("heavyCount", "大型の数", 30),
                                        ("shieldCount", "盾持ちの数", 10),
                                        ("bossCount", "ボスの数", 1)):
                self._number_row(body, label, ("waves", index, key),
                                 0, maximum, 1)
        self._note(body, "変更は再起動またはプレビュー再読み込みで反映されます。")

    def _audio_rows(self, parent, label, path):
        body = self._section(parent, f"AudioSource: {label}")
        if len(path) >= 2 and path[1] == "bgm":
            self._note(body, "BGMはループ再生されます。短い効果音ファイル"
                             "を入れると定期的に鳴り続けるため、"
                             "効果音は下のSE欄へ入れてください。")
        self._path_row(body, "音声ファイル（空欄で合成音）", (*path, "path"),
                       [("音声", "*.wav *.mp3 *.ogg"),
                        ("すべてのファイル", "*.*")],
                       import_dir=Path("assets") / "audio",
                       attach_label=label,
                       import_stem="_".join(path),
                       auto_save=True)
        self._number_row(body, "音量", (*path, "volume"), 0, 2, 0.05)
        ttk.Button(body, text="試聴",
                   command=lambda path=path: self.audition_audio(path)).pack(
                       anchor=tk.W, pady=2)

    def _inspector_audio(self, parent):
        note = self._section(parent, "Audio")
        self._note(note, "空欄ならコード合成音を使います。ファイルが無い・"
                         "読めない場合も合成音へ戻ります。音量は実行中に反映、"
                         "パス変更は再起動／プレビュー再読み込みで反映されます。")
        self.waveform_canvas = tk.Canvas(
            note, bg="#211a17", height=70, highlightthickness=0)
        self.waveform_canvas.pack(fill=tk.X, pady=2)
        self._draw_waveform()
        self._audio_rows(parent, "BGM（タイトル）", ("audio", "bgm", "title"))
        self._audio_rows(parent, "BGM（戦闘）", ("audio", "bgm", "battle"))
        self._number_row(parent, "スロー時のBGMローパス",
                         ("audio", "slowLowPassStrength"), 0, 2, 0.05)
        self._checkbox_row(parent, "予兆音をBGMビートへ同期（152BPM）",
                           ("audio", "omenTempoSyncEnabled"))
        for key, label in AUDIO_EFFECT_KEYS:
            self._audio_rows(parent, label, ("audio", "effects", key))


    def _inspector_voice(self, parent):
        note = self._section(parent, "Voice / ボイス・字幕")
        self._note(note, "英語ボイスと日本語字幕の設定です。オン／オフ・"
                         "音量・字幕の大きさ／位置／表示時間は実行中に"
                         "反映されます。音声ファイルの差し替えは再起動／"
                         "プレビュー再読み込みで反映されます。既定の音声は"
                         "初回起動で assets/Audio/voice/ へ書き出されます。")
        body = self._section(parent, "全体")
        self._checkbox_row(body, "ボイスを有効にする", ("voice", "enabled"))
        self._checkbox_row(body, "字幕を表示する",
                           ("voice", "subtitlesEnabled"))
        self._number_row(body, "ボイス音量", ("voice", "volume"), 0, 2, 0.05)
        self._number_row(body, "字幕の大きさ",
                         ("voice", "subtitleScale"), 0.3, 3, 0.05)
        self._number_row(body, "字幕の位置（上下ずれ）",
                         ("voice", "subtitleOffsetY"), -360, 360, 1)
        self._number_row(body, "字幕の表示時間倍率",
                         ("voice", "subtitleSecondsScale"), 0.2, 3, 0.05)
        self._number_row(body, "ボイス開始の最小間隔（秒）",
                         ("voice", "minIntervalSeconds"), 0, 5, 0.05)
        self._checkbox_row(body, "敵ボイスを位置音声にする",
                           ("voice", "positionalEnabled"))
        self._number_row(body, "左右パンの効き",
                         ("voice", "panStrength"), 0, 2, 0.05)
        self._number_row(body, "距離減衰の強さ",
                         ("voice", "distanceAttenuation"), 0, 3, 0.05)
        self._number_row(body, "敵ボイス全体の最小間隔（秒）",
                         ("voice", "enemyIntervalSeconds"), 0, 10, 0.1)
        self._number_row(body, "同時に鳴らすボイス数",
                         ("voice", "maxSimultaneousVoices"), 1, 2, 1)
        self._number_row(body, "後回しボイスの保持時間（秒）",
                         ("voice", "pendingSeconds"), 0, 5, 0.1)
        for key, label in VOICE_LINE_KEYS:
            line_body = self._section(parent, f"Voice: {label}")
            self._checkbox_row(line_body, "この状況で鳴らす",
                               ("voice", "lines", key, "enabled"))
            self._path_row(line_body, "音声ファイル",
                           ("voice", "lines", key, "path"),
                           [("音声", "*.wav *.mp3 *.ogg"),
                            ("すべてのファイル", "*.*")],
                           import_dir=Path("assets") / "Audio" / "voice",
                           attach_label=label,
                           import_stem=f"voice_{key}",
                           auto_save=True)
            self._number_row(line_body, "音量",
                             ("voice", "lines", key, "volume"), 0, 2, 0.05)
            ttk.Button(
                line_body, text="試聴",
                command=lambda key=key: self.audition_audio(
                    ("voice", "lines", key))).pack(anchor=tk.W, pady=2)

    def _inspector_effects(self, parent):
        note = self._section(parent, "Effects")
        self._note(note, "Effekseerの .efk / .efkefc を指定します。空欄なら"
                         "コード描画エフェクトを使います。スケール・位置・"
                         "回転・速度は実行中に反映、パス変更は再起動／"
                         "プレビュー再読み込みで反映されます。")
        for key, label in EFFECT_KEYS:
            body = self._section(parent, f"Effect: {label}")
            base = ("effects", key)
            self._path_row(body, "エフェクトファイル", (*base, "path"),
                           [("Effekseer", "*.efk *.efkefc"),
                            ("すべてのファイル", "*.*")])
            self._number_row(body, "スケール", (*base, "scale"), 0.01, 20, 0.05)
            self._vector_rows(body, "位置オフセット（X右 Y上 Z前）",
                              (*base, "offset"), -10, 10, 0.05)
            self._vector_rows(body, "回転オフセット（度）",
                              (*base, "rotationDegrees"), -360, 360, 1)
            self._number_row(body, "再生速度", (*base, "speed"), 0.05, 5, 0.05)


    def _font_family_row(self, parent, label, path):
        ttk.Label(parent, text=label).pack(anchor=tk.W, pady=(4, 0))
        variable = tk.StringVar(value=self.get_value(path))
        combo = ttk.Combobox(parent, textvariable=variable,
                             values=FONT_CANDIDATES)
        combo.pack(fill=tk.X)
        combo.bind("<<ComboboxSelected>>",
                   lambda _e: self.set_value(path, variable.get().strip()))
        combo.bind("<FocusOut>",
                   lambda _e: self.set_value(path, variable.get().strip()))
        self._note(parent, "空欄は既定フォントです。存在しない名前は"
                           "ゲーム側で既定へ戻ります。")

    def _choice_row(self, parent, label, path, choices):
        row = ttk.Frame(parent, style="Panel.TFrame")
        row.pack(fill=tk.X, pady=1)
        ttk.Label(row, text=label, width=24).pack(side=tk.LEFT)
        combo = ttk.Combobox(row, values=list(choices.values()),
                             state="readonly", width=22)
        current = str(self.get_value(path))
        combo.set(choices.get(current, next(iter(choices.values()))))
        combo.pack(side=tk.LEFT, padx=4)

        def on_selected(_event, combo=combo, path=path, choices=choices):
            selected = combo.get()
            for key, text in choices.items():
                if text == selected:
                    self.set_value(path, key)
                    break

        combo.bind("<<ComboboxSelected>>", on_selected)
        return combo

    def _text_row(self, parent, label, path):
        row = ttk.Frame(parent, style="Panel.TFrame")
        row.pack(fill=tk.X, pady=1)
        ttk.Label(row, text=label, width=24).pack(side=tk.LEFT)
        variable = tk.StringVar(value=str(self.get_value(path)))
        entry = ttk.Entry(row, textvariable=variable)
        entry.pack(side=tk.LEFT, fill=tk.X, expand=True, padx=4)

        def commit(_event=None):
            if variable.get() != str(self.get_value(path)):
                self.set_value(path, variable.get())

        entry.bind("<Return>", commit)
        entry.bind("<FocusOut>", commit)
        return variable

    def _checkbox_row(self, parent, label, path):
        variable = tk.BooleanVar(value=bool(self.get_value(path)))
        ttk.Checkbutton(
            parent, text=label, variable=variable,
            command=lambda: self.set_value(
                path, bool(variable.get()))).pack(anchor=tk.W, pady=1)
        return variable

    def _inspector_title(self, parent):
        note = self._section(parent, "Title")
        self._note(note, "数値は保存すると実行中のゲームへ反映されます。"
                         "ロゴ画像の差し替えは再起動で反映されます。"
                         "Scene欄にタイトル画面の簡易プレビューが出ます。"
                         "タイトル／メニュー／ロードのSEはAudioで"
                         "差し替えと試聴ができます。")
        display = self._section(parent, "表示構成")
        self._checkbox_row(display, "旧タイトル表示へ戻す",
                           ("title", "useClassicTitle"))
        self._note(display, "既定は展示向けの新構成（左前景のプレイヤー、"
                            "青緑の差し色、枠の少ないメニュー）です。"
                            "チェックすると従来の見た目へ戻ります。"
                            "実行中のタイトルへそのまま反映されます。")
        self._number_row(display, "差し色の光の強さ",
                         ("title", "accentLightStrength"), 0, 2, 0.05)
        self._checkbox_row(display, "ロゴ下のサブタイトルを表示",
                           ("title", "showSubtitle"))
        self._text_row(display, "サブタイトルの文言",
                       ("title", "subtitleText"))
        self._note(display, "チェックを外すか文言を空欄にすると、"
                            "ロゴ下のサブタイトルは表示されません。"
                            "文言は入力欄から離れるかEnterで保存され、"
                            "実行中のタイトルへそのまま反映されます。")
        logo = self._section(parent, "ロゴ")
        self._path_row(logo, "ロゴ画像（空欄で埋め込みロゴ）",
                       ("title", "logoPath"),
                       [("画像", "*.png *.jpg *.jpeg *.bmp"),
                        ("すべてのファイル", "*.*")],
                       import_dir=Path("assets") / "ui",
                       attach_label="タイトルロゴ",
                       import_stem="title_logo_custom",
                       auto_save=True)
        self._note(logo, "空欄、または指定ファイルが読めない場合は、"
                         "ゲーム本体に埋め込んだロゴを表示します。")
        self._number_row(logo, "位置オフセットX", ("title", "logoOffsetX"),
                         -640, 640, 1)
        self._number_row(logo, "位置オフセットY", ("title", "logoOffsetY"),
                         -360, 360, 1)
        self._number_row(logo, "大きさ", ("title", "logoScale"), 0.1, 4, 0.05)
        self._number_row(logo, "透明度", ("title", "logoOpacity"), 0, 1, 0.05)
        intro = self._section(parent, "起動アニメーション／カメラ／粒子")
        self._checkbox_row(intro, "起動ロゴアニメーションを表示",
                           ("title", "bootLogoEnabled"))
        self._number_row(intro, "起動ロゴの長さ（秒）",
                         ("title", "bootLogoSeconds"), 0.5, 6, 0.1)
        self._note(intro, "起動直後にコインの光が個人ロゴをなぞる演出を"
                          "流し、その裏でロードを進めます。表示した場合は"
                          "タイトル側の導入アニメーションは省略されます。"
                          "変更は次回起動から反映されます。")
        self._number_row(intro, "タイトル導入アニメーション時間（秒）",
                         ("title", "introSeconds"), 0.1, 30, 0.1)
        self._checkbox_row(intro, "タイトル導入アニメーションをスキップできる",
                           ("title", "introSkippable"))
        self._number_row(intro, "カメラ周回速度（rad/秒）",
                         ("title", "cameraOrbitSpeed"), -2, 2, 0.005)
        self._number_row(intro, "カメラ距離倍率",
                         ("title", "cameraDistanceScale"), 0.2, 4, 0.05)
        self._number_row(intro, "カメラ高さ倍率",
                         ("title", "cameraHeightScale"), 0, 4, 0.05)
        self._number_row(intro, "粒子数", ("title", "particleCount"),
                         0, 160, 1)
        menu = self._section(parent, "メニュー／モード選択")
        self._number_row(menu, "メニュー位置オフセットX",
                         ("title", "menuOffsetX"), -640, 640, 1)
        self._number_row(menu, "メニュー位置オフセットY",
                         ("title", "menuOffsetY"), -360, 360, 1)
        self._number_row(menu, "メニュー文字大きさ",
                         ("title", "menuTextScale"), 0.3, 3, 0.05)
        self._path_row(menu, "選択表示画像（空欄で標準の帯）",
                       ("title", "selectionImagePath"),
                       [("画像", "*.png *.jpg *.jpeg *.bmp"),
                        ("すべてのファイル", "*.*")],
                       import_dir=Path("assets") / "ui",
                       attach_label="タイトル選択表示",
                       import_stem="title_selection_custom",
                       auto_save=True)
        self._note(menu, "選択中の項目の背後に表示する画像です。"
                         "空欄、または指定ファイルが読めない場合は、"
                         "標準の斜めの帯を表示します。"
                         "付け替えは実行中のタイトルへ反映されます。")
        self._color_row(menu, "メニュー文字色", ("title", "menuColor"))
        self._color_row(menu, "選択中文字色",
                        ("title", "menuSelectedColor"))
        self._number_row(menu, "モード選択の遷移時間（秒）",
                         ("title", "transitionSeconds"), 0.05, 5, 0.05)
        rush = self._section(parent, "ラッシュモード")
        self._number_row(rush, "ウェーブ数", ("title", "rushWaveCount"),
                         1, 20, 1)
        self._number_row(rush, "敵倍率", ("title", "rushEnemyScale"),
                         0.1, 5, 0.05)
        self._number_row(rush, "制限時間（秒）",
                         ("title", "rushTimeLimitSeconds"), 10, 3600, 10)
        self._number_row(rush, "スコア倍率", ("title", "rushScoreScale"),
                         0, 20, 0.1)
        # タイトル系SEはAudioとここ、どちらからでも差し替えられる。
        # 同じ設定キーへ書くため、片方で設定すれば両方に反映される。
        for key in ("titleIntroShoot", "titleIntroReflect",
                    "titleLogoLand", "menuMove", "menuConfirm",
                    "menuCancel", "modeSelect"):
            label = dict(AUDIO_EFFECT_KEYS)[key]
            self._audio_rows(parent, label, ("audio", "effects", key))

    def _inspector_loading(self, parent):
        note = self._section(parent, "Loading")
        self._note(note, "数値は保存すると実行中のゲームへ反映されます。"
                         "Scene欄にロード画面の簡易プレビューが出ます。"
                         "ロード開始／完了／戦闘開始のSEはAudioで"
                         "差し替えと試聴ができます。")
        bar = self._section(parent, "進捗バー")
        self._number_row(bar, "位置オフセットX",
                         ("loading", "progressOffsetX"), -640, 640, 1)
        self._number_row(bar, "位置オフセットY",
                         ("loading", "progressOffsetY"), -360, 360, 1)
        self._number_row(bar, "幅倍率", ("loading", "progressWidthScale"),
                         0.1, 3, 0.05)
        self._number_row(bar, "高さ倍率",
                         ("loading", "progressHeightScale"), 0.1, 5, 0.05)
        self._color_row(bar, "進捗バーの色", ("loading", "progressColor"))
        self._checkbox_row(bar, "Tipsを表示する", ("loading", "showTips"))
        timing = self._section(parent, "ロード時間／タイムアウト")
        self._number_row(timing, "最低表示時間（秒）",
                         ("loading", "minimumSeconds"), 0, 30, 0.1)
        self._number_row(timing, "停滞タイムアウト（秒）",
                         ("loading", "stallTimeoutSeconds"), 0.5, 60, 0.5)
        self._number_row(timing, "項目タイムアウト（秒）",
                         ("loading", "itemTimeoutSeconds"), 0.5, 120, 0.5)
        self._number_row(timing, "全体タイムアウト（秒）",
                         ("loading", "absoluteTimeoutSeconds"), 1, 180, 1)
        self._note(timing, "進まない項目は同期読み込みへ切り替えて"
                           "先へ進みます。無限に待つことはありません。")
        for key in ("loadingStart", "loadingComplete", "battleStart"):
            label = dict(AUDIO_EFFECT_KEYS)[key]
            self._audio_rows(parent, label, ("audio", "effects", key))

    def attach_key_icon(self, icon_id, label):
        """キー表示へ画像を付ける。assets/ui/key_icons へ取り込む。"""
        try:
            chosen = filedialog.askopenfilename(
                parent=self.root, title=f"{label} の画像を選ぶ",
                filetypes=[("画像", "*.png *.jpg *.jpeg *.bmp *.tga "
                            "*.dds *.gif"), ("すべてのファイル", "*.*")])
            if not chosen:
                return
            source = Path(chosen)
            if not source.is_file():
                self.log(f"キー表示画像の取り込み失敗: 見つかりません: "
                         f"{chosen}", "error")
                messagebox.showerror("キー表示画像",
                                     f"見つかりません:\n{chosen}")
                return
            import_folder = (self.repository_root / "assets" / "ui" /
                             "key_icons")
            import_folder.mkdir(parents=True, exist_ok=True)
            safe_stem = re.sub(r"[^A-Za-z0-9_-]+", "_",
                               source.stem).strip("_") or icon_id
            imported = import_folder / f"{icon_id}_{safe_stem}" \
                f"{source.suffix.lower()}"
            if source.resolve() != imported.resolve():
                shutil.copy2(source, imported)
            relative = self.to_relative_path(imported)
            self.config.setdefault("ui", {}).setdefault(
                "keyIcons", {})[icon_id] = relative
            self.mark_dirty()
            self.push_history()
            if self.save_config(create_backup=False):
                self.log(f"キー表示画像を付けて保存しました: {label} = "
                         f"{relative}。実行中のゲームへ反映されます"
                         "（同じパスの中身だけ差し替えた場合は"
                         "再起動してください）。", "ok")
            else:
                self.log("キー表示画像を付けましたが、保存に失敗"
                         "しました。", "warning")
            self.refresh_inspector()
        except Exception as error:  # noqa: BLE001 - 無言失敗を防ぐ
            self.log(f"キー表示画像の取り込み失敗: {error}", "error")
            messagebox.showerror("キー表示画像",
                                 f"付けられませんでした。\n{error}")

    def clear_key_icon(self, icon_id, label):
        """キー表示画像の設定を外す（取り込んだ画像自体は残す）。"""
        self.config.setdefault("ui", {}).setdefault(
            "keyIcons", {})[icon_id] = ""
        self.mark_dirty()
        self.push_history()
        self.save_config(create_backup=False)
        self.log(f"キー表示画像を外しました: {label}。"
                 "文字表示へ戻ります。", "ok")
        self.refresh_inspector()

    def _inspector_key_icons(self, parent):
        body = self._section(parent, "キー表示／ボタン画像")
        self._note(body, "タイトル／オプション／CONTROLS／確認ダイアログ／"
                         "リザルトのキー記号ヒントへ、キーやボタンごとに"
                         "画像を付けられます。初期状態では同梱の"
                         "キー表示画像が設定されています。外すと従来の"
                         "キーキャップ風の文字表示になります。選んだ画像は"
                         "assets/ui/key_icons へ取り込み、相対パスで"
                         "保存します。変更は自動保存され、実行中の"
                         "ゲームへ反映されます。")
        self._number_row(body, "画像の高さ倍率",
                         ("ui", "keyIconHeightScale"), 0.3, 3.0, 0.05)
        icons = self.config.get("ui", {}).get("keyIcons") or {}
        for icon_id, label in KEY_ICON_KEYS:
            row = ttk.Frame(body, style="Panel.TFrame")
            row.pack(fill=tk.X, pady=1)
            ttk.Label(row, text=label, width=22).pack(side=tk.LEFT)
            current = str(icons.get(icon_id) or "")
            ttk.Label(row, text=current if current else "（文字表示）").pack(
                side=tk.LEFT, fill=tk.X, expand=True)
            ttk.Button(
                row, text="画像を付ける",
                command=lambda icon_id=icon_id, label=label:
                    self.attach_key_icon(icon_id, label)).pack(side=tk.LEFT)
            ttk.Button(
                row, text="外す",
                command=lambda icon_id=icon_id, label=label:
                    self.clear_key_icon(icon_id, label)).pack(
                        side=tk.LEFT, padx=2)


    def attach_result_image(self, image_id, label):
        """リザルト画像を付ける。assets/ui/result へ取り込む。"""
        try:
            chosen = filedialog.askopenfilename(
                parent=self.root, title=f"{label} の画像を選ぶ",
                filetypes=[("画像", "*.png *.jpg *.jpeg *.bmp *.tga "
                            "*.dds *.gif"), ("すべてのファイル", "*.*")])
            if not chosen:
                return
            source = Path(chosen)
            if not source.is_file():
                self.log(f"リザルト画像の取り込み失敗: 見つかりません: "
                         f"{chosen}", "error")
                messagebox.showerror("リザルト画像",
                                     f"見つかりません:\n{chosen}")
                return
            import_folder = (self.repository_root / "assets" / "ui" /
                             "result")
            import_folder.mkdir(parents=True, exist_ok=True)
            safe_stem = re.sub(r"[^A-Za-z0-9_-]+", "_",
                               source.stem).strip("_") or image_id
            imported = import_folder / f"{image_id}_{safe_stem}" \
                f"{source.suffix.lower()}"
            if source.resolve() != imported.resolve():
                shutil.copy2(source, imported)
            relative = self.to_relative_path(imported)
            self.config.setdefault("ui", {}).setdefault(
                "resultImages", {})[image_id] = relative
            self.mark_dirty()
            self.push_history()
            if self.save_config(create_backup=False):
                self.log(f"リザルト画像を付けて保存しました: {label} = "
                         f"{relative}。次回リザルト表示から反映されます"
                         "（同じパスの中身だけ差し替えた場合は"
                         "再起動してください）。", "ok")
            else:
                self.log("リザルト画像を付けましたが、保存に失敗"
                         "しました。", "warning")
            self.refresh_inspector()
        except Exception as error:  # noqa: BLE001 - 無言失敗を防ぐ
            self.log(f"リザルト画像の取り込み失敗: {error}", "error")
            messagebox.showerror("リザルト画像",
                                 f"付けられませんでした。\n{error}")

    def clear_result_image(self, image_id, label):
        """リザルト画像の設定を外す（取り込んだ画像自体は残す）。"""
        self.config.setdefault("ui", {}).setdefault(
            "resultImages", {})[image_id] = ""
        self.mark_dirty()
        self.push_history()
        self.save_config(create_backup=False)
        self.log(f"リザルト画像を外しました: {label}。"
                 "プレースホルダ表示へ戻ります。", "ok")
        self.refresh_inspector()

    def _result_image_preview(self, parent, image_id, current):
        """枠の縦横比で切り取り位置が見える小さなプレビューを描く。

        プレイヤーは320x104、敵は118x56の枠を使う。TkのPhotoImageで
        読める形式（PNG等）だけ画像を出し、読めない形式は枠だけ示す。
        拡大率は整数倍率の制約で近似になるため、位置の目安として使う。
        """
        frame_width, frame_height = ((320, 104) if image_id == "player"
                                     else (236, 112))
        preview_width = 320
        preview_height = max(40, round(preview_width * frame_height /
                                       frame_width))
        canvas = tk.Canvas(parent, width=preview_width,
                           height=preview_height, bg="#211a17",
                           highlightthickness=1,
                           highlightbackground="#5a4636")
        canvas.pack(side=tk.LEFT, padx=4, pady=2)
        framing = (self.config.get("ui", {}).get("resultImageFraming")
                   or {}).get(image_id) or {}
        self._draw_result_image_preview(
            canvas, preview_width, preview_height, current,
            float(framing.get("offsetX", 0.0)),
            float(framing.get("offsetY", -0.7)),
            float(framing.get("scale", 1.0)))
        return canvas

    def _draw_result_image_preview(self, canvas, preview_width,
                                   preview_height, current, offset_x,
                                   offset_y, zoom):
        canvas.delete("all")
        offset_x = max(-1.0, min(1.0, offset_x))
        offset_y = max(-1.0, min(1.0, offset_y))
        zoom = max(0.25, min(4.0, zoom))
        image = None
        if current:
            try:
                image = tk.PhotoImage(
                    file=str(self.repository_root / current))
            except tk.TclError:
                image = None
        if image is None:
            canvas.create_text(
                preview_width // 2, preview_height // 2,
                text="プレビューなし" if current else "（プレースホルダ）",
                fill="#a89880")
            return
        # 枠を覆う倍率へ整数倍率で近づけ、中心位置でずらす。
        cover = max(preview_width / image.width(),
                    preview_height / image.height()) * zoom
        if cover >= 1.0:
            image = image.zoom(max(1, round(cover)),
                               max(1, round(cover)))
        else:
            factor = max(1, round(1.0 / cover))
            image = image.subsample(factor, factor)
        center_x = (0.5 + 0.5 * offset_x) * image.width()
        center_y = (0.5 + 0.5 * offset_y) * image.height()
        draw_x = preview_width / 2 - center_x
        draw_y = preview_height / 2 - center_y
        draw_x = min(0.0, max(preview_width - image.width(), draw_x)) \
            if image.width() >= preview_width else \
            (preview_width - image.width()) / 2
        draw_y = min(0.0, max(preview_height - image.height(), draw_y)) \
            if image.height() >= preview_height else \
            (preview_height - image.height()) / 2
        canvas.create_image(draw_x, draw_y, anchor=tk.NW, image=image)
        # PhotoImageが消えないようCanvasへ保持させる。
        canvas._result_image = image

    def _inspector_result_images(self, parent):
        body = self._section(parent, "リザルト画面の画像")
        self._note(body, "リザルト画面の左にプレイヤー画像、右に敵の"
                         "種類ごとの画像を表示します。未設定の欄は"
                         "プレースホルダ表示になります。選んだ画像は"
                         "assets/ui/result へ取り込み、相対パスで"
                         "保存します。変更は自動保存されます。")
        self._note(body, "表示位置は切り取る中心で、上下は-1が上端、"
                         "0が中央、1が下端です。既定は顔や上半身が"
                         "写るよう上寄せ（-0.7）です。拡大率は1で"
                         "枠いっぱい、大きくすると寄り、小さくすると"
                         "全体が入ります。")
        images = self.config.get("ui", {}).get("resultImages") or {}
        for image_id, label in RESULT_IMAGE_KEYS:
            row = ttk.Frame(body, style="Panel.TFrame")
            row.pack(fill=tk.X, pady=1)
            ttk.Label(row, text=label, width=22).pack(side=tk.LEFT)
            current = str(images.get(image_id) or "")
            ttk.Label(row, text=current if current
                      else "（プレースホルダ）").pack(
                side=tk.LEFT, fill=tk.X, expand=True)
            ttk.Button(
                row, text="画像を付ける",
                command=lambda image_id=image_id, label=label:
                    self.attach_result_image(image_id, label)).pack(
                        side=tk.LEFT)
            ttk.Button(
                row, text="外す",
                command=lambda image_id=image_id, label=label:
                    self.clear_result_image(image_id, label)).pack(
                        side=tk.LEFT, padx=2)
            preview_row = ttk.Frame(body, style="Panel.TFrame")
            preview_row.pack(fill=tk.X, pady=1)
            canvas = self._result_image_preview(
                preview_row, image_id, current)
            sliders = ttk.Frame(preview_row, style="Panel.TFrame")
            sliders.pack(side=tk.LEFT, fill=tk.X, expand=True)
            base = ("ui", "resultImageFraming", image_id)
            offset_x_var = self._number_row(
                sliders, "左右の位置", base + ("offsetX",),
                -1.0, 1.0, 0.05)
            offset_y_var = self._number_row(
                sliders, "上下の位置", base + ("offsetY",),
                -1.0, 1.0, 0.05)
            scale_var = self._number_row(
                sliders, "拡大率", base + ("scale",), 0.25, 4.0, 0.05)

            def update_preview(*_args, canvas=canvas, current=current,
                               preview_width=320,
                               preview_height=canvas.winfo_reqheight()):
                self._draw_result_image_preview(
                    canvas, preview_width, preview_height, current,
                    offset_x_var.get(), offset_y_var.get(),
                    scale_var.get())

            for variable in (offset_x_var, offset_y_var, scale_var):
                variable.trace_add("write", update_preview)

    def _inspector_ui(self, parent):
        body = self._section(parent, "UI全体")
        self._number_row(body, "フォントサイズ倍率", ("ui", "fontScale"),
                         0.3, 3.0, 0.05)
        self._number_row(body, "パネル切り欠き", ("ui", "panelCornerCut"),
                         0, 4, 0.05)
        self._number_row(body, "パネル縁取りの強さ",
                         ("ui", "panelEdgeStrength"), 0, 4, 0.05)
        self._number_row(body, "ビネットの強さ",
                         ("ui", "vignetteStrength"), 0, 4, 0.05)
        self._number_row(body, "低HP時の縁の強さ",
                         ("ui", "lowHitPointEdgeStrength"), 0, 4, 0.05)
        tutorial = self._section(parent, "チュートリアル表示")
        self._note(tutorial, "ステップが切り替わった直後だけ大きな案内を"
                             "出し、設定した秒数が過ぎると画面隅の小さな"
                             "表示と進行ドットへ引っ込みます。変更は自動"
                             "保存され、実行中のゲームへ反映されます。")
        self._number_row(tutorial, "大きな案内を出す秒数",
                         ("ui", "tutorialGuideSeconds"), 0.5, 10, 0.1)
        self._number_row(tutorial, "案内の大きさ倍率",
                         ("ui", "tutorialGuideScale"), 0.5, 2, 0.05)
        coin_count = self._section(parent, "コイン投げ枚数表示")
        self._note(coin_count, "コインを連打している間、選択中の枚数を"
                               "画面下端の細い帯に小さく表示します。変更は"
                               "自動保存され、実行中のゲームへ反映されます。")
        self._checkbox_row(coin_count, "連打中の枚数を表示する",
                           ("ui", "showCoinThrowCount"))
        self._number_row(coin_count, "枚数表示の大きさ倍率",
                         ("ui", "coinThrowCountScale"), 0.5, 1.5, 0.05)
        occluded = self._section(parent, "障害物に隠れたときの表示")
        self._note(occluded, "敵やプレイヤーがカメラから見て障害物に"
                             "隠れているとき、壁越しにシルエットで位置を"
                             "示します。隠れていないときとWIPEOUT中は"
                             "出ません。変更は自動保存され、実行中の"
                             "ゲームへ反映されます。")
        self._checkbox_row(occluded, "隠れたときシルエットを表示する",
                           ("ui", "showOccludedOutline"))
        self._number_row(occluded, "表示の強さ",
                         ("ui", "occludedOutlineStrength"), 0, 2, 0.05)
        self._color_row(occluded, "敵の色",
                        ("ui", "occludedEnemyColor"))
        self._color_row(occluded, "プレイヤーの色",
                        ("ui", "occludedPlayerColor"))
        button_row = ttk.Frame(body, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)
        ttk.Button(button_row, text="UIプリセット保存",
                   command=self.save_ui_preset).pack(side=tk.LEFT)
        ttk.Button(button_row, text="UIプリセット読込",
                   command=self.load_ui_preset).pack(side=tk.LEFT, padx=2)

        font = self._section(parent, "フォント")
        self._font_family_row(font, "全体のフォント", ("ui", "fontFamily"))
        self._path_row(font, "フォントファイル（.ttf / .otf）",
                       ("ui", "fontFilePath"),
                       [("フォント", "*.ttf *.otf"),
                        ("すべてのファイル", "*.*")])
        ttk.Button(font, text="フォントを取り込む",
                   command=self.import_font).pack(anchor=tk.W, pady=2)
        ttk.Label(font, text="フォントファイル内のファミリー名").pack(anchor=tk.W)
        family_variable = tk.StringVar(
            value=self.config["ui"]["fontFileFamily"])
        family_entry = ttk.Entry(font, textvariable=family_variable)
        family_entry.pack(fill=tk.X)
        family_entry.bind(
            "<FocusOut>",
            lambda _e: self.set_value(("ui", "fontFileFamily"),
                                      family_variable.get().strip()))
        self._note(font, "フォントファイルは assets/fonts/ へ取り込んで"
                         "読み込みます。読み込み失敗時は既定フォントへ"
                         "戻ります。配布する場合はフォントのライセンスを"
                         "確認してください。")
        ttk.Label(font, text="フォントプレビュー").pack(anchor=tk.W, pady=(6, 0))
        for candidate in FONT_CANDIDATES[1:]:
            preview = tk.Label(
                font, text=f"{candidate}: THROALL`IN 0123 あいうえお",
                bg=COLORS["panel"], fg=COLORS["text"], anchor=tk.W)
            try:
                preview.configure(font=(candidate, 12, "bold"))
            except tk.TclError:
                pass
            preview.pack(fill=tk.X)

        for key, label in (("headingFont", "見出し"), ("hudFont", "HUD"),
                           ("numbersFont", "数字"),
                           ("captionFont", "説明文")):
            group = self._section(parent, f"フォントグループ: {label}")
            base = ("ui", key)
            self._font_family_row(group, "フォント", (*base, "fontFamily"))
            self._number_row(group, "サイズ倍率", (*base, "sizeScale"),
                             0.3, 3, 0.05)
            self._number_row(group, "太さ倍率", (*base, "thicknessScale"),
                             0.1, 4, 0.05)
            self._number_row(group, "縁取りの太さ", (*base, "outlineWidth"),
                             0, 8, 0.25)
            self._color_row(group, "縁取りの色", (*base, "outlineColor"))
            shadow = tk.BooleanVar(value=bool(self.get_value((*base, "hasShadow"))))
            ttk.Checkbutton(
                group, text="影を付ける", variable=shadow,
                command=lambda base=base, shadow=shadow: self.set_value(
                    (*base, "hasShadow"), bool(shadow.get()))).pack(anchor=tk.W)

        elements = self._section(parent, "UI要素")
        listbox = tk.Listbox(elements, height=8, bg=COLORS["entry"],
                             fg=COLORS["text"], relief=tk.FLAT,
                             exportselection=False)
        listbox.pack(fill=tk.X)
        for index, (key, label, _rect, _accent) in enumerate(UI_ELEMENT_KEYS):
            listbox.insert(tk.END, label)
            if key == self.selected_ui_element:
                listbox.selection_set(index)

        def on_select(_event):
            selection = listbox.curselection()
            if selection:
                self.selected_ui_element = UI_ELEMENT_KEYS[selection[0]][0]
                self.refresh_inspector()
                self.draw_preview()

        listbox.bind("<<ListboxSelect>>", on_select)
        self._note(elements, "Scene欄のUIレイアウト模式図で、枠をドラッグして"
                             "位置を動かせます。")
        key = self.selected_ui_element
        base = ("ui", "elements", key)
        visible = tk.BooleanVar(value=bool(self.get_value((*base, "visible"))))
        ttk.Checkbutton(
            elements, text="表示する", variable=visible,
            command=lambda: self.set_value((*base, "visible"),
                                           bool(visible.get()))).pack(anchor=tk.W)
        self._number_row(elements, "位置オフセットX", (*base, "offsetX"),
                         -640, 640, 1)
        self._number_row(elements, "位置オフセットY", (*base, "offsetY"),
                         -360, 360, 1)
        self._number_row(elements, "大きさ", (*base, "scale"), 0.1, 4, 0.05)
        self._number_row(elements, "透明度", (*base, "opacity"), 0, 1, 0.05)
        self._color_row(elements, "基調色", (*base, "baseColor"))
        self._color_row(elements, "アクセント色", (*base, "accentColor"))
        self._font_family_row(elements, "要素のフォント",
                              (*base, "fontFamily"))
        self._number_row(elements, "フォントサイズ倍率",
                         (*base, "fontSizeScale"), 0.3, 3, 0.05)

    def import_font(self):
        chosen = filedialog.askopenfilename(
            title="フォントを取り込む",
            filetypes=[("フォント", "*.ttf *.otf"),
                       ("すべてのファイル", "*.*")])
        if not chosen:
            return
        source = Path(chosen)
        destination_dir = self.repository_root / "assets" / "fonts"
        try:
            destination_dir.mkdir(parents=True, exist_ok=True)
            destination = destination_dir / source.name
            if source.resolve() != destination.resolve():
                shutil.copy2(source, destination)
        except OSError as error:
            self.log(f"フォントを取り込めません: {error}", "error")
            return
        self.set_value(("ui", "fontFilePath"),
                       self.to_relative_path(destination), record_history=False)
        self.push_history()
        self.refresh_inspector()
        self.log(f"フォントを取り込みました: "
                 f"{self.to_relative_path(destination)}", "ok")
        self.log("フォントファイル内のファミリー名を入力してください。"
                 "分からない場合はフォントビューアで確認できます。",
                 "warning")

    def save_ui_preset(self):
        preset_dir = self.repository_root / "config" / "presets"
        preset_dir.mkdir(parents=True, exist_ok=True)
        chosen = filedialog.asksaveasfilename(
            title="UIプリセットを保存", initialdir=str(preset_dir),
            defaultextension=".json", filetypes=[("JSON", "*.json")])
        if not chosen:
            return
        try:
            Path(chosen).write_text(
                json.dumps({"ui": self.config["ui"]}, ensure_ascii=False,
                           indent=2) + "\n",
                encoding="utf-8")
            self.log(f"UIプリセットを保存しました: {chosen}", "ok")
        except OSError as error:
            self.log(f"UIプリセットを保存できません: {error}", "error")

    def load_ui_preset(self):
        preset_dir = self.repository_root / "config" / "presets"
        chosen = filedialog.askopenfilename(
            title="UIプリセットを読み込む",
            initialdir=str(preset_dir) if preset_dir.is_dir()
            else str(self.repository_root),
            filetypes=[("JSON", "*.json"), ("すべてのファイル", "*.*")])
        if not chosen:
            return
        try:
            loaded = json.loads(Path(chosen).read_text(encoding="utf-8-sig"))
        except (OSError, ValueError) as error:
            self.log(f"UIプリセットを読めません: {error}", "error")
            return
        ui_value = loaded.get("ui", loaded) if isinstance(loaded, dict) else {}
        self.config["ui"] = merge_defaults(ui_value, _ui_defaults())
        self.mark_dirty()
        self.push_history()
        self.refresh_inspector()
        self.draw_preview()
        self.log(f"UIプリセットを読み込みました: {chosen}", "ok")


    # ------------------------------------------------------------------
    # アセット管理
    # ------------------------------------------------------------------
    def _asset_files(self):
        roots = [self.repository_root / "assets",
                 self.repository_root / "shaders",
                 self.repository_root / "config"]
        files = []
        for root in roots:
            if root.is_dir():
                for path in sorted(root.rglob("*")):
                    if path.is_file() and "backups" not in path.parts:
                        files.append(path)
        return files

    def _inspector_assets(self, parent):
        body = self._section(parent, "Assets")
        self._note(body, "モデル／アニメーション／テクスチャ／音声／"
                         "Effekseer／シェーダー／フォントの一覧です。"
                         "設定から参照されていないファイルには未使用の"
                         "警告を付けます。")
        files = self._asset_files()
        config_text = json.dumps(self.config, ensure_ascii=False)
        listbox = tk.Listbox(body, height=18, bg=COLORS["entry"],
                             fg=COLORS["text"], relief=tk.FLAT,
                             exportselection=False)
        listbox.pack(fill=tk.BOTH, expand=True)
        self._asset_list_files = files
        for index, path in enumerate(files):
            relative = self.to_relative_path(path)
            is_used = relative in config_text or path.name in config_text
            listbox.insert(tk.END, relative + ("" if is_used else "  ⚠未使用"))
            if not is_used:
                listbox.itemconfig(index, foreground=COLORS["warning"])
        if not files:
            listbox.insert(tk.END, "（アセットが見つかりません）")

        def selected_file():
            selection = listbox.curselection()
            if selection and selection[0] < len(self._asset_list_files):
                return self._asset_list_files[selection[0]]
            return None

        button_row = ttk.Frame(body, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)

        def import_asset():
            chosen = filedialog.askopenfilename(
                title="アセットを取り込む",
                filetypes=[("アセット",
                            "*.mv1 *.fbx *.vrm *.png *.jpg *.wav *.mp3 *.ogg "
                            "*.efk *.efkefc *.hlsl *.ttf *.otf"),
                           ("すべてのファイル", "*.*")])
            if not chosen:
                return
            source = Path(chosen)
            suffix = source.suffix.lower()
            if suffix in (".wav", ".mp3", ".ogg"):
                folder = self.repository_root / "assets" / "audio"
            elif suffix in (".efk", ".efkefc"):
                folder = self.repository_root / "assets" / "vfx"
            elif suffix in (".ttf", ".otf"):
                folder = self.repository_root / "assets" / "fonts"
            elif suffix == ".hlsl":
                folder = self.repository_root / "shaders"
            else:
                folder = self.repository_root / "assets" / "models"
            try:
                folder.mkdir(parents=True, exist_ok=True)
                destination = folder / source.name
                if source.resolve() != destination.resolve():
                    shutil.copy2(source, destination)
                self.log(f"取り込みました: {self.to_relative_path(destination)}",
                         "ok")
            except OSError as error:
                self.log(f"取り込めません: {error}", "error")
            self.refresh_inspector()

        def rename_asset():
            path = selected_file()
            if path is None:
                return
            dialog = tk.Toplevel(self.root)
            dialog.title("名前変更")
            dialog.configure(bg=COLORS["panel"])
            variable = tk.StringVar(value=path.name)
            ttk.Entry(dialog, textvariable=variable, width=40).pack(
                padx=8, pady=8)

            def apply_rename():
                new_path = path.with_name(variable.get().strip())
                try:
                    path.rename(new_path)
                    self.log(f"名前変更: {path.name} → {new_path.name}", "ok")
                    self.log("設定が旧パスを参照している場合は、"
                             "Inspectorで選び直してください。", "warning")
                except OSError as error:
                    self.log(f"名前変更できません: {error}", "error")
                dialog.destroy()
                self.refresh_inspector()

            ttk.Button(dialog, text="変更", command=apply_rename).pack(pady=4)

        def delete_asset():
            path = selected_file()
            if path is None:
                return
            if not messagebox.askyesno(
                    "削除", f"{self.to_relative_path(path)} を削除しますか？"):
                return
            try:
                path.unlink()
                self.log(f"削除しました: {self.to_relative_path(path)}", "ok")
            except OSError as error:
                self.log(f"削除できません: {error}", "error")
            self.refresh_inspector()

        ttk.Button(button_row, text="インポート",
                   command=import_asset).pack(side=tk.LEFT)
        ttk.Button(button_row, text="名前変更",
                   command=rename_asset).pack(side=tk.LEFT, padx=2)
        ttk.Button(button_row, text="削除",
                   command=delete_asset).pack(side=tk.LEFT)
        ttk.Button(button_row, text="フォルダを開く",
                   command=lambda: self.open_folder(
                       selected_file().parent if selected_file()
                       else self.repository_root / "assets")).pack(
                           side=tk.LEFT, padx=2)
        ttk.Button(button_row, text="再読み込み",
                   command=self.refresh_inspector).pack(side=tk.LEFT)

    # ------------------------------------------------------------------
    # ビルド／パッケージ化
    # ------------------------------------------------------------------
    def find_msbuild(self):
        configured = self.editor_settings.get("msbuildPath", "")
        if configured and Path(configured).exists():
            return Path(configured)
        candidates = []
        for year in ("2022", "2019"):
            for edition in ("Community", "Professional", "Enterprise",
                            "BuildTools"):
                base = Path("C:/Program Files/Microsoft Visual Studio") / \
                    year / edition / "MSBuild" / "Current" / "Bin"
                candidates.append(base / "MSBuild.exe")
                candidates.append(base / "amd64" / "MSBuild.exe")
        for candidate in candidates:
            if candidate.exists():
                return candidate
        found = shutil.which("MSBuild.exe") or shutil.which("msbuild")
        return Path(found) if found else None

    def _inspector_build(self, parent):
        body = self._section(parent, "Build")
        ttk.Label(body, text="構成").pack(anchor=tk.W)
        configuration = tk.StringVar(
            value=self.editor_settings.get("buildConfiguration", "Release"))
        ttk.Combobox(body, textvariable=configuration,
                     values=["Debug", "Release"], state="readonly").pack(fill=tk.X)
        ttk.Label(body, text="プラットフォーム").pack(anchor=tk.W)
        platform = tk.StringVar(
            value=self.editor_settings.get("buildPlatform", "x64"))
        ttk.Combobox(body, textvariable=platform,
                     values=["x64", "Win32"], state="readonly").pack(fill=tk.X)
        msbuild = self.find_msbuild()
        ttk.Label(body, text="MSBuild: " + (str(msbuild) if msbuild
                                            else "見つかりません")).pack(
                                                anchor=tk.W, pady=2)
        launch_after = tk.BooleanVar(value=True)
        ttk.Checkbutton(body, text="成功したらゲームを起動する",
                        variable=launch_after).pack(anchor=tk.W)
        button_row = ttk.Frame(body, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)
        ttk.Button(
            button_row, text="ビルド",
            command=lambda: self.run_build(configuration.get(),
                                           platform.get(),
                                           launch_after.get())).pack(side=tk.LEFT)
        ttk.Button(button_row, text="MSBuildを指定",
                   command=self.choose_msbuild).pack(side=tk.LEFT, padx=2)
        self._note(body, "ビルドログはConsoleへ出ます。エラー行は赤く"
                         "表示されます。")

        package = self._section(parent, "パッケージ化")
        self._note(package, "Releaseビルドと必要なアセット・設定を "
                            "dist/THROALLIN/ へ集めます。中間ファイルは"
                            "含めません。")
        ttk.Button(package, text="dist/へパッケージ化",
                   command=self.package_distribution).pack(anchor=tk.W)

    def choose_msbuild(self):
        chosen = filedialog.askopenfilename(
            title="MSBuild.exe を選ぶ",
            filetypes=[("実行ファイル", "*.exe"),
                       ("すべてのファイル", "*.*")])
        if chosen:
            self.editor_settings["msbuildPath"] = chosen
            self.save_editor_settings()
            self.refresh_inspector()
            self.log(f"MSBuildを指定しました: {chosen}", "ok")

    def run_build(self, configuration, platform, launch_after):
        self.editor_settings["buildConfiguration"] = configuration
        self.editor_settings["buildPlatform"] = platform
        self.save_editor_settings()
        msbuild = self.find_msbuild()
        if msbuild is None:
            self.log("MSBuildが見つかりません。Visual Studioを"
                     "インストールするか、MSBuild.exeを指定してください。",
                     "error")
            return
        if self._is_game_running() or \
                self.model_generation_worker_running:
            self.log("ゲーム／生成プロセスが動いている間はビルド"
                     "できません（実行ファイルがロックされます）。"
                     "停止してからビルドしてください。", "warning")
            return
        solution = self.repository_root / "Game.sln"
        command = [str(msbuild), str(solution),
                   f"/p:Configuration={configuration}",
                   f"/p:Platform={platform}", "/m", "/v:minimal"]
        self.log(f"ビルド開始: {configuration} | {platform}")

        def worker():
            try:
                process = subprocess.Popen(
                    command, cwd=str(self.repository_root),
                    stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                    text=True, encoding="utf-8", errors="replace")
                error_count = 0
                for line in process.stdout:
                    text = line.rstrip()
                    if not text:
                        continue
                    level = "info"
                    if "error" in text.lower() or "エラー" in text:
                        level = "error"
                        error_count += 1
                    elif "warning" in text.lower() or "警告" in text:
                        level = "warning"
                    self._post_to_ui(self.log, text, level)
                process.wait()
                if process.returncode == 0:
                    self._post_to_ui(self.log, "ビルド成功", "ok")
                    self._post_to_ui(self._on_build_succeeded)
                    if launch_after:
                        self._post_to_ui(self.launch_game)
                else:
                    self.root.after(
                        0, self.log,
                        f"ビルド失敗（エラー{error_count}件）。"
                        "赤い行のファイルと行番号を確認してください。",
                        "error")
            except OSError as error:
                self._post_to_ui(self.log, f"ビルドを実行できません: {error}",
                                "error")

        threading.Thread(target=worker, daemon=True).start()

    def _on_build_succeeded(self):
        # 新しい実行ファイルになったので、生成の失敗記録と歯止めを解く。
        self.model_generation_blocked_reason = ""
        self.model_generation_blocked_executable = ""
        self.model_generation_failed_kinds.clear()
        self.model_preview_failed.clear()
        self.model_mesh_failed.clear()
        self._exe_stale_warned_key = None
        self._update_executable_status()
        self.log("実行ファイルが新しくなりました。実モデル生成を"
                 "再試行できます。", "ok")

    def package_distribution(self):
        executable = None
        for candidate in (
                self.repository_root / "x64" / "Release" / "ThroallIn.exe",
                self.repository_root / "Release" / "ThroallIn.exe",
                self.repository_root / "ThroallIn.exe"):
            if candidate.exists():
                executable = candidate
                break
        if executable is None:
            self.log("Releaseビルドの実行ファイルが見つかりません。"
                     "先にReleaseでビルドしてください。", "warning")
            return
        destination = self.repository_root / "dist" / "THROALLIN"
        try:
            if destination.exists():
                shutil.rmtree(destination)
            destination.mkdir(parents=True)
            shutil.copy2(executable, destination / executable.name)
            for folder_name in ("config", "assets", "shaders"):
                source = self.repository_root / folder_name
                if source.is_dir():
                    shutil.copytree(
                        source, destination / folder_name,
                        ignore=shutil.ignore_patterns(
                            "backups", "*.obj", "*.pdb", "*.ilk", "*.exp",
                            "*.lib", "__pycache__"))
            readme = self.repository_root / "README.md"
            if readme.exists():
                shutil.copy2(readme, destination / "README.md")
        except OSError as error:
            self.log(f"パッケージ化できません: {error}", "error")
            return
        self.log(f"パッケージ化しました: {destination}", "ok")
        self.open_folder(destination)

    # ------------------------------------------------------------------
    # ライブラリ管理（DxLib / Effekseer）
    # ------------------------------------------------------------------
    def _dxlib_version(self):
        for folder in ("プロジェクトに追加すべきファイル_VC用",
                       "EffekseerForDXLib"):
            header = self.repository_root / folder / "DxLib.h"
            if header.exists():
                try:
                    text = header.read_text(encoding="shift_jis",
                                            errors="ignore")
                except OSError:
                    continue
                match = re.search(r'DXLIB_VERSION_STR_T\s+_T\(\s*"([^"]+)"',
                                  text)
                if match:
                    return match.group(1), header.parent
        return "不明", None

    def _inspector_library(self, parent):
        body = self._section(parent, "Library / DxLib")
        version, folder = self._dxlib_version()
        ttk.Label(body, text=f"現在のDxLibバージョン: {version}").pack(anchor=tk.W)
        ttk.Label(body, text=f"ヘッダー／ライブラリ: {folder or '見つかりません'}",
                  wraplength=340).pack(anchor=tk.W)
        effekseer_folder = self.repository_root / "EffekseerForDXLib"
        ttk.Label(body, text="EffekseerForDXLib: " + (
            str(effekseer_folder) if effekseer_folder.is_dir()
            else "見つかりません"), wraplength=340).pack(anchor=tk.W)
        self.library_status_label = ttk.Label(
            body, text="最新バージョンは未確認です。", wraplength=340)
        self.library_status_label.pack(anchor=tk.W, pady=2)
        ttk.Button(body, text="最新バージョンを確認",
                   command=self.check_dxlib_latest).pack(anchor=tk.W)
        ttk.Label(body, text="更新用アーカイブURL").pack(anchor=tk.W, pady=(6, 0))
        self.dxlib_url_variable = tk.StringVar(
            value=self.editor_settings.get("dxlibArchiveUrl", ""))
        ttk.Entry(body, textvariable=self.dxlib_url_variable).pack(fill=tk.X)
        self._note(body, "公式サイト（dxlib.xsrv.jp）のダウンロードページで"
                         "Visual C++ 用アーカイブのURLを確認して貼って"
                         "ください。更新前に現行フォルダのバックアップを"
                         "作り、確認ダイアログを出します。")
        ttk.Button(body, text="DxLibを更新",
                   command=self.update_dxlib).pack(anchor=tk.W)
        self._note(body, "EffekseerForDXLibは特定のDxLibバージョン向けの"
                         "場合があります。更新後はVisual Studioで"
                         "リビルドし、失敗したらバックアップから"
                         "戻してください。")

    def check_dxlib_latest(self):
        current, _folder = self._dxlib_version()
        self.log("DxLib公式サイトへ接続して最新バージョンを確認します。")

        def worker():
            try:
                request = urllib.request.Request(
                    "https://dxlib.xsrv.jp/",
                    headers={"User-Agent": "THROALLIN-Editor"})
                with urllib.request.urlopen(request, timeout=10) as response:
                    text = response.read().decode("shift_jis",
                                                  errors="ignore")
                versions = re.findall(r"3\.\d+[a-z]?", text)
                latest = versions[0] if versions else None
            except OSError as error:
                message = f"公式サイトへ接続できませんでした: {error}"
                self._post_to_ui(self.log, message, "warning")
                self.root.after(
                    0, lambda: self.library_status_label.configure(
                        text="最新バージョンを確認できませんでした"
                             "（接続不可）。"))
                return
            if latest and latest != current:
                message = (f"新しいDxLib {latest} がある可能性があります"
                           f"（現在 {current}）。")
                level = "warning"
            elif latest:
                message = f"DxLibは最新（{current}）のようです。"
                level = "ok"
            else:
                message = "公式サイトからバージョンを読み取れませんでした。"
                level = "warning"
            self._post_to_ui(self.log, message, level)
            self.root.after(
                0, lambda: self.library_status_label.configure(text=message))

        threading.Thread(target=worker, daemon=True).start()

    def update_dxlib(self):
        url = self.dxlib_url_variable.get().strip()
        if not url:
            self.log("更新用アーカイブURLを入力してください。", "warning")
            return
        if not messagebox.askyesno(
                "DxLibを更新",
                "現行フォルダのバックアップを作ってから、"
                "ヘッダー／ライブラリを差し替えます。続けますか？"):
            return
        self.editor_settings["dxlibArchiveUrl"] = url
        self.save_editor_settings()
        script = Path(__file__).resolve().parent / "update_dxlib.py"
        command = [sys.executable, str(script), "--url", url,
                   "--repo", str(self.repository_root), "--yes"]
        self.log("DxLib更新スクリプトを実行します。")

        def worker():
            try:
                process = subprocess.Popen(
                    command, stdout=subprocess.PIPE,
                    stderr=subprocess.STDOUT, text=True,
                    encoding="utf-8", errors="replace")
                for line in process.stdout:
                    if line.strip():
                        self._post_to_ui(self.log, line.rstrip())
                process.wait()
                if process.returncode == 0:
                    self.root.after(
                        0, self.log,
                        "更新完了。Visual Studioでリビルドしてください。",
                        "ok")
                else:
                    self.root.after(
                        0, self.log,
                        "更新に失敗しました。バックアップから戻せます。",
                        "error")
            except OSError as error:
                self._post_to_ui(self.log,
                                f"更新スクリプトを実行できません: {error}",
                                "error")

        threading.Thread(target=worker, daemon=True).start()

    def _apply_postprocess_preset(self, name):
        presets = {
            "subtle": {"strength": 0.7, "bloomStrength": 0.3,
                       "threshold": 0.7, "chromaticStrength": 0.15,
                       "vignette": 0.3, "saturation": 1.05,
                       "contrast": 1.03, "temperature": 0.03,
                       "grainStrength": 0.015, "distortionStrength": 0.2,
                       "eventStrength": 0.7, "quality": 1,
                       "sharpenStrength": 0.2,
                       "splitToneStrength": 0.2},
            "standard": {"strength": 1.0, "bloomStrength": 0.65,
                         "threshold": 0.58, "chromaticStrength": 0.35,
                         "vignette": 0.34, "saturation": 1.05,
                         "contrast": 1.04, "temperature": 0.14,
                         "grainStrength": 0.05, "distortionStrength": 0.35,
                         "eventStrength": 1.0, "quality": 1,
                         "sharpenStrength": 0.35,
                         "splitToneStrength": 0.35},
            "vivid": {"strength": 1.25, "bloomStrength": 0.95,
                      "threshold": 0.5, "chromaticStrength": 0.8,
                      "vignette": 0.65, "saturation": 1.28,
                      "contrast": 1.14, "temperature": 0.1,
                      "grainStrength": 0.06, "distortionStrength": 0.7,
                      "eventStrength": 1.4, "quality": 2,
                      "sharpenStrength": 0.5,
                      "splitToneStrength": 0.55},
        }
        values = presets.get(name)
        if not values:
            return
        for key, value in values.items():
            self.set_value(("shader", key), value, record_history=False)
        self.set_value(("shader", "enabled"), True, record_history=False)
        self.push_history()
        self.refresh_inspector()
        self.log("ポストプロセスのプリセットを適用しました。"
                 "保存すると実行中のゲームへ反映されます。")

    def _inspector_shaders(self, parent):
        body = self._section(parent, "ポストプロセス")
        enabled = tk.BooleanVar(value=bool(self.config["shader"]["enabled"]))
        ttk.Checkbutton(
            body, text="有効にする", variable=enabled,
            command=lambda: self.set_value(("shader", "enabled"),
                                           bool(enabled.get()))).pack(anchor=tk.W)
        self._note(body, "ブルームはシェーダーのコンパイル無しで効きます。"
                         "色収差・色調補正・グレイン・歪みは .pso があれば"
                         "シェーダーで、無ければ近似描画で出ます。"
                         "保存すると実行中のゲームへ反映されます。"
                         "プレビューではFキーでオン／オフ比較ができます。")

        preset_row = ttk.Frame(body, style="Panel.TFrame")
        preset_row.pack(fill=tk.X, pady=2)
        ttk.Label(preset_row, text="プリセット", width=16).pack(side=tk.LEFT)
        for label, preset in (("控えめ", "subtle"), ("標準", "standard"),
                              ("派手", "vivid")):
            ttk.Button(
                preset_row, text=label,
                command=lambda name=preset: self._apply_postprocess_preset(
                    name)).pack(side=tk.LEFT, padx=2)

        self._number_row(body, "全体の強さ", ("shader", "strength"), 0, 2, 0.05)
        self._number_row(body, "品質（0軽量/1標準/2高）",
                         ("shader", "quality"), 0, 2, 1)
        self._number_row(body, "ブルーム解像度倍率",
                         ("shader", "resolutionScale"), 0.125, 1, 0.125)
        auto_quality = tk.BooleanVar(
            value=bool(self.config["shader"]["autoQuality"]))
        ttk.Checkbutton(
            body, text="FPS低下時に自動で軽くする", variable=auto_quality,
            command=lambda: self.set_value(("shader", "autoQuality"),
                                           bool(auto_quality.get()))
            ).pack(anchor=tk.W)

        effects = self._section(parent, "効果")
        for label, key in (("ブルーム", "bloomEnabled"),
                           ("色収差", "chromaticEnabled"),
                           ("ビネット", "vignetteEnabled"),
                           ("色調補正", "gradeEnabled"),
                           ("フィルムグレイン", "grainEnabled"),
                           ("画面歪み", "distortionEnabled")):
            variable = tk.BooleanVar(value=bool(self.config["shader"][key]))
            ttk.Checkbutton(
                effects, text=label, variable=variable,
                command=lambda k=key, v=variable: self.set_value(
                    ("shader", k), bool(v.get()))).pack(anchor=tk.W)
        self._number_row(effects, "ブルームの強さ",
                         ("shader", "bloomStrength"), 0, 2, 0.05)
        self._number_row(effects, "ブルームのしきい値",
                         ("shader", "threshold"), 0, 1, 0.01)
        self._number_row(effects, "色収差の強さ",
                         ("shader", "chromaticStrength"), 0, 4, 0.05)
        self._number_row(effects, "ビネットの強さ",
                         ("shader", "vignette"), 0, 2, 0.05)
        self._number_row(effects, "彩度", ("shader", "saturation"), 0, 2, 0.01)
        self._number_row(effects, "コントラスト",
                         ("shader", "contrast"), 0.5, 2, 0.01)
        self._number_row(effects, "色温度（正で暖色）",
                         ("shader", "temperature"), -1, 1, 0.01)
        self._number_row(effects, "グレインの強さ",
                         ("shader", "grainStrength"), 0, 0.5, 0.005)
        self._number_row(effects, "歪みの強さ",
                         ("shader", "distortionStrength"), 0, 2, 0.05)
        self._number_row(effects, "輪郭の締まり（シャープ）",
                         ("shader", "sharpenStrength"), 0, 2, 0.05)
        self._number_row(effects, "暗部寒色・明部暖色（分割色調）",
                         ("shader", "splitToneStrength"), 0, 2, 0.05)
        self._number_row(effects, "アンチエイリアス（0／2／4／8）",
                         ("shader", "antiAliasingSamples"), 0, 8, 2)
        self._note(effects, "アンチエイリアスは世界描画先の"
                             "マルチサンプルです。変更すると描画先を"
                             "作り直して実行中に反映されます。"
                             "重い場合は2か0へ下げてください。")
        self._color_row(effects, "色補正の色", ("shader", "tintColor"))

        events = self._section(parent, "演出連動")
        self._note(events, "0にするとその演出は出ません。")
        self._number_row(events, "演出全体の倍率",
                         ("shader", "eventStrength"), 0, 2, 0.05)
        self._number_row(events, "ジャスト反射",
                         ("shader", "justEffectStrength"), 0, 2, 0.05)
        self._number_row(events, "スローモーション",
                         ("shader", "slowMotionEffectStrength"), 0, 2, 0.05)
        self._number_row(events, "被弾",
                         ("shader", "damageEffectStrength"), 0, 2, 0.05)
        self._number_row(events, "スタイルランク上昇",
                         ("shader", "styleEffectStrength"), 0, 2, 0.05)
        self._number_row(events, "ロゴ着地・モード決定",
                         ("shader", "titleEffectStrength"), 0, 2, 0.05)
        self._number_row(events, "VFXの量（火花・煙・衝撃波）",
                         ("shader", "vfxAmount"), 0, 2, 0.05)
        self._number_row(events, "VFXの軌跡（火花・跳弾光）",
                         ("shader", "vfxTrailStrength"), 0, 2, 0.05)
        self._number_row(events, "WIPEOUT演出の強さ（0で無効・最後のボスのみ）",
                         ("shader", "wipeoutStrength"), 0, 2, 0.05)
        self._color_row(events, "WIPEOUT文字の色",
                        ("shader", "wipeoutTextColor"))
        self._color_row(events, "WIPEOUT文字の輪郭色",
                        ("shader", "wipeoutOutlineColor"))
        self._number_row(events, "ジャスト時の色反転",
                         ("shader", "justInvertStrength"), 0, 2, 0.05)
        self._checkbox_row(events, "トーンマッピング",
                        ("shader", "toneMappingEnabled"))
        self._number_row(events, "露出",
                         ("shader", "exposure"), 0.25, 3, 0.05)
        self._checkbox_row(events, "被写界深度（構え時）",
                        ("shader", "depthOfFieldEnabled"))
        self._number_row(events, "被写界深度の強さ",
                         ("shader", "depthOfFieldStrength"), 0, 2, 0.05)
        self._checkbox_row(events, "残像（回避時）",
                        ("shader", "motionBlurEnabled"))
        self._number_row(events, "残像の強さ",
                         ("shader", "motionBlurStrength"), 0, 2, 0.05)

        files = self._section(parent, "シェーダーファイル")
        self._path_row(files, "コンパイル済み（.pso）", ("shader", "path"),
                       [("ピクセルシェーダー", "*.pso"),
                        ("すべてのファイル", "*.*")])
        self._path_row(files, "ソース（.hlsl）", ("shader", "sourcePath"),
                       [("HLSL", "*.hlsl"), ("すべてのファイル", "*.*")])
        self._note(files, "DxLibが読み込むのはコンパイル済み .pso です。"
                          ".hlsl はそのままでは読めないため、Windows SDKの "
                          "fxc で .pso へ変換してください。変換しなくても"
                          "近似描画で効果は出ます。")

        editor = self._section(parent, "シェーダーコード")
        self.shader_text = tk.Text(
            editor, height=18, bg=COLORS["entry"], fg=COLORS["text"],
            insertbackground=COLORS["text"], relief=tk.FLAT, wrap=tk.NONE)
        self.shader_text.pack(fill=tk.BOTH, expand=True)
        button_row = ttk.Frame(editor, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)
        ttk.Button(button_row, text="ソース読込",
                   command=self.load_shader_source).pack(side=tk.LEFT)
        ttk.Button(button_row, text="shaders/へ保存",
                   command=self.save_shader_source).pack(side=tk.LEFT, padx=2)
        ttk.Button(button_row, text=".psoへコンパイル",
                   command=self.compile_shader).pack(side=tk.LEFT, padx=2)
        ttk.Button(button_row, text="変換手順をConsoleへ",
                   command=self.log_shader_compile_steps).pack(side=tk.LEFT)
        self.load_shader_source()

    # ------------------------------------------------------------------
    # 実モデルプレビュー画像
    # ------------------------------------------------------------------
    def _model_preview_info(self, kind):
        if kind == "player":
            config = self.config["player"]
            return {
                "path": config["modelPath"],
                "sourcePath": config.get("modelSourcePath", ""),
                "yawOffset": config.get("yawOffsetDegrees", 0.0),
                "pitchOffset": 0.0, "rollOffset": 0.0,
                "animations": config.get("animations", {}),
            }
        if kind == "enemy" or kind.startswith("enemy:"):
            config = self.config["enemy"]
            if kind.startswith("enemy:"):
                type_config = config.get("types", {}).get(
                    kind.split(":", 1)[1], {})
                if type_config.get("modelPath"):
                    animations = dict(config.get("animations", {}))
                    for anim_key, anim in type_config.get(
                            "animations", {}).items():
                        if isinstance(anim, dict) and anim.get("path"):
                            animations[anim_key] = anim
                    return {
                        "path": type_config["modelPath"],
                        "sourcePath": type_config.get(
                            "modelSourcePath", ""),
                        "yawOffset": type_config.get(
                            "yawOffsetDegrees", 0.0),
                        "pitchOffset": type_config.get(
                            "pitchOffsetDegrees", 0.0),
                        "rollOffset": type_config.get(
                            "rollOffsetDegrees", 0.0),
                        "animations": animations,
                    }
            return {
                "path": config["modelPath"],
                "sourcePath": config.get("modelSourcePath", ""),
                "yawOffset": config.get("yawOffsetDegrees", 0.0),
                "pitchOffset": config.get("pitchOffsetDegrees", 0.0),
                "rollOffset": config.get("rollOffsetDegrees", 0.0),
                "animations": config.get("animations", {}),
            }
        config = self.config["gun"]
        return {
            "path": config["modelPath"],
            "sourcePath": config.get("modelSourcePath", ""),
            "yawOffset": config.get("rotationDegrees", {}).get("y", 0.0),
            "pitchOffset": 0.0, "rollOffset": 0.0,
            "animations": {},
        }

    def _model_preview_status_text(self, kind):
        info = self._model_preview_info(kind)
        path = info["path"]
        if not path:
            return "モデル未設定のため仮形状で表示します。"
        if not self.resolve_path(path).exists():
            return f"モデルが見つかりません: {path}"
        if path.lower().endswith(".fbx"):
            return ("FBXを直接読み、静止メッシュとしてSceneへ表示します。"
                    "アニメーション表示にはMV1への変換が必要です。")
        if path.lower().endswith(".vrm"):
            return ("VRM（VRoid）を直接読み、静止メッシュとしてSceneへ"
                    "表示します。ゲームで使うにはBlenderでFBXへ変換し、"
                    "さらにMV1へ変換してください。")
        if self.find_game_executable(prompt=False) is None:
            return ("ゲーム実行ファイルがありません。Visual Studioで一度"
                    "ビルドすると実モデル表示になります。")
        is_stale, _exe, _source = self._executable_freshness()
        if is_stale:
            return ("実行ファイルが古いため、実モデル生成はできません。"
                    "先にゲームを再ビルドしてください。")
        if self.model_generation_blocked_reason:
            return self.model_generation_blocked_reason
        if self._generation_failure_key(kind) in \
                self.model_generation_failed_kinds:
            return ("実モデル生成に失敗しました。Consoleの理由を確認し、"
                    "再ビルド後に「実モデルを生成」を押してください。")
        return ("キャッシュがあれば実モデルを表示します。無い場合は仮形状です。"
                "Inspectorの「実モデルを生成」を押すと裏で生成します。")

    def _log_model_preview_once(self, key, message, level="warning"):
        if key not in self.model_preview_log_keys:
            self.model_preview_log_keys.add(key)
            self.log(message, level)

    def _model_preview_cache_path(self, kind, yaw_degrees, pitch_degrees,
                                  animation_key="", animation_time=0.0):
        info = self._model_preview_info(kind)
        model_path = self.resolve_path(info["path"])
        animation = info["animations"].get(animation_key, {})
        animation_path = animation.get("path", "") if animation_key else ""
        animation_file = self.resolve_path(animation_path) \
            if animation_path else None

        def stamp(path):
            try:
                stat = path.stat()
                return f"{stat.st_mtime_ns}:{stat.st_size}"
            except OSError:
                return "missing"

        key_source = "|".join([
            kind, str(model_path), stamp(model_path),
            str(animation_file) if animation_file else "",
            stamp(animation_file) if animation_file else "",
            f"{yaw_degrees:.0f}", f"{pitch_degrees:.0f}",
            f"{animation_time:.2f}", f"{info['yawOffset']:.1f}",
            f"{info.get('pitchOffset', 0.0):.1f}",
            f"{info.get('rollOffset', 0.0):.1f}",
        ])
        digest = hashlib.sha256(key_source.encode("utf-8")).hexdigest()[:24]
        safe_kind = kind.replace(":", "_")
        return self.model_preview_cache_dir / f"{safe_kind}_{digest}.png"

    def _generation_allowed(self, kind):
        return kind in self.model_generation_enabled

    def _hidden_subprocess_kwargs(self):
        """生成用プロセスでコンソールやウィンドウを出さない指定。"""
        kwargs = {}
        if os.name == "nt":
            startupinfo = subprocess.STARTUPINFO()
            startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startupinfo.wShowWindow = 0  # SW_HIDE
            kwargs["startupinfo"] = startupinfo
            kwargs["creationflags"] = getattr(
                subprocess, "CREATE_NO_WINDOW", 0)
        return kwargs

    # ------------------------------------------------------------------
    # 実モデル生成キュー
    # 生成は明示操作（ボタン、許可後のポーズ変更）でのみキューへ入れ、
    # Scene描画やInspector表示では一切起動しない。同時に走るのは1つだけ。
    # ------------------------------------------------------------------
    def _generation_failure_key(self, kind):
        info = self._model_preview_info(kind)
        model_file = self.resolve_path(info["path"]) if info["path"] \
            else None
        try:
            stat = model_file.stat() if model_file else None
            stamp = f"{stat.st_mtime_ns}:{stat.st_size}" if stat \
                else "missing"
        except OSError:
            stamp = "missing"
        return f"{kind}:{info['path']}:{stamp}"

    def _generation_blocked(self, executable):
        """同じ実行ファイルで生成を繰り返してはいけない状態か。"""
        if not self.model_generation_blocked_reason:
            return False
        # 実行ファイルが差し替わっていれば（再ビルド後）解除する。
        try:
            stat = executable.stat()
            key = f"{executable}:{stat.st_mtime_ns}:{stat.st_size}"
        except OSError:
            key = str(executable)
        if key != self.model_generation_blocked_executable:
            self.model_generation_blocked_reason = ""
            self.model_generation_blocked_executable = ""
            return False
        return True

    def _block_generation(self, executable, reason):
        try:
            stat = executable.stat()
            key = f"{executable}:{stat.st_mtime_ns}:{stat.st_size}"
        except OSError:
            key = str(executable)
        self.model_generation_blocked_reason = reason
        self.model_generation_blocked_executable = key
        self.model_generation_queue.clear()

    def _make_generation_job(self, job_type, kind, animation_key="",
                             animation_time=0.0, yaw_degrees=0.0,
                             pitch_degrees=20.0):
        info = self._model_preview_info(kind)
        animation = info["animations"].get(animation_key, {})
        animation_path = animation.get("path", "") if animation_key else ""
        animation_argument = str(self.resolve_path(animation_path)) \
            if animation_path and \
            self.resolve_path(animation_path).exists() else "-"
        if job_type == "mesh":
            cache_path = self._model_mesh_cache_path(
                kind, animation_key, animation_time)
        else:
            cache_path = self._model_preview_cache_path(
                kind, yaw_degrees, pitch_degrees, animation_key,
                animation_time)
        return {
            "type": job_type, "kind": kind,
            "model_file": self.resolve_path(info["path"]),
            "cache_path": cache_path,
            "animation_argument": animation_argument,
            "animation_time": animation_time,
            "yaw_degrees": yaw_degrees, "pitch_degrees": pitch_degrees,
            "yaw_offset": info["yawOffset"],
            "pitch_offset": info.get("pitchOffset", 0.0),
            "roll_offset": info.get("rollOffset", 0.0),
            "label": ("実モデルメッシュ" if job_type == "mesh"
                      else "実モデルプレビュー画像"),
        }

    def _enqueue_model_generation(self, job, replace_pending=False):
        """生成ジョブをキューへ入れる。重複は積まない。"""
        if job["cache_path"].exists() and \
                job["cache_path"].stat().st_size > 0:
            return False
        if replace_pending:
            # ポーズ変更の連続要求は、未実行分を最新へ置き換える。
            self.model_generation_queue = [
                pending for pending in self.model_generation_queue
                if not (pending["kind"] == job["kind"] and
                        pending["type"] == job["type"])]
        current = self.model_generation_current
        if current is not None and \
                current["cache_path"] == job["cache_path"]:
            return False
        if any(pending["cache_path"] == job["cache_path"]
               for pending in self.model_generation_queue):
            return False
        self.model_generation_queue.append(job)
        self._start_generation_worker()
        return True

    def _start_generation_worker(self):
        if self.model_generation_worker_running:
            return
        self.model_generation_worker_running = True
        self.model_generation_stop_requested = False
        threading.Thread(target=self._generation_worker,
                         daemon=True).start()

    def _generation_worker(self):
        try:
            while self.model_generation_queue and \
                    not self.model_generation_stop_requested:
                job = self.model_generation_queue.pop(0)
                self.model_generation_current = job
                result = self._run_generation_job(job)
                self.model_generation_current = None
                self._post_to_ui(self._on_generation_finished, job, result)
                if result.get("stop_queue"):
                    self.model_generation_queue.clear()
                    break
        finally:
            self.model_generation_current = None
            self.model_generation_process = None
            self.model_generation_worker_running = False

    def _generation_command(self, executable, job):
        if job["type"] == "mesh":
            return [str(executable), "--export-model-mesh",
                    str(job["model_file"]), str(job["cache_path"]),
                    job["animation_argument"],
                    f"{job['animation_time']:.3f}"]
        return [str(executable), "--render-model-preview",
                str(job["model_file"]), str(job["cache_path"]),
                f"{job['yaw_degrees']:.1f}",
                f"{job['pitch_degrees']:.1f}",
                job["animation_argument"],
                f"{job['animation_time']:.3f}",
                f"{job['yaw_offset']:.1f}",
                f"{job.get('pitch_offset', 0.0):.1f}",
                f"{job.get('roll_offset', 0.0):.1f}"]

    @staticmethod
    def _format_command(command):
        return " ".join(
            f'"{part}"' if " " in part else part for part in command)

    def _run_generation_job(self, job):
        """生成プロセスを1つ実行し、結果を辞書で返す。"""
        executable = self.find_game_executable(prompt=False)
        result = {"success": False, "returncode": None, "detail": "",
                  "stop_queue": False, "executable": executable}
        if executable is None:
            result["detail"] = ("ゲーム実行ファイルがありません。"
                                "Visual Studioでビルドしてください。")
            result["stop_queue"] = True
            return result
        if self._generation_blocked(executable):
            result["detail"] = self.model_generation_blocked_reason
            result["stop_queue"] = True
            return result
        cache_path = job["cache_path"]
        log_path = Path(str(cache_path) + ".log")
        try:
            cache_path.parent.mkdir(parents=True, exist_ok=True)
            # 古い出力で成功と誤判定しないよう先に消す。
            cache_path.unlink(missing_ok=True)
            log_path.unlink(missing_ok=True)
        except OSError as error:
            result["detail"] = f"キャッシュフォルダへ書き込めません: {error}"
            return result
        command = self._generation_command(executable, job)
        self._log_from_worker(
            f"{job['label']}生成を開始: {self._format_command(command)}")
        timeout = 30 if job["type"] == "mesh" else 20
        started = time.monotonic()
        try:
            process = subprocess.Popen(
                command, cwd=str(self.repository_root),
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                **self._hidden_subprocess_kwargs())
        except OSError as error:
            result["detail"] = f"生成プロセスを起動できません: {error}"
            return result
        self.model_generation_process = process
        timed_out = False
        while process.poll() is None:
            if self.model_generation_stop_requested:
                self._terminate_process(process)
                break
            if time.monotonic() - started > timeout:
                timed_out = True
                self._terminate_process(process)
                break
            time.sleep(0.05)
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            self._terminate_process(process, force=True)
            process.wait()
        self.model_generation_process = None
        result["returncode"] = process.returncode
        output_size = cache_path.stat().st_size \
            if cache_path.exists() else 0
        result["output_size"] = output_size
        generation_log = ""
        try:
            if log_path.exists():
                generation_log = log_path.read_text(
                    encoding="utf-8", errors="replace").strip()
        except OSError:
            pass
        result["generation_log"] = generation_log
        if self.model_generation_stop_requested:
            result["detail"] = "生成を停止しました。"
            result["stop_queue"] = True
            return result
        if timed_out:
            result["detail"] = (
                f"{timeout}秒で終わらなかったため生成を打ち切りました。"
                "実行ファイルが古く、生成モードを知らずに通常ゲームとして"
                "起動している可能性があります。ゲームを再ビルドして"
                "ください。")
            result["stop_queue"] = True
            self._block_generation(executable, result["detail"])
            return result
        if process.returncode == 0 and output_size > 0:
            result["success"] = True
            return result
        if process.returncode == 0 and output_size == 0:
            # 生成モードを知らない古い実行ファイルは、引数を無視して
            # 通常ゲームとして起動し、Escape等で正常終了する。
            # 次の生成を続けて起動すると再起動し続けて見えるため止める。
            result["detail"] = (
                "生成プロセスは終了しましたが出力がありません。"
                "実行ファイルが古く、生成モードの引数を無視して通常"
                "ゲームとして起動した可能性が高いです。ゲームを"
                "再ビルドしてから、もう一度「実モデルを生成」を"
                "押してください。")
            result["stop_queue"] = True
            self._block_generation(executable, result["detail"])
            return result
        reasons = {
            -1: "DxLibの初期化に失敗しました",
            2: "モデルの読み込みに失敗しました",
            8: "モデルファイルが見つかりません",
            9: "アニメーションファイルの読み込みに失敗しました",
            3: "生成用の描画／メッシュ取得に失敗しました",
            4: "メッシュ情報が空か、画像の保存に失敗しました",
            5: "有効な三角形がありませんでした",
            6: "出力ファイルを開けませんでした",
            7: "出力ファイルへの書き込みに失敗しました",
        }
        result["detail"] = reasons.get(
            process.returncode, "生成に失敗しました")
        return result

    @staticmethod
    def _terminate_process(process, force=False):
        try:
            if force:
                process.kill()
            else:
                process.terminate()
        except OSError:
            pass

    def _log_from_worker(self, message, level="info"):
        self._post_to_ui(self.log, message, level)

    def _on_generation_finished(self, job, result):
        cache_key = str(job["cache_path"])
        self.model_preview_in_progress.discard(cache_key)
        self.model_mesh_in_progress.discard(cache_key)
        if result["success"]:
            self.model_preview_failed.discard(cache_key)
            self.model_mesh_failed.discard(cache_key)
            self.log(
                f"{job['label']}を生成しました: "
                f"{job['cache_path'].name}"
                f"（終了コード {result['returncode']}、"
                f"{result.get('output_size', 0)} bytes）", "ok")
            if result.get("generation_log"):
                self.log(f"生成ログ: {result['generation_log']}")
        else:
            # 同じモデルの生成を描画のたびに繰り返さない。
            self.model_generation_failed_kinds.add(
                self._generation_failure_key(job["kind"]))
            if job["type"] == "mesh":
                self.model_mesh_failed.add(cache_key)
            else:
                self.model_preview_failed.add(cache_key)
            self.log(
                f"{job['label']}の生成に失敗しました"
                f"（終了コード {result['returncode']}）: "
                f"{result['detail']}", "error")
            if result.get("generation_log"):
                self.log(f"生成ログ: {result['generation_log']}", "warning")
            self.log("仮形状で表示します。再試行は「実モデルを生成」を"
                     "押したときだけ行います。", "warning")
        self.draw_preview()
        self._update_inspector_model_preview()

    def stop_model_generation(self):
        """実行中と待機中の生成をすべて止める。"""
        pending = len(self.model_generation_queue)
        self.model_generation_queue.clear()
        self.model_generation_stop_requested = True
        process = self.model_generation_process
        if process is not None and process.poll() is None:
            self._terminate_process(process)
        if process is None and pending == 0 and \
                not self.model_generation_worker_running:
            self.log("生成は実行されていません。")
        else:
            self.log(f"実モデル生成を停止します"
                     f"（待機中 {pending} 件も取り消し）。", "warning")

    def _request_model_generation(self, kind, animation_key="",
                                  animation_time=0.0,
                                  replace_pending=False):
        """選択中のモデル1件分だけ、メッシュと画像の生成を依頼する。"""
        info = self._model_preview_info(kind)
        if not info["path"]:
            self.log("モデルが未設定のため生成できません。", "warning")
            return False
        if info["path"].lower().endswith((".fbx", ".vrm")):
            self.log("FBX／VRMはエディタが直接読むため生成は不要です。"
                     "アニメーションポーズ表示にはMV1変換が必要です。",
                     "info")
            self.draw_preview()
            return False
        if not self.resolve_path(info["path"]).exists():
            self.log(f"モデルが見つかりません: {info['path']}", "error")
            return False
        executable = self.find_game_executable(prompt=False)
        if executable is None:
            self.log("ゲーム実行ファイルがありません。Visual Studioで"
                     "ビルドしてから生成してください。", "error")
            return False
        if self._generation_blocked(executable):
            self.log(self.model_generation_blocked_reason, "error")
            return False
        if self._warn_if_executable_stale("実モデル生成"):
            return False
        self.model_generation_enabled.add(kind)
        queued = 0
        for job_type in ("mesh", "preview"):
            job = self._make_generation_job(
                job_type, kind, animation_key, animation_time)
            if job_type == "mesh":
                self.model_mesh_in_progress.add(str(job["cache_path"]))
            else:
                self.model_preview_in_progress.add(str(job["cache_path"]))
            if self._enqueue_model_generation(
                    job, replace_pending=replace_pending):
                queued += 1
        if queued:
            self.log(f"実モデル生成を{queued}件キューへ入れました"
                     "（同時に走るのは1つだけです）。")
        else:
            self.log("実モデルは生成済みか、既に生成中です。")
        return True

    def ensure_model_preview(self, kind, yaw_degrees, pitch_degrees,
                             animation_key="", animation_time=0.0):
        """キャッシュ画像があれば返す。ここでは生成を起動しない。"""
        info = self._model_preview_info(kind)
        path = info["path"]
        if not path or path.lower().endswith((".fbx", ".vrm")):
            return None
        if not self.resolve_path(path).exists():
            self._log_model_preview_once(
                f"missing:{kind}:{path}",
                f"モデルが見つからないため仮形状で表示します: {path}")
            return None
        cache_path = self._model_preview_cache_path(
            kind, yaw_degrees, pitch_degrees, animation_key, animation_time)
        if cache_path.exists() and cache_path.stat().st_size > 0:
            return cache_path
        self._log_generation_guidance(kind)
        return None

    def _log_generation_guidance(self, kind):
        if self._generation_failure_key(kind) in \
                self.model_generation_failed_kinds:
            self._log_model_preview_once(
                f"generation-failed:{kind}",
                "実モデル生成に失敗したため仮形状で表示します。"
                "Consoleの理由を確認し、再ビルド後に「実モデルを生成」を"
                "押してください。")
        elif not self._generation_allowed(kind):
            self._log_model_preview_once(
                f"generation-not-requested:{kind}",
                "実モデルは未生成のため仮形状で表示します。"
                "Inspectorの「実モデルを生成」を押してください。", "info")

    def _load_model_preview_image(self, cache_path, target_height):
        """緑背景を透過し、目標高さへ縮小したPhotoImageを返す。"""
        if cache_path is None:
            return None
        target_height = max(16, int(target_height))
        # PhotoImageは整数倍率しか扱えないため、段階的に縮小する。
        factor = max(1, round(512 / target_height))
        cache_key = (str(cache_path), factor)
        if cache_key in self.model_preview_images:
            return self.model_preview_images[cache_key]
        try:
            image = tk.PhotoImage(file=str(cache_path))
        except tk.TclError:
            return None
        if factor > 1:
            image = image.subsample(factor, factor)
        # 緑背景（クロマキー）を透過する。
        width, height = image.width(), image.height()
        for y in range(height):
            for x in range(width):
                try:
                    red, green, blue = image.get(x, y)
                except tk.TclError:
                    continue
                if green > 170 and green > red * 1.6 and \
                        green > blue * 1.6:
                    image.transparency_set(x, y, True)
        self.model_preview_images[cache_key] = image
        return image

    def _scene_model_billboard(self, primitives, kind, base, body_height,
                               basis, width, height, pick):
        """実モデル画像をビルボードとして深度順描画へ積む。成功時True。"""
        if not self.scene_show_real_models:
            return False
        # メッシュ生成中は画像も並行生成せず、仮形状で待つ。
        if any(key.startswith(str(self.model_mesh_cache_dir / kind))
               for key in self.model_mesh_in_progress):
            return False
        yaw_bucket = round(math.degrees(self.scene_orbit_yaw) / 45.0) * 45
        pitch_degrees = math.degrees(self.scene_orbit_pitch)
        pitch_bucket = min((10, 35, 60),
                           key=lambda value: abs(value - pitch_degrees))
        cache_path = self.ensure_model_preview(
            kind, -yaw_bucket, pitch_bucket)
        if cache_path is None:
            return False
        bottom = self._project_3d(base, basis, width, height)
        top = self._project_3d(
            (base[0], base[1] + body_height, base[2]), basis, width, height)
        if bottom is None or top is None:
            return False
        pixel_height = max(18.0, bottom[1] - top[1])
        image = self._load_model_preview_image(cache_path, pixel_height)
        if image is None:
            return False
        center_x = (bottom[0] + top[0]) / 2
        depth = (bottom[2] + top[2]) / 2
        primitives.append((depth, "image",
                           [center_x, bottom[1], pixel_height],
                           "", "", 1, image))
        half_width = pixel_height * 0.32
        self.scene_pick_items.append((
            depth,
            [center_x - half_width, top[1], center_x + half_width, top[1],
             center_x + half_width, bottom[1],
             center_x - half_width, bottom[1]],
            pick))
        return True

    # ------------------------------------------------------------------
    # 実モデルメッシュ表示
    # ------------------------------------------------------------------
    def _model_mesh_cache_path(self, kind, animation_key="",
                               animation_time=0.0):
        info = self._model_preview_info(kind)
        model_path = self.resolve_path(info["path"])
        animation = info["animations"].get(animation_key, {})
        animation_path = animation.get("path", "") if animation_key else ""
        animation_file = self.resolve_path(animation_path) \
            if animation_path else None

        def stamp(path):
            try:
                stat = path.stat()
                return f"{stat.st_mtime_ns}:{stat.st_size}"
            except OSError:
                return "missing"

        key_source = "|".join([
            kind, str(model_path), stamp(model_path),
            str(animation_file) if animation_file else "",
            stamp(animation_file) if animation_file else "",
            f"{animation_time:.2f}",
        ])
        digest = hashlib.sha256(key_source.encode("utf-8")).hexdigest()[:24]
        return self.model_mesh_cache_dir / f"{kind}_{digest}.json"

    def ensure_model_mesh(self, kind, animation_key="",
                          animation_time=0.0):
        """メッシュがあれば返し、無ければ生成を開始してNoneを返す。"""
        info = self._model_preview_info(kind)
        path = info["path"]
        if not path:
            return None
        model_file = self.resolve_path(path)
        if not model_file.exists():
            self._log_model_preview_once(
                f"missing:{kind}:{path}",
                f"モデルが見つからないため仮形状で表示します: {path}")
            return None
        if path.lower().endswith((".fbx", ".vrm")):
            # FBX／VRMは静止メッシュだけエディタで直接読む。
            is_vrm = path.lower().endswith(".vrm")
            format_label = "VRM" if is_vrm else "FBX"
            try:
                stat = model_file.stat()
                cache_key = f"{format_label.lower()}:{model_file}:" \
                            f"{stat.st_mtime_ns}:{stat.st_size}"
            except OSError:
                return None
            if cache_key in self.model_meshes:
                return self.model_meshes[cache_key]
            if cache_key in self.model_mesh_failed:
                return None
            mesh = self._parse_vrm_mesh(model_file) if is_vrm else \
                self._parse_fbx_mesh(model_file)
            if mesh is None:
                self.model_mesh_failed.add(cache_key)
                self._log_model_preview_once(
                    f"{format_label.lower()}-parse:{kind}:{path}",
                    f"{format_label}を直接読めなかったため仮形状で"
                    "表示します。MV1へ変換してください。")
                return None
            self.model_meshes[cache_key] = mesh
            self.log(f"{format_label}を静止メッシュとして読み込みました: "
                     f"{path}", "ok")
            if is_vrm:
                self._log_vrm_metadata_once(kind, model_file)
            return mesh
        cache_path = self._model_mesh_cache_path(
            kind, animation_key, animation_time)
        if cache_path.exists() and cache_path.stat().st_size > 0:
            return self._load_model_mesh_file(cache_path)
        # ここでは生成を起動しない。生成は明示操作のキューだけが行う。
        self._log_generation_guidance(kind)
        return None

    @classmethod
    def _normalize_mesh(cls, vertices, triangles):
        """頂点と三角形を検証し、LODごとの描画用キャッシュを作る。

        間引き後の三角形だけを残しても、元の全頂点を毎フレーム
        変換すると重い。そのためLODごとに使う頂点だけを切り出し、
        高さ1へ正規化した座標、法線、陰影付きの色まで前処理する。
        描画時は選んだLODの頂点だけを変換すればよい。
        """
        if not vertices or not triangles:
            return None
        clean_vertices = []
        for vertex in vertices:
            if len(vertex) < 3:
                return None
            clean_vertices.append(
                (float(vertex[0]), float(vertex[1]), float(vertex[2])))
        max_triangles = 6000
        stride = max(1, math.ceil(len(triangles) / max_triangles))
        clean_triangles = []
        for triangle in triangles[::stride]:
            if len(triangle) < 3:
                continue
            indices = tuple(int(triangle[i]) for i in range(3))
            if any(index < 0 or index >= len(clean_vertices)
                   for index in indices):
                continue
            if len(triangle) >= 6:
                color = tuple(
                    max(0, min(255, int(triangle[3 + i])))
                    for i in range(3))
            else:
                color = (190, 198, 210)
            clean_triangles.append(indices + color)
        if not clean_triangles:
            return None
        minimum = tuple(min(v[i] for v in clean_vertices) for i in range(3))
        maximum = tuple(max(v[i] for v in clean_vertices) for i in range(3))
        model_height = maximum[1] - minimum[1]
        if model_height <= 0.0001:
            return None
        center_x = (minimum[0] + maximum[0]) / 2
        center_z = (minimum[2] + maximum[2]) / 2
        # 巻き方向が逆のモデルでも裏面カリングで表が消えないよう、
        # 符号付き体積で法線の向きをそろえる。
        signed_volume = 0.0
        for triangle in clean_triangles[::max(1, len(clean_triangles) // 500)]:
            a, b, c = (clean_vertices[triangle[i]] for i in range(3))
            signed_volume += (
                a[0] * (b[1] * c[2] - b[2] * c[1]) -
                a[1] * (b[0] * c[2] - b[2] * c[0]) +
                a[2] * (b[0] * c[1] - b[1] * c[0]))
        normal_sign = -1.0 if signed_volume < 0 else 1.0
        light = (-0.35, 0.82, -0.45)
        lods = []
        for cap in (200, 400, 800, 1600, 3200, 6000):
            if lods and cap >= len(clean_triangles) and \
                    len(lods[-1]["triangles"]) >= len(clean_triangles):
                break
            lod_stride = max(1, math.ceil(len(clean_triangles) / cap))
            remap = {}
            lod_vertices = []
            lod_triangles = []
            for triangle in clean_triangles[::lod_stride]:
                points = [clean_vertices[triangle[i]] for i in range(3)]
                a = tuple(points[1][i] - points[0][i] for i in range(3))
                b = tuple(points[2][i] - points[0][i] for i in range(3))
                normal = (a[1] * b[2] - a[2] * b[1],
                          a[2] * b[0] - a[0] * b[2],
                          a[0] * b[1] - a[1] * b[0])
                length = math.sqrt(sum(v * v for v in normal))
                if length <= 0.000001:
                    continue
                normal = tuple(normal_sign * v / length for v in normal)
                diffuse = abs(sum(normal[i] * light[i] for i in range(3)))
                fill = cls._shade_rgb(triangle[3:6], 0.42 + 0.62 * diffuse)
                indices = []
                for index in triangle[:3]:
                    if index not in remap:
                        x, y, z = clean_vertices[index]
                        remap[index] = len(lod_vertices)
                        lod_vertices.append((
                            (x - center_x) / model_height,
                            (y - minimum[1]) / model_height,
                            (z - center_z) / model_height))
                    indices.append(remap[index])
                lod_triangles.append(tuple(indices) + (fill, normal))
            if lod_triangles:
                lods.append({"vertices": lod_vertices,
                             "triangles": lod_triangles})
        if not lods:
            return None
        return {"vertices": clean_vertices, "triangles": clean_triangles,
                "minimum": minimum, "maximum": maximum, "lods": lods,
                "sourceTriangles": len(triangles)}

    def _load_model_mesh_file(self, cache_path):
        cache_key = str(cache_path)
        if cache_key in self.model_meshes:
            return self.model_meshes[cache_key]
        try:
            data = json.loads(cache_path.read_text(encoding="utf-8"))
            mesh = self._normalize_mesh(data["vertices"], data["triangles"])
        except (OSError, ValueError, KeyError, TypeError):
            mesh = None
        if mesh is None:
            self.model_mesh_failed.add(cache_key)
            return None
        self.model_meshes[cache_key] = mesh
        return mesh

    def _scene_model_mesh(self, primitives, kind, base, body_height,
                          basis, width, height, pick, budget=800):
        """実モデルメッシュをLOD付き3Dポリゴンとして積む。成功時True。"""
        if not self.scene_show_real_models:
            return False
        animation_key = ""
        animation_time = 0.0
        if self.inspector_preview_kind == kind and \
                self.inspector_preview_animation:
            animation_key = self.inspector_preview_animation
            animation_time = round(self.inspector_preview_time * 10) / 10.0
        mesh = self.ensure_model_mesh(kind, animation_key, animation_time)
        if mesh is None:
            return False
        bottom = self._project_3d(base, basis, width, height)
        top = self._project_3d(
            (base[0], base[1] + body_height, base[2]), basis, width, height)
        if bottom is None or top is None:
            return False
        pixel_height = abs(bottom[1] - top[1])
        # 画面上で小さいモデルは予算をさらに絞る。
        if pixel_height < 40:
            budget = min(budget, 200)
        elif pixel_height < 90:
            budget = min(budget, 400)
        elif pixel_height < 180:
            budget = min(budget, 900)
        lods = mesh.get("lods") or []
        if not lods:
            return False
        lod = lods[0]
        for candidate in lods:
            if len(candidate["triangles"]) <= budget:
                lod = candidate
            else:
                break
        preview_info = self._model_preview_info(kind)
        yaw = math.radians(preview_info["yawOffset"])
        cos_yaw, sin_yaw = math.cos(yaw), math.sin(yaw)
        # 横倒し補正はゲーム描画と同じ順序（ピッチ→ロール→ヨー）で
        # 掛ける。頂点はY方向の高さ1で正規化されているため、起こした
        # 後の高さで割り直し、足元が地面へ来るよう下端を引く。
        pitch = math.radians(preview_info.get("pitchOffset", 0.0))
        roll = math.radians(preview_info.get("rollOffset", 0.0))
        cos_pitch, sin_pitch = math.cos(pitch), math.sin(pitch)
        cos_roll, sin_roll = math.cos(roll), math.sin(roll)

        def rotate_correction(x, y, z):
            rotated_y = y * cos_pitch - z * sin_pitch
            rotated_z = y * sin_pitch + z * cos_pitch
            return (x * cos_roll - rotated_y * sin_roll,
                    x * sin_roll + rotated_y * cos_roll,
                    rotated_z)

        model_scale = body_height
        ground_offset = 0.0
        if pitch or roll:
            rotated_ys = [rotate_correction(x, y, z)[1]
                          for x, y, z in lod["vertices"]]
            ground_offset = min(rotated_ys)
            rotated_height = max(rotated_ys) - ground_offset
            if rotated_height > 0.0001:
                model_scale = body_height / rotated_height

        def transform_point(x, y, z):
            rotated_x, rotated_y, rotated_z = rotate_correction(x, y, z)
            local_x = rotated_x * model_scale
            local_z = rotated_z * model_scale
            return (base[0] + local_x * cos_yaw + local_z * sin_yaw,
                    base[1] + (rotated_y - ground_offset) * model_scale,
                    base[2] - local_x * sin_yaw + local_z * cos_yaw)

        projected_points = []
        for x, y, z in lod["vertices"]:
            projected_points.append(self._project_3d(
                transform_point(x, y, z), basis, width, height))
        forward = basis[3]
        dragging = self.scene_drag_mode is not None or \
            self.drag_target is not None
        min_area = {"light": 0.5, "standard": 0.25,
                    "detail": 0.05}.get(self.scene_quality, 0.25)
        if pixel_height < 60:
            # 遠景では三角形が subpixel になるため面積では省略しない
            # （枚数自体は予算とLODで抑えてある）。
            min_area = 0.0
        if dragging:
            min_area *= 2.0
        drawn = 0
        for triangle in lod["triangles"]:
            # 裏面カリング（法線は前処理で向きをそろえてある）。
            nx, ny, nz = rotate_correction(*triangle[4])
            world_normal = (nx * cos_yaw + nz * sin_yaw, ny,
                            -nx * sin_yaw + nz * cos_yaw)
            if sum(world_normal[i] * forward[i] for i in range(3)) > 0.02:
                continue
            projected = [projected_points[triangle[i]] for i in range(3)]
            if any(item is None for item in projected):
                continue
            xs = [item[0] for item in projected]
            ys = [item[1] for item in projected]
            # 画面外カリング。
            if max(xs) < -20 or min(xs) > width + 20 or \
                    max(ys) < -20 or min(ys) > height + 20:
                continue
            # 小さすぎる三角形は省略する。
            area = abs((xs[1] - xs[0]) * (ys[2] - ys[0]) -
                       (xs[2] - xs[0]) * (ys[1] - ys[0])) / 2
            if area < min_area:
                continue
            coords = [xs[0], ys[0], xs[1], ys[1], xs[2], ys[2]]
            depth = sum(item[2] for item in projected) / 3
            primitives.append((depth, "poly", coords, triangle[3], "", 1, ""))
            drawn += 1
        if drawn == 0:
            return False
        self._scene_model_polygon_count += drawn
        # 揺れものチェーンをマゼンタの線で重ねる（上限付き）。
        # 一覧で選択中のチェーンは黄色い太線で強調する。
        selected_chain = self.spring_selected_index.get(kind, -1)
        for entry in (mesh.get("springLines") or [])[:64]:
            if isinstance(entry, tuple) and len(entry) == 2:
                chain_index, chain = entry
            else:
                chain_index, chain = -1, entry
            highlighted = chain_index == selected_chain
            previous = None
            for x, y, z in chain[:32]:
                point = transform_point(x, y, z)
                projected = self._project_3d(point, basis, width, height)
                if previous is not None and projected is not None:
                    depth = (previous[2] + projected[2]) / 2 - \
                        (0.05 if highlighted else 0.01)
                    primitives.append((
                        depth, "line",
                        [previous[0], previous[1],
                         projected[0], projected[1]],
                        "#ffe14d" if highlighted else "#ff4528", "",
                        5 if highlighted else 2, ""))
                previous = projected
        half_width = max(18.0, pixel_height) * 0.35
        center_screen_x = (bottom[0] + top[0]) / 2
        self.scene_pick_items.append((
            (bottom[2] + top[2]) / 2,
            [center_screen_x - half_width, top[1],
             center_screen_x + half_width, top[1],
             center_screen_x + half_width, bottom[1],
             center_screen_x - half_width, bottom[1]],
            pick))
        return True

    # ------------------------------------------------------------------
    # FBXの直接読み込み（静止メッシュのみ）
    # ------------------------------------------------------------------
    @classmethod
    def _parse_fbx_mesh(cls, path):
        try:
            if path.stat().st_size > 64 * 1024 * 1024:
                return None
            data = path.read_bytes()
        except OSError:
            return None
        geometries = []
        if data.startswith(b"Kaydara FBX Binary"):
            geometries = cls._parse_fbx_binary(data)
        else:
            geometries = cls._parse_fbx_ascii(data)
        if not geometries:
            return None
        vertices = []
        triangles = []
        palette = ((190, 198, 210), (210, 180, 160), (165, 200, 190),
                   (190, 175, 215), (215, 205, 165))
        for geometry_index, (points, indices) in enumerate(geometries):
            offset = len(vertices)
            vertices.extend(points)
            color = palette[geometry_index % len(palette)]
            polygon = []
            for raw_index in indices:
                if raw_index < 0:
                    polygon.append(offset + (~raw_index))
                    for i in range(1, len(polygon) - 1):
                        triangles.append(
                            (polygon[0], polygon[i], polygon[i + 1]) + color)
                    polygon = []
                else:
                    polygon.append(offset + raw_index)
        if not vertices or not triangles:
            return None
        # Z軸が明らかに高さ方向の場合はYアップへ起こす。
        extents = [max(v[i] for v in vertices) - min(v[i] for v in vertices)
                   for i in range(3)]
        if extents[2] > extents[1] * 2 and extents[2] > extents[0] * 2:
            vertices = [(x, z, -y) for x, y, z in vertices]
        return cls._normalize_mesh(vertices, triangles)

    @classmethod
    def _parse_fbx_ascii(cls, data):
        try:
            text = data.decode("utf-8", errors="ignore")
        except ValueError:
            return []
        vertex_blocks = re.findall(
            r"Vertices:\s*\*\d+\s*\{\s*a:\s*([-\d.eE+,\s]+)\}", text)
        index_blocks = re.findall(
            r"PolygonVertexIndex:\s*\*\d+\s*\{\s*a:\s*([-\d,\s]+)\}", text)
        geometries = []
        for vertex_text, index_text in zip(vertex_blocks, index_blocks):
            try:
                values = [float(v) for v in vertex_text.replace(
                    "\n", " ").split(",") if v.strip()]
                indices = [int(v) for v in index_text.replace(
                    "\n", " ").split(",") if v.strip()]
            except ValueError:
                continue
            points = [(values[i], values[i + 1], values[i + 2])
                      for i in range(0, len(values) - 2, 3)]
            if points and indices:
                geometries.append((points, indices))
        return geometries

    @classmethod
    def _parse_fbx_binary(cls, data):
        if len(data) < 27:
            return []
        version = struct.unpack_from("<I", data, 23)[0]
        wide = version >= 7500
        geometries = []

        def read_property(offset):
            type_code = chr(data[offset])
            offset += 1
            formats = {"Y": ("<h", 2), "C": ("<?", 1), "I": ("<i", 4),
                       "F": ("<f", 4), "D": ("<d", 8), "L": ("<q", 8)}
            if type_code in formats:
                fmt, size = formats[type_code]
                return struct.unpack_from(fmt, data, offset)[0], offset + size
            if type_code in "fdilb":
                length, encoding, compressed_length = struct.unpack_from(
                    "<III", data, offset)
                offset += 12
                raw = data[offset:offset + compressed_length]
                if encoding == 1:
                    raw = zlib.decompress(raw)
                element = {"f": ("f", 4), "d": ("d", 8), "i": ("i", 4),
                           "l": ("q", 8), "b": ("b", 1)}[type_code]
                values = list(struct.unpack(
                    f"<{length}{element[0]}",
                    raw[:length * element[1]]))
                return values, offset + compressed_length
            if type_code in "SR":
                length = struct.unpack_from("<I", data, offset)[0]
                offset += 4
                return data[offset:offset + length], offset + length
            raise ValueError(f"unknown FBX property {type_code}")

        def read_node(offset, depth):
            if depth > 32:
                raise ValueError("FBX node too deep")
            if wide:
                end_offset, property_count, _list_length = \
                    struct.unpack_from("<QQQ", data, offset)
                offset += 24
                null_size = 25
            else:
                end_offset, property_count, _list_length = \
                    struct.unpack_from("<III", data, offset)
                offset += 12
                null_size = 13
            name_length = data[offset]
            offset += 1
            if end_offset == 0:
                return None, offset
            name = data[offset:offset + name_length].decode(
                "utf-8", errors="ignore")
            offset += name_length
            properties = []
            for _ in range(property_count):
                value, offset = read_property(offset)
                properties.append(value)
            children = []
            while offset < end_offset - null_size:
                child, offset = read_node(offset, depth + 1)
                if child is None:
                    break
                children.append(child)
            return (name, properties, children), end_offset

        def collect(node):
            name, _properties, children = node
            if name == "Geometry":
                points = None
                indices = None
                for child_name, child_properties, _ in children:
                    if child_name == "Vertices" and child_properties:
                        values = child_properties[0]
                        points = [(values[i], values[i + 1], values[i + 2])
                                  for i in range(0, len(values) - 2, 3)]
                    elif child_name == "PolygonVertexIndex" and \
                            child_properties:
                        indices = [int(v) for v in child_properties[0]]
                if points and indices:
                    geometries.append((points, indices))
            for child in children:
                collect(child)

        try:
            offset = 27
            while offset < len(data) - 13:
                node, offset = read_node(offset, 0)
                if node is None:
                    break
                collect(node)
        except (IndexError, struct.error, ValueError, zlib.error):
            return geometries
        return geometries

    # ------------------------------------------------------------------
    # VRM（VRoid）の直接読み込み（静止メッシュとメタ情報のみ）
    # VRMはglTFバイナリ（GLB）ベース。ボーン、表情、揺れものは
    # 表示せず、バインドポーズの静止メッシュだけをSceneへ出す。
    # ------------------------------------------------------------------
    @classmethod
    def _read_glb(cls, path):
        """GLBを読み、(glTF JSON, バイナリチャンク) を返す。失敗時None。"""
        try:
            if path.stat().st_size > 128 * 1024 * 1024:
                return None
            data = path.read_bytes()
        except OSError:
            return None
        if len(data) < 20 or data[:4] != b"glTF":
            return None
        version, total_length = struct.unpack_from("<II", data, 4)
        if version != 2 or total_length > len(data):
            return None
        offset = 12
        gltf = None
        binary = b""
        while offset + 8 <= total_length:
            chunk_length, chunk_type = struct.unpack_from(
                "<I4s", data, offset)
            offset += 8
            chunk = data[offset:offset + chunk_length]
            offset += chunk_length
            if chunk_type == b"JSON":
                try:
                    gltf = json.loads(chunk.decode("utf-8"))
                except ValueError:
                    return None
            elif chunk_type == b"BIN\x00":
                binary = chunk
        if gltf is None:
            return None
        return gltf, binary

    @classmethod
    def _vrm_metadata(cls, path):
        """VRMのメタ情報を辞書で返す。読めなければNone。"""
        parsed = cls._read_glb(path)
        if parsed is None:
            return None
        gltf, _binary = parsed
        extensions = gltf.get("extensions", {}) or {}
        images = gltf.get("images", []) or []
        embedded = sum(1 for image in images if "bufferView" in image)
        meta = {
            "title": "", "author": "", "version": "",
            "license": "", "licenseUrl": "", "specVersion": "",
            "commercialUsage": "", "avatarPermission": "",
            "textureCount": len(images), "embeddedTextureCount": embedded,
            "generator": (gltf.get("asset", {}) or {}).get("generator", ""),
        }
        vrm1 = extensions.get("VRMC_vrm")
        vrm0 = extensions.get("VRM")
        if isinstance(vrm1, dict):
            meta["specVersion"] = "VRM 1.0"
            info = vrm1.get("meta", {}) or {}
            meta["title"] = info.get("name", "") or ""
            authors = info.get("authors", []) or []
            meta["author"] = ", ".join(str(a) for a in authors)
            meta["version"] = info.get("version", "") or ""
            meta["licenseUrl"] = info.get("licenseUrl", "") or ""
            meta["license"] = info.get("copyrightInformation", "") or ""
            meta["commercialUsage"] = info.get("commercialUsage", "") or ""
            meta["avatarPermission"] = info.get("avatarPermission", "") or ""
        elif isinstance(vrm0, dict):
            meta["specVersion"] = "VRM 0.x"
            info = vrm0.get("meta", {}) or {}
            meta["title"] = info.get("title", "") or ""
            meta["author"] = info.get("author", "") or ""
            meta["version"] = info.get("version", "") or ""
            meta["license"] = info.get("licenseName", "") or ""
            meta["licenseUrl"] = info.get("otherLicenseUrl", "") or ""
            meta["commercialUsage"] = \
                info.get("commercialUssageName", "") or \
                info.get("commercialUsageName", "") or ""
            meta["avatarPermission"] = info.get("allowedUserName", "") or ""
        else:
            meta["specVersion"] = "glTF（VRM拡張なし）"
        return meta

    def _log_vrm_metadata_once(self, kind, model_file):
        key = f"vrm-meta:{kind}:{model_file}"
        if key in self.model_preview_log_keys:
            return
        self.model_preview_log_keys.add(key)
        meta = self._vrm_metadata(model_file)
        if meta is None:
            return
        title = meta["title"] or model_file.name
        author = meta["author"] or "（作者不明）"
        self.log(f"VRMメタ情報: {title} / 作者: {author} / "
                 f"{meta['specVersion']}"
                 + (f" / バージョン: {meta['version']}"
                    if meta["version"] else ""))
        license_text = meta["license"] or meta["licenseUrl"]
        if license_text:
            self.log(f"VRMライセンス表記: {license_text}", "warning")
        self.log("VRMの利用条件（商用利用・改変・再配布など）は"
                 "モデルごとのライセンス表記に従ってください。"
                 "ゲームへ組み込む前に必ず確認してください。", "warning")
        self.log(f"埋め込みテクスチャ: {meta['embeddedTextureCount']}件"
                 f"（全{meta['textureCount']}件）。"
                 "Scene表示ではテクスチャは貼られません。")

    @classmethod
    def _spring_chains_from_gltf(cls, gltf):
        """VRMの揺れもの設定をチェーン一覧へ変換する。

        戻り値は (chains, node_chains)。chainsは設定ファイルへ書く形で、
        node_chainsはScene表示用のノード番号の並び。
        """
        nodes = gltf.get("nodes", []) or []

        def node_name(index):
            if isinstance(index, int) and 0 <= index < len(nodes):
                return nodes[index].get("name", "") or ""
            return ""

        def vec3(value, fallback=(0.0, -1.0, 0.0)):
            if isinstance(value, dict):
                return {"x": float(value.get("x", fallback[0])),
                        "y": float(value.get("y", fallback[1])),
                        "z": float(value.get("z", fallback[2]))}
            if isinstance(value, (list, tuple)) and len(value) >= 3:
                return {"x": float(value[0]), "y": float(value[1]),
                        "z": float(value[2])}
            return {"x": fallback[0], "y": fallback[1], "z": fallback[2]}

        parent_of = {}
        for parent_index, node in enumerate(nodes):
            if isinstance(node, dict):
                for child in node.get("children", []) or []:
                    if isinstance(child, int):
                        parent_of[child] = parent_index

        def parent_name(index):
            return node_name(parent_of.get(index))

        extensions = gltf.get("extensions", {}) or {}
        chains = []
        node_chains = []
        # VRM 1.0: VRMC_springBone
        spring_bone = extensions.get("VRMC_springBone")
        if isinstance(spring_bone, dict):
            colliders = spring_bone.get("colliders", []) or []
            groups = spring_bone.get("colliderGroups", []) or []
            for spring in spring_bone.get("springs", []) or []:
                if len(chains) >= 64 or not isinstance(spring, dict):
                    continue
                joints = [j for j in spring.get("joints", []) or []
                          if isinstance(j, dict)][:32]
                bones = [node_name(j.get("node")) for j in joints]
                if not bones or not all(bones):
                    continue
                first = joints[0]
                chain_colliders = []
                for group_index in spring.get("colliderGroups", []) or []:
                    if not (isinstance(group_index, int) and
                            0 <= group_index < len(groups)):
                        continue
                    for collider_index in groups[group_index].get(
                            "colliders", []) or []:
                        if len(chain_colliders) >= 16 or not (
                                isinstance(collider_index, int) and
                                0 <= collider_index < len(colliders)):
                            continue
                        collider = colliders[collider_index]
                        shape = (collider.get("shape", {}) or {}).get(
                            "sphere", {}) or {}
                        bone = node_name(collider.get("node"))
                        if not bone:
                            continue
                        chain_colliders.append({
                            "bone": bone,
                            "offset": vec3(shape.get("offset"),
                                           (0.0, 0.0, 0.0)),
                            "radius": float(shape.get("radius", 0.1)),
                        })
                chains.append({
                    "name": spring.get("name", "") or bones[0],
                    "parentBone": parent_name(joints[0].get("node")),
                    "bones": bones,
                    "stiffness": float(first.get("stiffness", 1.0)),
                    "dragPower": float(first.get("dragForce", 0.4)),
                    "gravityPower": float(first.get("gravityPower", 1.0)),
                    "gravityDirection": vec3(first.get("gravityDir")),
                    "hitRadius": float(first.get("hitRadius", 0.02)),
                    "angleLimitDegrees": 70.0,
                    "colliders": chain_colliders,
                })
                node_chains.append([j.get("node") for j in joints])
            return chains, node_chains
        # VRM 0.x: secondaryAnimation.boneGroups
        vrm = extensions.get("VRM", {}) or {}
        secondary = vrm.get("secondaryAnimation", {}) or {}
        groups = secondary.get("colliderGroups", []) or []
        for group in secondary.get("boneGroups", []) or []:
            if len(chains) >= 64 or not isinstance(group, dict):
                continue
            bone_indices = [i for i in group.get("bones", []) or []
                            if isinstance(i, int)][:32]
            bones = [node_name(i) for i in bone_indices]
            if not bones or not all(bones):
                continue
            chain_colliders = []
            for group_index in group.get("colliderGroups", []) or []:
                if not (isinstance(group_index, int) and
                        0 <= group_index < len(groups)):
                    continue
                collider_group = groups[group_index]
                bone = node_name(collider_group.get("node"))
                if not bone:
                    continue
                for collider in collider_group.get("colliders", []) or []:
                    if len(chain_colliders) >= 16 or not isinstance(
                            collider, dict):
                        continue
                    chain_colliders.append({
                        "bone": bone,
                        "offset": vec3(collider.get("offset"),
                                       (0.0, 0.0, 0.0)),
                        "radius": float(collider.get("radius", 0.1)),
                    })
            chains.append({
                "name": group.get("comment", "") or bones[0],
                "parentBone": parent_name(bone_indices[0])
                if bone_indices else "",
                "bones": bones,
                # VRM 0.xの綴りは stiffiness。
                "stiffness": float(group.get(
                    "stiffiness", group.get("stiffness", 1.0))),
                "dragPower": float(group.get("dragForce", 0.4)),
                "gravityPower": float(group.get("gravityPower", 1.0)),
                "gravityDirection": vec3(group.get("gravityDir")),
                "hitRadius": float(group.get("hitRadius", 0.02)),
                "angleLimitDegrees": 70.0,
                "colliders": chain_colliders,
            })
            node_chains.append(bone_indices)
        return chains, node_chains

    @classmethod
    def _vrm_spring_bones(cls, path):
        """VRMファイルから揺れものチェーンを読む。失敗時は空一覧。"""
        parsed = cls._read_glb(path)
        if parsed is None:
            return []
        try:
            chains, _ = cls._spring_chains_from_gltf(parsed[0])
        except (TypeError, ValueError, AttributeError):
            return []
        return chains

    @classmethod
    def _parse_vrm_mesh(cls, path):
        parsed = cls._read_glb(path)
        if parsed is None:
            return None
        gltf, binary = parsed
        accessors = gltf.get("accessors", []) or []
        buffer_views = gltf.get("bufferViews", []) or []
        materials = gltf.get("materials", []) or []
        meshes = gltf.get("meshes", []) or []
        nodes = gltf.get("nodes", []) or []

        component_formats = {
            5120: ("b", 1), 5121: ("B", 1), 5122: ("h", 2),
            5123: ("H", 2), 5125: ("I", 4), 5126: ("f", 4),
        }
        type_counts = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}

        def read_accessor(index):
            if index is None or not (0 <= index < len(accessors)):
                return None
            accessor = accessors[index]
            view_index = accessor.get("bufferView")
            if view_index is None or not (0 <= view_index < len(buffer_views)):
                return None
            view = buffer_views[view_index]
            if view.get("buffer", 0) != 0:
                return None
            fmt, size = component_formats.get(
                accessor.get("componentType"), (None, 0))
            count = type_counts.get(accessor.get("type"), 0)
            total = accessor.get("count", 0)
            if fmt is None or count == 0 or total == 0:
                return None
            stride = view.get("byteStride") or size * count
            start = view.get("byteOffset", 0) + accessor.get("byteOffset", 0)
            normalized = accessor.get("normalized", False)
            values = []
            for i in range(total):
                offset = start + i * stride
                if offset + size * count > len(binary):
                    return None
                item = struct.unpack_from(f"<{count}{fmt}", binary, offset)
                if normalized and fmt in "BH":
                    maximum = 255.0 if fmt == "B" else 65535.0
                    item = tuple(v / maximum for v in item)
                values.append(item[0] if count == 1 else item)
            return values

        def material_color(index):
            if index is None or not (0 <= index < len(materials)):
                return (205, 190, 185)
            material = materials[index]
            pbr = material.get("pbrMetallicRoughness", {}) or {}
            factor = pbr.get("baseColorFactor")
            if not factor:
                ext = material.get("extensions", {}) or {}
                for key in ("VRMC_materials_mtoon", "VRM_materials_mtoon"):
                    mtoon = ext.get(key)
                    if isinstance(mtoon, dict):
                        factor = mtoon.get("shadeColorFactor") or \
                            mtoon.get("litFactor")
                        if factor:
                            break
            if not factor:
                return (205, 190, 185)
            return tuple(
                max(0, min(255, int(round(float(factor[i]) * 255))))
                for i in range(3))

        def node_matrix(node):
            if "matrix" in node and len(node["matrix"]) == 16:
                m = node["matrix"]  # 列優先
                return ((m[0], m[4], m[8], m[12]),
                        (m[1], m[5], m[9], m[13]),
                        (m[2], m[6], m[10], m[14]))
            tx, ty, tz = node.get("translation", (0, 0, 0))
            qx, qy, qz, qw = node.get("rotation", (0, 0, 0, 1))
            sx, sy, sz = node.get("scale", (1, 1, 1))
            xx, yy, zz = qx * qx, qy * qy, qz * qz
            xy, xz, yz = qx * qy, qx * qz, qy * qz
            wx, wy, wz = qw * qx, qw * qy, qw * qz
            return (
                ((1 - 2 * (yy + zz)) * sx, 2 * (xy - wz) * sy,
                 2 * (xz + wy) * sz, tx),
                (2 * (xy + wz) * sx, (1 - 2 * (xx + zz)) * sy,
                 2 * (yz - wx) * sz, ty),
                (2 * (xz - wy) * sx, 2 * (yz + wx) * sy,
                 (1 - 2 * (xx + yy)) * sz, tz))

        def multiply(a, b):
            rows = []
            for i in range(3):
                row = []
                for j in range(3):
                    row.append(sum(a[i][k] * b[k][j] for k in range(3)))
                row.append(sum(a[i][k] * b[k][3] for k in range(3))
                           + a[i][3])
                rows.append(tuple(row))
            return tuple(rows)

        identity = ((1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0))
        # ノード階層をたどり、メッシュごとの変換行列を集める。
        mesh_transforms = []
        node_positions = {}

        def walk(node_index, parent_matrix, depth):
            if depth > 64 or not (0 <= node_index < len(nodes)):
                return
            node = nodes[node_index]
            matrix = multiply(parent_matrix, node_matrix(node))
            node_positions[node_index] = (matrix[0][3], matrix[1][3],
                                          matrix[2][3])
            if "mesh" in node:
                mesh_transforms.append((node["mesh"], matrix))
            for child in node.get("children", []) or []:
                walk(child, matrix, depth + 1)

        scenes = gltf.get("scenes", []) or []
        scene_index = gltf.get("scene", 0)
        roots = []
        if scenes and 0 <= scene_index < len(scenes):
            roots = scenes[scene_index].get("nodes", []) or []
        for root in roots:
            walk(root, identity, 0)
        if not mesh_transforms:
            mesh_transforms = [(i, identity) for i in range(len(meshes))]

        vertices = []
        triangles = []
        for mesh_index, matrix in mesh_transforms:
            if not (0 <= mesh_index < len(meshes)):
                continue
            for primitive in meshes[mesh_index].get("primitives", []) or []:
                if primitive.get("mode", 4) != 4:
                    continue
                attributes = primitive.get("attributes", {}) or {}
                positions = read_accessor(attributes.get("POSITION"))
                if not positions:
                    continue
                colors = read_accessor(attributes.get("COLOR_0"))
                base_color = material_color(primitive.get("material"))
                offset = len(vertices)
                for x, y, z in positions:
                    vertices.append((
                        matrix[0][0] * x + matrix[0][1] * y +
                        matrix[0][2] * z + matrix[0][3],
                        matrix[1][0] * x + matrix[1][1] * y +
                        matrix[1][2] * z + matrix[1][3],
                        matrix[2][0] * x + matrix[2][1] * y +
                        matrix[2][2] * z + matrix[2][3]))
                indices = read_accessor(primitive.get("indices"))
                if indices is None:
                    indices = list(range(len(positions)))
                for i in range(0, len(indices) - 2, 3):
                    tri = [int(indices[i + j]) for j in range(3)]
                    if any(v < 0 or v >= len(positions) for v in tri):
                        continue
                    color = base_color
                    if colors and tri[0] < len(colors):
                        vertex_color = colors[tri[0]]
                        if isinstance(vertex_color, tuple) and \
                                len(vertex_color) >= 3:
                            color = tuple(
                                max(0, min(255, int(round(
                                    float(vertex_color[c]) * 255))))
                                for c in range(3))
                    triangles.append(
                        tuple(offset + v for v in tri) + color)
        if not vertices or not triangles:
            return None
        mesh = cls._normalize_mesh(vertices, triangles)
        if mesh is not None:
            # 揺れものチェーンをSceneへ線で出すための正規化座標。
            # メッシュと同じ正規化（高さ1・足元原点）にそろえる。
            try:
                _, node_chains = cls._spring_chains_from_gltf(gltf)
            except (TypeError, ValueError, AttributeError):
                node_chains = []
            minimum, maximum = mesh["minimum"], mesh["maximum"]
            model_height = maximum[1] - minimum[1]
            center_x = (minimum[0] + maximum[0]) / 2
            center_z = (minimum[2] + maximum[2]) / 2
            lines = []
            for chain_index, chain in enumerate(node_chains[:64]):
                points = []
                for node_index in chain:
                    position = node_positions.get(node_index)
                    if position is None:
                        continue
                    points.append((
                        (position[0] - center_x) / model_height,
                        (position[1] - minimum[1]) / model_height,
                        (position[2] - center_z) / model_height))
                if len(points) >= 2:
                    lines.append((chain_index, points))
            mesh["springLines"] = lines
        return mesh

    def _model_preview_section(self, parent, kind):
        body = self._section(parent, "実モデルプレビュー")
        self.inspector_preview_kind = kind
        # モデルは動かさず、カメラだけを動かす操作にする。
        # ドラッグで平行移動、ホイールで前後（かなり遠くまで引ける）。
        self.inspector_preview_canvas = tk.Canvas(
            body, height=240, bg="#17120f", highlightthickness=0,
            takefocus=True)
        self.inspector_preview_canvas.pack(fill=tk.X, pady=2)
        self.inspector_preview_label = None
        for sequence in ("<MouseWheel>", "<Button-4>", "<Button-5>"):
            self.inspector_preview_canvas.bind(
                sequence, self._on_inspector_preview_wheel)
        for button in (1, 2, 3):
            self.inspector_preview_canvas.bind(
                f"<Button-{button}>",
                self._on_inspector_preview_drag_start)
            self.inspector_preview_canvas.bind(
                f"<B{button}-Motion>",
                self._on_inspector_preview_drag)
            self.inspector_preview_canvas.bind(
                f"<ButtonRelease-{button}>",
                self._on_inspector_preview_drag_end)
        self.inspector_preview_canvas.bind(
            "<Configure>",
            lambda _event: self._update_inspector_model_preview())
        camera_row = ttk.Frame(body, style="Panel.TFrame")
        camera_row.pack(fill=tk.X, pady=2)
        ttk.Label(
            camera_row,
            text="ドラッグ: カメラ移動 / ホイール: 前後").pack(
                side=tk.LEFT)
        self.inspector_preview_zoom_label = ttk.Label(
            camera_row, text="")
        self.inspector_preview_zoom_label.pack(side=tk.LEFT, padx=6)
        ttk.Button(camera_row, text="カメラを戻す",
                   command=self._reset_inspector_preview_camera).pack(
                       side=tk.RIGHT)
        self.inspector_preview_status = ttk.Label(
            body, text=self._model_preview_status_text(kind),
            style="Muted.TLabel", wraplength=340)
        self.inspector_preview_status.pack(fill=tk.X)
        info = self._model_preview_info(kind)
        vrm_value = info["path"] if info["path"].lower().endswith(
            ".vrm") else info["sourcePath"]
        if vrm_value.lower().endswith(".vrm"):
            meta = self._vrm_metadata(self.resolve_path(vrm_value))
            if meta is not None:
                self._note(body, f"VRM: {meta['title'] or vrm_value} / "
                                 f"作者: {meta['author'] or '（不明）'} / "
                                 f"{meta['specVersion']}"
                                 + (f" / バージョン: {meta['version']}"
                                    if meta["version"] else ""))
                license_text = meta["license"] or meta["licenseUrl"]
                if license_text:
                    self._note(body, f"ライセンス表記: {license_text}")
                if meta["commercialUsage"] or meta["avatarPermission"]:
                    self._note(body, "商用利用: "
                                     f"{meta['commercialUsage'] or '（表記なし）'}"
                                     " / 利用者区分: "
                                     f"{meta['avatarPermission'] or '（表記なし）'}")
                self._note(body, f"埋め込みテクスチャ: "
                                 f"{meta['embeddedTextureCount']}件"
                                 f"（全{meta['textureCount']}件）。"
                                 "Scene表示では貼られません。")
                self._note(body, "利用条件はモデルごとのライセンス表記に"
                                 "従ってください。組み込む前に必ず"
                                 "確認してください。")
        animation_keys = [""] + list(info["animations"].keys())
        if self.inspector_preview_animation not in animation_keys:
            self.inspector_preview_animation = ""
        row = ttk.Frame(body, style="Panel.TFrame")
        row.pack(fill=tk.X, pady=2)
        ttk.Label(row, text="アニメーション").pack(side=tk.LEFT)
        combo = ttk.Combobox(
            row, values=["（なし）"] + animation_keys[1:],
            state="readonly", width=14)
        combo.set(self.inspector_preview_animation or "（なし）")
        combo.pack(side=tk.LEFT, padx=4)

        def on_animation_selected(_event):
            value = combo.get()
            self.inspector_preview_animation = \
                "" if value == "（なし）" else value
            self.inspector_preview_time = 0.0
            self._update_inspector_model_preview()
            self._schedule_pose_mesh_update()

        combo.bind("<<ComboboxSelected>>", on_animation_selected)
        play_button = ttk.Button(
            row, text="❚❚" if self.inspector_preview_playing else "▶ 再生")

        def toggle_play():
            self.inspector_preview_playing = \
                not self.inspector_preview_playing
            play_button.configure(
                text="❚❚" if self.inspector_preview_playing else "▶ 再生")

        play_button.configure(command=toggle_play)
        play_button.pack(side=tk.LEFT)
        duration = self._inspector_preview_duration(kind)
        self.inspector_preview_time_var = tk.DoubleVar(
            value=min(self.inspector_preview_time, duration))
        slider = ttk.Scale(
            body, from_=0.0, to=max(duration, 0.1),
            variable=self.inspector_preview_time_var,
            command=self._on_inspector_preview_time)
        slider.pack(fill=tk.X)
        button_row = ttk.Frame(body, style="Panel.TFrame")
        button_row.pack(fill=tk.X, pady=2)
        ttk.Button(button_row, text="実モデルを生成（プレビュー再生成）",
                   command=self._regenerate_inspector_preview).pack(
                       side=tk.LEFT)
        ttk.Button(button_row, text="生成を停止",
                   command=self.stop_model_generation).pack(
                       side=tk.LEFT, padx=4)
        self._note(body, "生成はこのモデルの分だけを順番に行います。"
                         "失敗した場合はConsoleに理由が出て、自動では"
                         "再試行しません。")
        self._update_inspector_model_preview()

    def _inspector_preview_duration(self, kind):
        info = self._model_preview_info(kind)
        animation = info["animations"].get(
            self.inspector_preview_animation, {})
        duration = animation.get("durationSeconds", 0.0)
        return duration if duration and duration > 0 else 2.0

    def _on_inspector_preview_time(self, value):
        self.inspector_preview_time = float(value)
        self._update_inspector_model_preview()
        self._schedule_pose_mesh_update()

    def _schedule_pose_mesh_update(self):
        """ポーズ付きメッシュの再生成を間引き、Sceneへ反映する。"""
        if self.pose_mesh_timer is not None:
            self.root.after_cancel(self.pose_mesh_timer)
            self.pose_mesh_timer = None
        elapsed = time.monotonic() - self.pose_mesh_last_request
        delay = 0 if elapsed >= 0.4 else int((0.4 - elapsed) * 1000)
        self.pose_mesh_timer = self.root.after(
            max(delay, 60), self._apply_pose_mesh_update)

    def _apply_pose_mesh_update(self):
        self.pose_mesh_timer = None
        self.pose_mesh_last_request = time.monotonic()
        kind = self.inspector_preview_kind
        # 生成を許可済みで失敗していないモデルだけ、ポーズ分を
        # 未実行キューへ置き換えて入れる。再生中の連続生成はしない。
        if kind is not None and self._generation_allowed(kind) and \
                not self.inspector_preview_playing and \
                self._generation_failure_key(kind) not in \
                self.model_generation_failed_kinds:
            quantized_time = round(self.inspector_preview_time * 10) / 10.0
            self._request_model_generation(
                kind, self.inspector_preview_animation, quantized_time,
                replace_pending=True)
        self.draw_preview()

    def _regenerate_inspector_preview(self):
        kind = self.inspector_preview_kind
        if kind is None:
            return
        # 明示操作なので、このモデルの失敗記録だけ消して再試行を許可する。
        # 他のモデルまで一斉に生成しない（連続起動の原因になるため）。
        self.model_generation_failed_kinds.discard(
            self._generation_failure_key(kind))
        self.model_preview_log_keys = {
            key for key in self.model_preview_log_keys
            if not key.startswith(("generation-not-requested",
                                   "generation-failed"))}
        quantized_time = round(self.inspector_preview_time * 10) / 10.0
        self._request_model_generation(
            kind, self.inspector_preview_animation, quantized_time)
        self._update_inspector_model_preview()
        self.draw_preview()

    def _reset_inspector_preview_camera(self):
        self.inspector_preview_zoom = 1.0
        self.inspector_preview_offset = [0.0, 0.0]
        self._update_inspector_model_preview()

    def _on_inspector_preview_wheel(self, event):
        # プレビュー領域内でのみ効く。かなり遠くまで引けるよう
        # 倍率の下限を小さくし、近づく側も従来以上に寄れる。
        delta = getattr(event, "delta", 0)
        if getattr(event, "num", None) == 4:
            delta = 120
        elif getattr(event, "num", None) == 5:
            delta = -120
        if delta == 0:
            return "break"
        steps = max(1.0, abs(delta) / 120.0)
        factor = (1.18 ** steps) if delta > 0 else (0.85 ** steps)
        self.inspector_preview_zoom = max(
            0.05, min(8.0, self.inspector_preview_zoom * factor))
        self._update_inspector_model_preview()
        return "break"

    def _on_inspector_preview_drag_start(self, event):
        if self.inspector_preview_canvas is not None:
            self.inspector_preview_canvas.focus_set()
        self.inspector_preview_drag_last = (event.x, event.y)

    def _on_inspector_preview_drag(self, event):
        if self.inspector_preview_drag_last is None:
            return
        dx = event.x - self.inspector_preview_drag_last[0]
        dy = event.y - self.inspector_preview_drag_last[1]
        self.inspector_preview_drag_last = (event.x, event.y)
        self.inspector_preview_offset[0] += dx
        self.inspector_preview_offset[1] += dy
        self._update_inspector_model_preview()

    def _on_inspector_preview_drag_end(self, _event):
        self.inspector_preview_drag_last = None

    def _update_inspector_model_preview(self):
        canvas = self.inspector_preview_canvas
        kind = self.inspector_preview_kind
        if canvas is None or kind is None:
            return
        try:
            if not canvas.winfo_exists():
                return
        except tk.TclError:
            return
        if self.inspector_preview_status is not None:
            try:
                self.inspector_preview_status.configure(
                    text=self._model_preview_status_text(kind))
            except tk.TclError:
                pass
        if self.inspector_preview_zoom_label is not None:
            try:
                self.inspector_preview_zoom_label.configure(
                    text=f"距離倍率 {1.0 / self.inspector_preview_zoom:.2f}x")
            except tk.TclError:
                pass
        quantized_time = round(self.inspector_preview_time * 10) / 10.0
        cache_path = self.ensure_model_preview(
            kind, 0, 20, self.inspector_preview_animation, quantized_time)
        target_height = 220 * self.inspector_preview_zoom
        image = self._load_model_preview_image(cache_path, target_height) \
            if cache_path is not None else None
        canvas.delete("all")
        width = max(100, canvas.winfo_width())
        height = max(100, canvas.winfo_height())
        center_x = width / 2 + self.inspector_preview_offset[0]
        center_y = height / 2 + self.inspector_preview_offset[1]
        if image is not None:
            canvas.create_image(center_x, center_y, image=image,
                                anchor=tk.CENTER)
            canvas.image = image
        else:
            canvas.create_text(center_x, center_y,
                               text="（仮形状で表示中）",
                               fill=COLORS["muted"],
                               font=("Yu Gothic UI", 10))
            canvas.image = None

    # ------------------------------------------------------------------
    # Sceneプレビュー
    # ------------------------------------------------------------------
    def _scene_transform(self):
        width = max(100, self.scene_canvas.winfo_width())
        height = max(100, self.scene_canvas.winfo_height())
        scale = min(width, height) / 78.0
        return width / 2, height / 2, scale

    def _world_to_scene(self, x, z):
        center_x, center_y, scale = self._scene_transform()
        return center_x + x * scale, center_y - z * scale

    def _scene_to_world(self, pixel_x, pixel_y):
        center_x, center_y, scale = self._scene_transform()
        return (pixel_x - center_x) / scale, (center_y - pixel_y) / scale

    def _ui_preview_transform(self):
        width = max(100, self.scene_canvas.winfo_width())
        height = max(100, self.scene_canvas.winfo_height())
        scale = min(width / 1280.0, height / 720.0)
        origin_x = (width - 1280.0 * scale) / 2
        origin_y = (height - 720.0 * scale) / 2
        return origin_x, origin_y, scale

    def _draw_ui_preview(self):
        canvas = self.scene_canvas
        canvas.delete("all")
        origin_x, origin_y, scale = self._ui_preview_transform()
        canvas.create_rectangle(
            origin_x, origin_y, origin_x + 1280 * scale,
            origin_y + 720 * scale, fill="#1c1512", outline="#7a6758")
        for key, label, rect, _accent in UI_ELEMENT_KEYS:
            element = self.config["ui"]["elements"][key]
            if not element["visible"]:
                continue
            x = origin_x + (rect[0] + element["offsetX"]) * scale
            y = origin_y + (rect[1] + element["offsetY"]) * scale
            width = rect[2] * element["scale"] * scale
            height = rect[3] * element["scale"] * scale
            base = element["baseColor"]
            accent = element["accentColor"]
            is_selected = key == self.selected_ui_element
            canvas.create_rectangle(
                x, y, x + width, y + height,
                fill="#%02x%02x%02x" % (base["red"], base["green"],
                                        base["blue"]),
                outline="#ffd166" if is_selected else
                "#%02x%02x%02x" % (accent["red"], accent["green"],
                                   accent["blue"]),
                width=3 if is_selected else 1)
            canvas.create_text(
                x + 6, y + 10, text=label, anchor=tk.W,
                fill="#ffffff" if is_selected else COLORS["muted"],
                font=("Yu Gothic UI", 9, "bold" if is_selected else "normal"))
        canvas.create_text(
            origin_x + 8, origin_y + 720 * scale - 12,
            text="UIレイアウト模式図（枠をドラッグで移動）", anchor=tk.W,
            fill=COLORS["muted"])
        self._draw_side_preview()

    def _draw_title_loading_preview(self):
        """タイトル／ロード画面のレイアウト模式図をScene欄へ描く。"""
        canvas = self.scene_canvas
        canvas.delete("all")
        origin_x, origin_y, scale = self._ui_preview_transform()
        title = self.config["title"]
        loading = self.config["loading"]

        def rect(x, y, rect_width, rect_height, **kwargs):
            return canvas.create_rectangle(
                origin_x + x * scale, origin_y + y * scale,
                origin_x + (x + rect_width) * scale,
                origin_y + (y + rect_height) * scale, **kwargs)

        def text(x, y, value, **kwargs):
            kwargs.setdefault("fill", "#ffffff")
            kwargs.setdefault("font", ("Yu Gothic UI", 10, "bold"))
            return canvas.create_text(
                origin_x + x * scale, origin_y + y * scale,
                text=value, **kwargs)

        rect(0, 0, 1280, 720, fill="#17100e", outline="#7a6758")
        # 3D背景と粒子を模式化する。
        rect(0, 430, 1280, 290, fill="#241916", outline="")
        canvas.create_oval(origin_x + 590 * scale, origin_y + 330 * scale,
                           origin_x + 690 * scale, origin_y + 470 * scale,
                           fill="#3a2b24", outline="#00cdb4")
        particle_count = int(title["particleCount"])
        for index in range(min(particle_count, 80)):
            px = (index * 173) % 1280
            py = (index * 97) % 620
            canvas.create_oval(origin_x + px * scale, origin_y + py * scale,
                               origin_x + (px + 4) * scale,
                               origin_y + (py + 4) * scale,
                               fill="#ffcd46", outline="")
        # ロゴ枠。実画像はゲーム側で表示し、ここでは位置と大きさを見る。
        logo_width = 760 * title["logoScale"]
        logo_height = logo_width * 0.52
        logo_x = 640 + title["logoOffsetX"] - logo_width / 2
        logo_y = 235 + title["logoOffsetY"] - logo_height / 2
        rect(logo_x, logo_y, logo_width, logo_height,
             fill="#2a0f12", outline="#ffcd46", width=2)
        text(640 + title["logoOffsetX"], 235 + title["logoOffsetY"],
             "THROALL'IN", fill="#ff2d2d",
             font=("Yu Gothic UI", max(10, int(34 * scale * title["logoScale"])),
                   "bold"))
        text(640 + title["logoOffsetX"], logo_y + logo_height + 18,
             title["logoPath"] or "(埋め込みロゴ)", fill=COLORS["muted"],
             font=("Yu Gothic UI", 8))
        if self.selected_node == "title":
            menu_x = 640 + title["menuOffsetX"]
            menu_y = 468 + title["menuOffsetY"]
            for index, label in enumerate(("START", "CONTROLS")):
                selected = index == 0
                rect(menu_x - 235, menu_y + index * 80, 470, 62,
                     fill="#2e0e10" if selected else "#17100e",
                     outline="#ffcd46" if selected else "#008578", width=2)
                color = title["menuSelectedColor"] if selected \
                    else title["menuColor"]
                text(menu_x, menu_y + index * 80 + 31, label,
                     fill="#%02x%02x%02x" % (color["red"], color["green"],
                                             color["blue"]),
                     font=("Yu Gothic UI",
                           max(9, int(18 * scale * title["menuTextScale"])),
                           "bold"))
            text(640, 690,
                 f"起動 {title['introSeconds']:.1f}秒 / "
                 f"遷移 {title['transitionSeconds']:.2f}秒 / "
                 f"粒子 {particle_count} / "
                 f"RUSH {int(title['rushWaveCount'])}WAVE "
                 f"{title['rushTimeLimitSeconds']:.0f}秒 "
                 f"x{title['rushScoreScale']:.1f}",
                 fill=COLORS["muted"], font=("Yu Gothic UI", 9))
        else:
            text(640, 310, "NORMAL MODE / RUSH MODE", fill="#ffcd46")
            canvas.create_oval(origin_x + 596 * scale, origin_y + 348 * scale,
                               origin_x + 684 * scale, origin_y + 436 * scale,
                               fill="#ffcd46", outline="#fff0a0")
            bar_width = 640 * loading["progressWidthScale"]
            bar_height = max(4.0, 16 * loading["progressHeightScale"])
            bar_x = 640 + loading["progressOffsetX"] - bar_width / 2
            bar_y = 528 + loading["progressOffsetY"]
            color = loading["progressColor"]
            hex_color = "#%02x%02x%02x" % (color["red"], color["green"],
                                           color["blue"])
            rect(bar_x, bar_y, bar_width, bar_height,
                 fill="#2c211c", outline="#7a6758")
            rect(bar_x, bar_y, bar_width * 0.65, bar_height,
                 fill=hex_color, outline="")
            text(640 + loading["progressOffsetX"], bar_y + bar_height + 24,
                 "NOW LOADING 65%", font=("Yu Gothic UI", 11, "bold"))
            if loading["showTips"]:
                text(640, 690, "TIP : SHOOT THE COIN AT ITS PEAK",
                     fill=COLORS["muted"], font=("Yu Gothic UI", 9))
        text(12, 18, "Titleプレビュー" if self.selected_node == "title"
             else "Loadingプレビュー", anchor=tk.W, fill=COLORS["muted"],
             font=("Yu Gothic UI", 9, "bold"))
        self._draw_side_preview()

    def _scene_signature(self):
        return (
            id(self.config), self._config_revision, self.selected_node,
            self.selected_obstacle, self.selected_spawn_index,
            self.selected_enemy_type, self.selected_ui_element,
            self.scene_view_mode, self.scene_quality,
            self.scene_show_real_models,
            round(self.scene_orbit_yaw, 4), round(self.scene_orbit_pitch, 4),
            round(self.scene_orbit_distance, 2),
            tuple(round(v, 3) for v in self.scene_orbit_target),
            self.scene_canvas.winfo_width(),
            self.scene_canvas.winfo_height(),
            self.side_canvas.winfo_width(), self.side_canvas.winfo_height(),
            round(self.preview_phase, 3),
            len(self.model_meshes), len(self.model_preview_images),
            tuple(sorted(self.model_generation_enabled)),
            self.inspector_preview_kind, self.inspector_preview_animation,
            round(self.inspector_preview_time, 2),
            self.scene_drag_mode is not None,
            tuple(sorted(self.spring_selected_index.items())),
        )

    def draw_preview(self, force=False):
        """Scene再描画を依頼する。連打・ドラッグ時は間引く。"""
        if not hasattr(self, "scene_canvas"):
            return
        if not force and self._scene_signature() == \
                self._last_scene_signature:
            return
        dragging = self.scene_drag_mode is not None or \
            self.drag_target is not None
        interval = 1 / 30 if dragging else 1 / 60
        elapsed = time.monotonic() - self._last_scene_draw_at
        if not force and elapsed < interval:
            self._scene_redraw_pending_force = \
                self._scene_redraw_pending_force or force
            if self._scene_redraw_timer is None:
                delay = max(1, int((interval - elapsed) * 1000))
                self._scene_redraw_timer = self.root.after(
                    delay, self._flush_scene_redraw)
            return
        self._draw_preview_now()

    def _flush_scene_redraw(self):
        self._scene_redraw_timer = None
        force = self._scene_redraw_pending_force
        self._scene_redraw_pending_force = False
        self.draw_preview(force=force)

    def _draw_preview_now(self):
        if not hasattr(self, "scene_canvas"):
            return
        if self._scene_redraw_timer is not None:
            self.root.after_cancel(self._scene_redraw_timer)
            self._scene_redraw_timer = None
        started = time.perf_counter()
        self._scene_model_polygon_count = 0
        if self.selected_node == "ui":
            self._draw_ui_preview()
        elif self.selected_node in ("title", "loading"):
            self._draw_title_loading_preview()
        elif self.scene_view_mode == "3d":
            self._draw_preview_3d()
            self._draw_side_preview()
        else:
            self._draw_preview_2d()
        self.scene_draw_stats = {
            "milliseconds": (time.perf_counter() - started) * 1000,
            "modelPolygons": self._scene_model_polygon_count,
            "primitives": len(self.scene_canvas.find_all()),
        }
        self._last_scene_draw_at = time.monotonic()
        self._last_scene_signature = self._scene_signature()

    def _draw_preview_2d(self):
        canvas = self.scene_canvas
        canvas.delete("all")
        width = max(100, canvas.winfo_width())
        height = max(100, canvas.winfo_height())
        _cx, _cy, scale = self._scene_transform()

        # グリッドと軸。
        for grid in range(-35, 36, 5):
            x1, y1 = self._world_to_scene(grid, -35)
            x2, y2 = self._world_to_scene(grid, 35)
            canvas.create_line(x1, y1, x2, y2, fill="#2c313a")
            x1, y1 = self._world_to_scene(-35, grid)
            x2, y2 = self._world_to_scene(35, grid)
            canvas.create_line(x1, y1, x2, y2, fill="#2c313a")
        x1, y1 = self._world_to_scene(-36, 0)
        x2, y2 = self._world_to_scene(36, 0)
        canvas.create_line(x1, y1, x2, y2, fill="#8a3b3b", width=2)
        x1, y1 = self._world_to_scene(0, -36)
        x2, y2 = self._world_to_scene(0, 36)
        canvas.create_line(x1, y1, x2, y2, fill="#3b5f8a", width=2)
        canvas.create_text(width - 18, height / 2 - 10, text="X", fill="#ff8a8a")
        canvas.create_text(width / 2 + 12, 14, text="Z", fill="#8ab8ff")

        arena = self.config["arena"]
        floor = arena["floorColor"]
        wall = arena["wallColor"]
        x1, y1 = self._world_to_scene(-34, 34)
        x2, y2 = self._world_to_scene(34, -34)
        canvas.create_rectangle(
            x1, y1, x2, y2,
            fill="#%02x%02x%02x" % (floor["red"], floor["green"], floor["blue"]),
            outline="#%02x%02x%02x" % (wall["red"], wall["green"], wall["blue"]),
            width=3)

        # 固定レイアウトの模式図（編集不可）。高さはラベルで示す。
        fixed_layout = (
            (-9, -8, 9, 12, "#4a3a30", "基壇 h1.2"),
            (-3, 0, 3, 6, "#6e2a20", "反応炉"),
            (20, -18, 31, 18, "#3d4a4a", "東通路 h2.4"),
            (-31, -2, -21, 20, "#41483c", "西ドック h1.6"),
            (-18, 24, 18, 34, "#52302a", "炉前 h0.8"),
            (-12, -34, 12, -28, "#45403a", "南搬入口"),
            (-14, 1.8, 14, 3.4, "#5a4a3a", "配管橋"),
        )
        for min_x, min_z, max_x, max_z, fill, label in fixed_layout:
            fx1, fy1 = self._world_to_scene(min_x, max_z)
            fx2, fy2 = self._world_to_scene(max_x, min_z)
            canvas.create_rectangle(fx1, fy1, fx2, fy2, fill=fill,
                                    outline="#8a6a55", width=1)
            canvas.create_text((fx1 + fx2) / 2, (fy1 + fy2) / 2,
                               text=label, fill="#e8d8c8",
                               font=("Yu Gothic UI", 8))
        for min_x, min_z, max_x, max_z in (
                (-3.5, -14, 3.5, -8), (-3.5, 12, 3.5, 18),
                (-15, 0, -9, 6), (9, -4, 15, 2),
                (22, -25, 29, -18), (22, 18, 29, 25),
                (-29, -9, -23, -2), (-21, 8, -15, 14),
                (-5, 18, 5, 24)):
            fx1, fy1 = self._world_to_scene(min_x, max_z)
            fx2, fy2 = self._world_to_scene(max_x, min_z)
            canvas.create_rectangle(fx1, fy1, fx2, fy2, fill="#55483c",
                                    outline="#a8845f", dash=(3, 2))

        for kind, fill in (("pillars", "#7a6758"), ("covers", "#57463c")):
            for index, item in enumerate(arena[kind]):
                px1, py1 = self._world_to_scene(
                    item["x"] - item["halfWidth"], item["z"] + item["halfDepth"])
                px2, py2 = self._world_to_scene(
                    item["x"] + item["halfWidth"], item["z"] - item["halfDepth"])
                is_selected = self.selected_obstacle == (kind, index) and \
                    self.selected_node == "arena"
                canvas.create_rectangle(
                    px1, py1, px2, py2, fill=fill,
                    outline="#ffd166" if is_selected else "#222222",
                    width=3 if is_selected else 1)

        for index, point in enumerate(self.config["spawnPoints"]):
            px, py = self._world_to_scene(point["x"], point["z"])
            is_selected = index == self.selected_spawn_index and \
                self.selected_node == "spawn"
            radius = 8 if is_selected else 6
            canvas.create_oval(px - radius, py - radius, px + radius,
                               py + radius, fill="#ff5238",
                               outline="#ffd166" if is_selected else "#222222",
                               width=2)
            canvas.create_text(px, py - 14, text=str(index + 1),
                               fill="#ffc4b0", font=("Yu Gothic UI", 8))

        # プレイヤー、敵5種、銃、コイン、カメラの模式表示。
        player_scale = self.config["player"]["scale"] / 0.024
        px, py = self._world_to_scene(0, -16)
        radius = max(4.0, 9.0 * player_scale)
        canvas.create_oval(px - radius, py - radius, px + radius, py + radius,
                           fill="#00cdb4", outline="#ffffff")
        canvas.create_text(px, py + radius + 10, text="Player", fill="#c8fff2")
        for label, ex, ez, type_key in (
                ("Melee", 6, 6, "melee"), ("Shooter", -6, 8, "shooter"),
                ("Heavy", 0, 14, "heavy"), ("Shield", 11, 9, "shield"),
                ("Boss", -11, 20, "boss")):
            ex_px, ez_py = self._world_to_scene(ex, ez)
            base_scale = {"melee": 0.024, "shooter": 0.025,
                          "heavy": 0.037, "shield": 0.024,
                          "boss": 0.037}[type_key]
            enemy_radius = max(4.0, 9.0 *
                               self.config["enemy"]["types"][type_key]["scale"]
                               / base_scale)
            canvas.create_oval(ex_px - enemy_radius, ez_py - enemy_radius,
                               ex_px + enemy_radius, ez_py + enemy_radius,
                               fill="#ff6b6b", outline="#ffffff")
            canvas.create_text(ex_px, ez_py + enemy_radius + 10, text=label,
                               fill="#ffc4c4", font=("Yu Gothic UI", 8))

        gun_offset = self.config["gun"]["offset"]
        gx, gy = self._world_to_scene(0.38 + gun_offset["x"],
                                      -16 + 0.38 + gun_offset["z"])
        canvas.create_rectangle(gx - 5, gy - 5, gx + 5, gy + 5,
                                fill="#ffd166", outline="#ffffff")
        canvas.create_text(gx + 22, gy, text="Gun", fill="#ffe1a8",
                           font=("Yu Gothic UI", 8))
        throw = self.config["coin"]["throwOffset"]
        coin_x, coin_y = self._world_to_scene(throw["x"], -16 + throw["z"])
        coin_radius = max(3.0, self.config["coin"]["radius"] * scale)
        pulse = 1.0 + 0.15 * math.sin(self.preview_phase * 4.0)
        canvas.create_oval(coin_x - coin_radius * pulse,
                           coin_y - coin_radius * pulse,
                           coin_x + coin_radius * pulse,
                           coin_y + coin_radius * pulse,
                           fill="#ffbf46", outline="#ffffff")
        canvas.create_text(coin_x + 24, coin_y, text="Coin", fill="#ffe1a8",
                           font=("Yu Gothic UI", 8))

        camera_distance = self.config["camera"]["normalDistance"]
        camera_side = self.config["camera"]["normalSideOffset"]
        cam_x, cam_y = self._world_to_scene(camera_side, -16 - camera_distance)
        canvas.create_polygon(cam_x, cam_y - 8, cam_x - 7, cam_y + 7,
                              cam_x + 7, cam_y + 7, fill="#7dd87d",
                              outline="#ffffff")
        canvas.create_line(cam_x, cam_y, px, py, fill="#7dd87d", dash=(4, 3))
        canvas.create_text(cam_x + 30, cam_y, text="Camera", fill="#c8f2c8",
                           font=("Yu Gothic UI", 8))

        # 選択対象のギズモ風マーカー。
        gizmo = {
            "player": (0, -16), "gun": (0.38 + gun_offset["x"],
                                         -16 + 0.38 + gun_offset["z"]),
            "coin": (throw["x"], -16 + throw["z"]),
            "camera": (camera_side, -16 - camera_distance),
        }.get(self.selected_node)
        if gizmo is not None:
            gx, gy = self._world_to_scene(*gizmo)
            canvas.create_line(gx - 18, gy, gx + 18, gy, fill="#ff5555", width=2)
            canvas.create_line(gx, gy - 18, gx, gy + 18, fill="#55ff88", width=2)
            canvas.create_oval(gx - 4, gy - 4, gx + 4, gy + 4,
                               outline="#ffffff", width=2)

        self._draw_side_preview()

    # ------------------------------------------------------------------
    # Scene 3Dビュー（ソフトウェア描画）
    # ------------------------------------------------------------------
    def _on_scene_quality_changed(self):
        self.scene_quality = {"軽量": "light", "標準": "standard",
                              "詳細": "detail"}.get(
                                  self.scene_quality_var.get(), "standard")
        self.scene_show_real_models = bool(
            self.scene_real_models_var.get())
        self.editor_settings["sceneQuality"] = self.scene_quality
        self.editor_settings["sceneShowRealModels"] = \
            self.scene_show_real_models
        self.save_editor_settings()
        self.draw_preview(force=True)

    def toggle_scene_view(self):
        self.scene_view_mode = "2d" if self.scene_view_mode == "3d" else "3d"
        if self.scene_view_mode == "3d":
            self.scene_header_label.configure(
                text="Scene 3D（ドラッグ: 回転 / 右・中ドラッグ: パン / "
                     "ホイール: 前後 / F: フォーカス / Home: カメラを戻す）")
            self.scene_view_button.configure(text="2D上面図")
        else:
            self.scene_header_label.configure(
                text="Scene 2D上面図（クリック選択／ドラッグ移動）")
            self.scene_view_button.configure(text="3D表示")
        self.draw_preview()

    def reset_scene_view(self):
        self.scene_orbit_yaw = 0.62
        self.scene_orbit_pitch = 0.58
        self.scene_orbit_distance = 64.0
        self.scene_orbit_target = [0.0, 1.0, 0.0]
        self.draw_preview()

    def focus_scene_selection(self):
        pick = self._current_scene_pick()
        if pick is None:
            self.reset_scene_view()
            return
        position = self._scene_pick_position(pick)
        self.scene_orbit_target = [position[0], max(0.8, position[1]),
                                   position[2]]
        self.scene_orbit_distance = 16.0 if pick[0] in (
            "pillars", "covers") else 11.0
        self.draw_preview()

    @staticmethod
    def _rgb_hex(color):
        if isinstance(color, str):
            return color
        return "#%02x%02x%02x" % tuple(
            max(0, min(255, int(round(value)))) for value in color)

    _shade_cache = {}

    @classmethod
    def _shade_rgb(cls, color, factor):
        if isinstance(color, str):
            color = tuple(int(color[i:i + 2], 16) for i in (1, 3, 5))
        key = (tuple(round(value) for value in color), round(factor, 2))
        cached = cls._shade_cache.get(key)
        if cached is None:
            cached = cls._rgb_hex(tuple(value * factor for value in color))
            if len(cls._shade_cache) > 4096:
                cls._shade_cache.clear()
            cls._shade_cache[key] = cached
        return cached

    def _scene_camera_basis(self):
        yaw = self.scene_orbit_yaw
        pitch = self.scene_orbit_pitch
        offset = (math.sin(yaw) * math.cos(pitch), math.sin(pitch),
                  -math.cos(yaw) * math.cos(pitch))
        target = tuple(self.scene_orbit_target)
        camera = tuple(target[i] + offset[i] * self.scene_orbit_distance
                       for i in range(3))
        forward = tuple(-value for value in offset)
        # ゲーム座標（X右・Y上・Z奥）に合わせ、画面右方向を求める。
        right = (forward[2], 0.0, -forward[0])
        length = math.hypot(right[0], right[2]) or 1.0
        right = (right[0] / length, 0.0, right[2] / length)
        up = (forward[1] * right[2] - forward[2] * right[1],
              forward[2] * right[0] - forward[0] * right[2],
              forward[0] * right[1] - forward[1] * right[0])
        return camera, right, up, forward

    def _project_3d(self, point, basis, width, height):
        camera, right, up, forward = basis
        rel_x = point[0] - camera[0]
        rel_y = point[1] - camera[1]
        rel_z = point[2] - camera[2]
        depth = rel_x * forward[0] + rel_y * forward[1] + \
            rel_z * forward[2]
        if depth < 0.8:
            return None
        scale = height * 0.92 / depth
        x = width / 2 + (rel_x * right[0] + rel_y * right[1] +
                         rel_z * right[2]) * scale
        y = height / 2 - (rel_x * up[0] + rel_y * up[1] +
                          rel_z * up[2]) * scale
        return x, y, depth

    def _add_poly_3d(self, primitives, points, color, basis, width, height,
                     outline="", line_width=1, pick=None, shade=True):
        projected = [self._project_3d(point, basis, width, height)
                     for point in points]
        if any(item is None for item in projected):
            return
        coords = []
        for item in projected:
            coords.extend((item[0], item[1]))
        depth = sum(item[2] for item in projected) / len(projected)
        fill = color
        if shade and len(points) >= 3:
            a = tuple(points[1][i] - points[0][i] for i in range(3))
            b = tuple(points[2][i] - points[0][i] for i in range(3))
            normal = (a[1] * b[2] - a[2] * b[1],
                      a[2] * b[0] - a[0] * b[2],
                      a[0] * b[1] - a[1] * b[0])
            length = math.sqrt(sum(value * value for value in normal)) or 1.0
            light = (-0.35, 0.82, -0.45)
            diffuse = abs(sum(normal[i] / length * light[i]
                              for i in range(3)))
            fill = self._shade_rgb(color, 0.48 + 0.58 * diffuse)
        else:
            fill = self._rgb_hex(color)
        primitives.append((depth, "poly", coords, fill, outline, line_width, ""))
        if pick is not None:
            self.scene_pick_items.append((depth, coords, pick))

    def _add_line_3d(self, primitives, start, end, color, basis, width,
                     height, line_width=1):
        first = self._project_3d(start, basis, width, height)
        second = self._project_3d(end, basis, width, height)
        if first is None or second is None:
            return
        primitives.append(((first[2] + second[2]) / 2, "line",
                           [first[0], first[1], second[0], second[1]],
                           self._rgb_hex(color), "", line_width, ""))

    def _add_text_3d(self, primitives, point, text, color, basis, width,
                     height):
        projected = self._project_3d(point, basis, width, height)
        if projected is not None:
            primitives.append((projected[2] - 0.01, "text",
                               [projected[0], projected[1]],
                               self._rgb_hex(color), "", 1, text))

    def _add_box_3d(self, primitives, center, size, color, basis, width,
                    height, pick=None, outline="", yaw=0.0):
        hx, hy, hz = size[0] / 2, size[1] / 2, size[2] / 2
        corners = []
        cos_yaw, sin_yaw = math.cos(yaw), math.sin(yaw)
        for x, y, z in ((-hx, -hy, -hz), (hx, -hy, -hz), (hx, hy, -hz),
                        (-hx, hy, -hz), (-hx, -hy, hz), (hx, -hy, hz),
                        (hx, hy, hz), (-hx, hy, hz)):
            corners.append((center[0] + x * cos_yaw + z * sin_yaw,
                            center[1] + y,
                            center[2] - x * sin_yaw + z * cos_yaw))
        faces = ((0, 1, 2, 3), (5, 4, 7, 6), (4, 0, 3, 7),
                 (1, 5, 6, 2), (3, 2, 6, 7), (4, 5, 1, 0))
        for face in faces:
            self._add_poly_3d(primitives, [corners[i] for i in face], color,
                              basis, width, height, outline, 1, pick)

    def _add_capsule_3d(self, primitives, base, radius, body_height, color,
                        basis, width, height, pick=None):
        segments = 10
        bottom = []
        top = []
        for index in range(segments):
            angle = index * math.tau / segments
            x = base[0] + math.cos(angle) * radius
            z = base[2] + math.sin(angle) * radius
            bottom.append((x, base[1] + radius * 0.55, z))
            top.append((x, base[1] + body_height - radius * 0.55, z))
        for index in range(segments):
            next_index = (index + 1) % segments
            self._add_poly_3d(
                primitives,
                [bottom[index], bottom[next_index], top[next_index], top[index]],
                color, basis, width, height, "", 1, pick)
        self._add_poly_3d(primitives, top, color, basis, width, height,
                          "", 1, pick)
        # 向きが分かるよう前方（+Z）へ小さな鼻を付ける。
        nose_y = base[1] + body_height * 0.72
        self._add_poly_3d(
            primitives,
            [(base[0] - radius * 0.45, nose_y, base[2] + radius * 0.75),
             (base[0] + radius * 0.45, nose_y, base[2] + radius * 0.75),
             (base[0], nose_y + radius * 0.25,
              base[2] + radius * 1.65)],
            (255, 255, 255), basis, width, height, "", 1, pick, shade=False)

    def _player_scene_position(self):
        offset = self.config["player"]["offset"]
        # 開始位置は南搬入口の前（固定レイアウト）。
        return (offset["x"], offset["y"], -16.0 + offset["z"])

    def _enemy_scene_position(self, type_key):
        bases = {"melee": (5.5, 1.2, -4.0), "shooter": (-5.5, 1.2, 9.0),
                 "heavy": (0.0, 0.0, 20.0), "shield": (11.0, 1.2, 9.0),
                 "boss": (-11.0, 0.0, 20.0)}
        base = bases[type_key]
        offset = self.config["enemy"]["types"][type_key]["offset"]
        return (base[0] + offset["x"], base[1] + offset["y"],
                base[2] + offset["z"])

    def _current_scene_pick(self):
        mapping = {"player": ("player",), "gun": ("gun",), "coin": ("coin",),
                   "camera": ("camera",),
                   "enemy": ("enemy", self.selected_enemy_type)}
        if self.selected_node in mapping:
            return mapping[self.selected_node]
        if self.selected_node == "arena":
            return self.selected_obstacle
        if self.selected_node == "spawn":
            return ("spawn", self.selected_spawn_index)
        return None

    def _scene_pick_position(self, pick):
        player = self._player_scene_position()
        if pick[0] == "player":
            return player
        if pick[0] == "enemy":
            return self._enemy_scene_position(pick[1])
        if pick[0] == "gun":
            offset = self.config["gun"]["offset"]
            return (player[0] + 0.38 + offset["x"],
                    player[1] + 1.44 + offset["y"],
                    player[2] + 0.38 + offset["z"])
        if pick[0] == "coin":
            throw = self.config["coin"]["throwOffset"]
            return (player[0] + throw["x"], player[1] + throw["y"],
                    player[2] + throw["z"])
        if pick[0] == "camera":
            camera = self.config["camera"]
            return (player[0] + camera["normalSideOffset"],
                    player[1] + camera["normalHeight"] + 1.7,
                    player[2] - camera["normalDistance"])
        if pick[0] in ("pillars", "covers"):
            item = self.config["arena"][pick[0]][pick[1]]
            return (item["x"], item["height"], item["z"])
        if pick[0] == "spawn":
            point = self.config["spawnPoints"][pick[1]]
            return (point["x"], point["y"], point["z"])
        return (0.0, 0.0, 0.0)

    def _apply_scene_pick_position(self, pick, position):
        x = max(-34.0, min(34.0, position[0]))
        y = max(0.0, min(24.0, position[1]))
        z = max(-34.0, min(34.0, position[2]))
        player = self._player_scene_position()
        if pick[0] == "player":
            self.config["player"]["offset"] = {"x": x, "y": y, "z": z}
        elif pick[0] == "enemy":
            bases = {"melee": (6.0, 0.0, 6.0),
                     "shooter": (-6.0, 0.0, 8.0), "heavy": (0.0, 0.0, 14.0),
                     "shield": (11.0, 1.2, 9.0),
                     "boss": (-11.0, 0.0, 20.0)}
            base = bases[pick[1]]
            self.config["enemy"]["types"][pick[1]]["offset"] = {
                "x": x - base[0], "y": y - base[1], "z": z - base[2]}
        elif pick[0] == "gun":
            self.config["gun"]["offset"] = {
                "x": x - player[0] - 0.38, "y": y - player[1] - 1.44,
                "z": z - player[2] - 0.38}
        elif pick[0] == "coin":
            self.config["coin"]["throwOffset"] = {
                "x": x - player[0], "y": y - player[1], "z": z - player[2]}
        elif pick[0] == "camera":
            camera = self.config["camera"]
            camera["normalSideOffset"] = x - player[0]
            camera["normalHeight"] = max(0.0, y - player[1] - 1.7)
            camera["normalDistance"] = max(2.0, player[2] - z)
        elif pick[0] in ("pillars", "covers"):
            item = self.config["arena"][pick[0]][pick[1]]
            item["x"], item["z"] = x, z
            item["height"] = max(0.2, y)
        elif pick[0] == "spawn":
            point = self.config["spawnPoints"][pick[1]]
            point["x"], point["y"], point["z"] = x, y, z
        self.mark_dirty()

    def _draw_preview_3d(self):
        canvas = self.scene_canvas
        canvas.delete("all")
        width = max(100, canvas.winfo_width())
        height = max(100, canvas.winfo_height())
        # 空のグラデーション。
        for index in range(12):
            factor = index / 11
            color = self._rgb_hex((18 + 10 * factor, 24 + 12 * factor,
                                   42 + 18 * factor))
            canvas.create_rectangle(0, height * index / 12, width,
                                    height * (index + 1) / 12,
                                    fill=color, outline="")
        basis = self._scene_camera_basis()
        primitives = []
        self.scene_pick_items = []
        # 実モデルの合計ポリゴン予算。選択中を詳しく、他は粗くする。
        total_budget = {"light": 1200, "standard": 2400,
                        "detail": 6000}.get(self.scene_quality, 2400)
        if self.scene_drag_mode is not None or self.drag_target is not None:
            total_budget = int(total_budget * 0.35)
        if self.scene_orbit_distance > 50:
            total_budget = int(total_budget * 0.6)
        weights = {"player": 1.0, "melee": 1.0, "shooter": 1.0,
                   "heavy": 1.0, "shield": 1.0, "boss": 1.0,
                   "gun": 0.5}
        selected_key = {"player": "player", "gun": "gun"}.get(
            self.selected_node)
        if self.selected_node == "enemy" or \
                self.selected_node.startswith("enemy:"):
            selected_key = self.selected_enemy_type
        if selected_key in weights:
            weights[selected_key] = 3.0
        weight_total = sum(weights.values())
        self._scene_model_budgets = {
            key: max(120, int(total_budget * weight / weight_total))
            for key, weight in weights.items()}
        arena = self.config["arena"]
        floor = arena["floorColor"]
        floor_rgb = (floor["red"], floor["green"], floor["blue"])
        wall = arena["wallColor"]
        wall_rgb = (wall["red"], wall["green"], wall["blue"])
        cyan = arena["neonCyanColor"]
        cyan_rgb = (cyan["red"], cyan["green"], cyan["blue"])
        magenta = arena["neonMagentaColor"]
        magenta_rgb = (magenta["red"], magenta["green"], magenta["blue"])

        # 床パネル（市松）とグリッド、中央サークル。
        panel = 8.5
        for ix in range(8):
            for iz in range(8):
                x = -34 + ix * panel
                z = -34 + iz * panel
                shade = 1.08 if (ix + iz) % 2 else 0.88
                self._add_poly_3d(
                    primitives,
                    [(x, 0, z), (x + panel, 0, z),
                     (x + panel, 0, z + panel), (x, 0, z + panel)],
                    tuple(value * shade for value in floor_rgb),
                    basis, width, height)
        for grid in range(-35, 36, 5):
            self._add_line_3d(primitives, (grid, 0.02, -34),
                              (grid, 0.02, 34), (58, 68, 88),
                              basis, width, height)
            self._add_line_3d(primitives, (-34, 0.02, grid),
                              (34, 0.02, grid), (58, 68, 88),
                              basis, width, height)
        for radius, color in ((7.0, cyan_rgb), (3.5, magenta_rgb)):
            points = [(math.cos(i * math.tau / 40) * radius, 0.04,
                       math.sin(i * math.tau / 40) * radius)
                      for i in range(41)]
            for first, second in zip(points, points[1:]):
                self._add_line_3d(primitives, first, second, color,
                                  basis, width, height, 2)
        # 世界軸。
        self._add_line_3d(primitives, (-36, 0.05, 0), (36, 0.05, 0),
                          (255, 85, 85), basis, width, height, 2)
        self._add_line_3d(primitives, (0, 0.05, -36), (0, 0.05, 36),
                          (85, 140, 255), basis, width, height, 2)
        self._add_line_3d(primitives, (0, 0, 0), (0, 8, 0),
                          (85, 255, 140), basis, width, height, 2)

        # 境界壁とネオン帯。
        for center, size in (((0, 2, 34), (68.8, 4, 0.8)),
                             ((0, 2, -34), (68.8, 4, 0.8)),
                             ((-34, 2, 0), (0.8, 4, 68.8)),
                             ((34, 2, 0), (0.8, 4, 68.8))):
            self._add_box_3d(primitives, center, size, wall_rgb,
                             basis, width, height)
        for y, color in ((3.55, cyan_rgb), (0.55, magenta_rgb)):
            corners = [(-34, y, -34), (34, y, -34), (34, y, 34),
                       (-34, y, 34), (-34, y, -34)]
            for first, second in zip(corners, corners[1:]):
                self._add_line_3d(primitives, first, second, color,
                                  basis, width, height, 3)

        # 固定レイアウトの模式図（編集不可）。ゲーム側と同じ配置。
        fixed_boxes = (
            ((0, 0.6, 2), (18, 1.2, 20), (96, 74, 60)),      # 中央基壇
            ((0, 4.7, 3), (6, 7, 6), (120, 52, 40)),         # 反応炉
            ((25.5, 2.26, 0), (11, 0.28, 36), (70, 96, 96)),  # 東通路
            ((-26, 0.8, 9), (10, 1.6, 22), (82, 92, 74)),    # 西ドック
            ((-26.4, 3.4, 14), (4.4, 3.6, 4.4), (104, 96, 84)),  # タンク
            ((0, 0.4, 29), (36, 0.8, 10), (104, 62, 52)),    # 炉前広場
            ((-6.5, 3.9, 31.5), (3, 6.2, 5), (96, 74, 60)),  # 炉門柱
            ((6.5, 3.9, 31.5), (3, 6.2, 5), (96, 74, 60)),
            ((0, 6.75, 31.5), (16, 1.1, 4.2), (80, 62, 52)),  # 炉門楣
            ((0, 0.225, -31), (24, 0.45, 6), (88, 80, 72)),   # 南搬入口
            ((0, 5.93, 2.6), (28, 0.25, 1.6), (104, 84, 64)),  # 配管橋
            ((-17.5, 1.3, -18.25), (5, 2.6, 3.5), (84, 72, 62)),
            ((15.5, 1.3, -21.25), (5, 2.6, 3.5), (84, 72, 62)),
            ((-15.5, 1.4, 21.75), (5, 2.8, 3.5), (84, 72, 62)),
            ((15.5, 1.4, 21.75), (5, 2.8, 3.5), (84, 72, 62)),
        )
        for center, size, color in fixed_boxes:
            self._add_box_3d(primitives, center, size, color,
                             basis, width, height)
        # スロープは斜面として描く。
        fixed_ramps = (
            (-3.5, -14, 3.5, -8, 0.0, 1.2, 0), (-3.5, 12, 3.5, 18, 1.2, 0.0, 0),
            (-15, 0, -9, 6, 0.0, 1.2, 1), (9, -4, 15, 2, 1.2, 0.0, 1),
            (22, -25, 29, -18, 0.0, 2.4, 0), (22, 18, 29, 25, 2.4, 0.0, 0),
            (-29, -9, -23, -2, 0.0, 1.6, 0), (-21, 8, -15, 14, 1.6, 0.0, 1),
            (-5, 18, 5, 24, 0.0, 0.8, 0),
        )
        for min_x, min_z, max_x, max_z, h_min, h_max, axis in fixed_ramps:
            if axis == 0:
                points = [(min_x, h_min, min_z), (max_x, h_min, min_z),
                          (max_x, h_max, max_z), (min_x, h_max, max_z)]
            else:
                points = [(min_x, h_min, min_z), (max_x, h_max, min_z),
                          (max_x, h_max, max_z), (min_x, h_min, max_z)]
            self._add_poly_3d(primitives, points, (112, 92, 72),
                              basis, width, height)
        for label, position in (("基壇", (0, 1.8, -6)),
                                ("東通路", (25.5, 3.4, 0)),
                                ("西ドック", (-26, 2.6, 4)),
                                ("炉門", (0, 8.0, 31.5)),
                                ("配管橋", (0, 7.2, 2.6))):
            self._add_text_3d(primitives, position, label, (232, 216, 200),
                              basis, width, height)

        # 柱・遮蔽物。
        for kind, color in (("pillars", (92, 108, 136)),
                            ("covers", (70, 84, 108))):
            for index, item in enumerate(arena[kind]):
                selected = self.selected_node == "arena" and \
                    self.selected_obstacle == (kind, index)
                self._add_box_3d(
                    primitives,
                    (item["x"], item["height"] / 2, item["z"]),
                    (item["halfWidth"] * 2, item["height"],
                     item["halfDepth"] * 2),
                    color, basis, width, height, (kind, index),
                    "#ffd166" if selected else "")
                self._add_line_3d(
                    primitives,
                    (item["x"] - item["halfWidth"], item["height"] + 0.03,
                     item["z"]),
                    (item["x"] + item["halfWidth"], item["height"] + 0.03,
                     item["z"]),
                    cyan_rgb if kind == "pillars" else magenta_rgb,
                    basis, width, height, 2)

        # 出現地点（円錐＋リング）。
        for index, point in enumerate(self.config["spawnPoints"]):
            selected = self.selected_node == "spawn" and \
                index == self.selected_spawn_index
            base = (point["x"], point["y"], point["z"])
            ring = [(base[0] + math.cos(i * math.tau / 20) * 1.15,
                     base[1] + 0.05,
                     base[2] + math.sin(i * math.tau / 20) * 1.15)
                    for i in range(21)]
            for first, second in zip(ring, ring[1:]):
                self._add_line_3d(primitives, first, second, magenta_rgb,
                                  basis, width, height, 2)
            for i in range(10):
                a1 = i * math.tau / 10
                a2 = (i + 1) * math.tau / 10
                self._add_poly_3d(
                    primitives,
                    [(base[0] + math.cos(a1) * 0.75, base[1] + 0.05,
                      base[2] + math.sin(a1) * 0.75),
                     (base[0] + math.cos(a2) * 0.75, base[1] + 0.05,
                      base[2] + math.sin(a2) * 0.75),
                     (base[0], base[1] + 2.0, base[2])],
                    (255, 101, 195), basis, width, height,
                    "#ffd166" if selected else "", 1, ("spawn", index))
            self._add_text_3d(primitives,
                              (base[0], base[1] + 2.45, base[2]),
                              str(index + 1), (255, 179, 226),
                              basis, width, height)

        player = self._player_scene_position()
        player_ratio = self.config["player"]["scale"] / 0.024
        if not self._scene_model_mesh(
                primitives, "player", player, 1.7 * player_ratio,
                basis, width, height, ("player",),
                self._scene_model_budgets["player"]) and \
                not self._scene_model_billboard(
                    primitives, "player", player, 1.7 * player_ratio,
                    basis, width, height, ("player",)):
            self._add_capsule_3d(primitives, player, 0.42 * player_ratio,
                                 1.7 * player_ratio, (40, 225, 255),
                                 basis, width, height, ("player",))
        self._add_text_3d(primitives,
                          (player[0], player[1] + 2.15 * player_ratio,
                           player[2]), "Player", (189, 239, 255),
                          basis, width, height)

        enemy_specs = (("melee", "Melee", (255, 95, 130), 1.85),
                       ("shooter", "Shooter", (80, 220, 255), 1.85),
                       ("heavy", "Heavy", (255, 150, 60), 2.7),
                       ("shield", "Shield", (255, 210, 80), 1.85),
                       ("boss", "Boss", (255, 40, 160), 3.4))
        for type_key, label, color, body_height in enemy_specs:
            position = self._enemy_scene_position(type_key)
            base_scale = {"melee": 0.024, "shooter": 0.025,
                          "heavy": 0.037, "shield": 0.024,
                          "boss": 0.037}[type_key]
            ratio = self.config["enemy"]["types"][type_key]["scale"] / base_scale
            if not self._scene_model_mesh(
                    primitives, f"enemy:{type_key}", position,
                    body_height * ratio,
                    basis, width, height, ("enemy", type_key),
                    self._scene_model_budgets[type_key]) and \
                    not self._scene_model_billboard(
                        primitives, f"enemy:{type_key}", position,
                        body_height * ratio,
                        basis, width, height, ("enemy", type_key)):
                self._add_capsule_3d(primitives, position, 0.45 * ratio,
                                     body_height * ratio, color,
                                     basis, width, height,
                                     ("enemy", type_key))
            self._add_text_3d(
                primitives,
                (position[0], position[1] + body_height * ratio + 0.35,
                 position[2]), label, (255, 220, 220), basis, width, height)

        gun = self._scene_pick_position(("gun",))
        gun_scale = self.config["gun"]["scale"]
        gun_base = (gun[0], gun[1] - 0.45 * gun_scale, gun[2])
        if not self._scene_model_mesh(
                primitives, "gun", gun_base, 0.9 * gun_scale,
                basis, width, height, ("gun",),
                self._scene_model_budgets["gun"]) and \
                not self._scene_model_billboard(
                    primitives, "gun", gun_base, 0.9 * gun_scale,
                    basis, width, height, ("gun",)):
            self._add_box_3d(primitives, gun,
                             (0.16 * gun_scale, 0.22 * gun_scale,
                              0.85 * gun_scale),
                             (255, 205, 90), basis, width, height, ("gun",),
                             "#ffffff")
        self._add_text_3d(primitives, (gun[0], gun[1] + 0.45, gun[2]),
                          "Gun", (255, 225, 168), basis, width, height)

        coin = self._scene_pick_position(("coin",))
        coin_radius = max(0.12, self.config["coin"]["radius"])
        spin = self.preview_phase * 3.0
        coin_points = []
        for i in range(24):
            angle = i * math.tau / 24
            coin_points.append((
                coin[0] + math.cos(angle) * coin_radius * math.cos(spin),
                coin[1] + math.sin(angle) * coin_radius,
                coin[2] + math.cos(angle) * coin_radius * math.sin(spin)))
        self._add_poly_3d(primitives, coin_points, (255, 191, 70),
                          basis, width, height, "#ffffff", 1, ("coin",),
                          shade=False)
        self._add_text_3d(primitives, (coin[0], coin[1] + 0.65, coin[2]),
                          "Coin", (255, 225, 168), basis, width, height)

        # ゲームカメラと視錐台。
        camera_pos = self._scene_pick_position(("camera",))
        target = (player[0], player[1] + 1.7, player[2])
        self._add_box_3d(primitives, camera_pos, (0.7, 0.5, 0.9),
                         (125, 216, 125), basis, width, height, ("camera",),
                         "#ffffff")
        direction = tuple(target[i] - camera_pos[i] for i in range(3))
        length = math.sqrt(sum(value * value for value in direction)) or 1.0
        direction = tuple(value / length for value in direction)
        right = (direction[2], 0.0, -direction[0])
        right_length = math.hypot(right[0], right[2]) or 1.0
        right = (right[0] / right_length, 0.0, right[2] / right_length)
        up = (direction[1] * right[2] - direction[2] * right[1],
              direction[2] * right[0] - direction[0] * right[2],
              direction[0] * right[1] - direction[1] * right[0])
        fov = math.radians(
            self.config["camera"]["normalFieldOfViewDegrees"])
        frustum_depth = 7.0
        half_height = math.tan(fov / 2) * frustum_depth
        half_width = half_height * 1.55
        center = tuple(camera_pos[i] + direction[i] * frustum_depth
                       for i in range(3))
        frustum_corners = []
        for sx, sy in ((-1, -1), (1, -1), (1, 1), (-1, 1)):
            frustum_corners.append(tuple(
                center[i] + right[i] * half_width * sx +
                up[i] * half_height * sy for i in range(3)))
        for corner in frustum_corners:
            self._add_line_3d(primitives, camera_pos, corner,
                              (125, 216, 125), basis, width, height, 1)
        for first, second in zip(frustum_corners,
                                 frustum_corners[1:] + frustum_corners[:1]):
            self._add_line_3d(primitives, first, second, (125, 216, 125),
                              basis, width, height, 1)
        self._add_text_3d(primitives,
                          (camera_pos[0], camera_pos[1] + 0.7, camera_pos[2]),
                          "Camera", (200, 242, 200), basis, width, height)

        # 深度ソートして奥から描く。
        primitives.sort(key=lambda item: item[0], reverse=True)
        for _depth, kind, coords, fill, outline, line_width, text in primitives:
            if kind == "poly":
                canvas.create_polygon(coords, fill=fill, outline=outline,
                                      width=line_width)
            elif kind == "line":
                canvas.create_line(coords, fill=fill, width=line_width)
            elif kind == "image":
                canvas.create_image(coords[0], coords[1], image=text,
                                    anchor=tk.S)
            else:
                canvas.create_text(coords[0], coords[1], text=text, fill=fill,
                                   font=("Yu Gothic UI", 8, "bold"))
        self._draw_scene_gizmo(basis, width, height)
        self._draw_scene_compass(basis, width)
        canvas.create_text(
            width - 10, height - 12, anchor=tk.E, fill=COLORS["muted"],
            text=f"モデル {self._scene_model_polygon_count}枚 / "
                 f"{self.scene_draw_stats['milliseconds']:.0f}ms / "
                 f"{ {'light': '軽量', 'standard': '標準', 'detail': '詳細'}.get(self.scene_quality, '') }",
            font=("Yu Gothic UI", 8))
        canvas.create_text(
            10, height - 12, anchor=tk.W, fill=COLORS["muted"],
            text="ドラッグ: 回転 / 右・中ドラッグ: パン / "
                 "ホイール: 前後 / XYZ軸ドラッグ: 移動 / "
                 "F: フォーカス / Home: カメラを戻す")
        canvas.create_text(
            10, 14, anchor=tk.W, fill=COLORS["muted"],
            text=f"カメラ距離 {self.scene_orbit_distance:.1f}")

    def _draw_scene_gizmo(self, basis, width, height):
        self.scene_gizmo_axes = []
        pick = self._current_scene_pick()
        if pick is None:
            return
        origin = self._scene_pick_position(pick)
        # 柱・遮蔽物は上面、キャラクターは腰の高さにギズモを置く。
        if pick[0] in ("player", "enemy"):
            origin = (origin[0], origin[1] + 1.0, origin[2])
        origin_screen = self._project_3d(origin, basis, width, height)
        if origin_screen is None:
            return
        axis_length = max(2.4, self.scene_orbit_distance * 0.085)
        axes = (((1, 0, 0), "#ff5555", "X"), ((0, 1, 0), "#55ff88", "Y"),
                ((0, 0, 1), "#5599ff", "Z"))
        for axis, color, label in axes:
            end = tuple(origin[i] + axis[i] * axis_length for i in range(3))
            end_screen = self._project_3d(end, basis, width, height)
            if end_screen is None:
                continue
            self.scene_canvas.create_line(
                origin_screen[0], origin_screen[1], end_screen[0],
                end_screen[1], fill=color, width=3)
            self.scene_canvas.create_oval(
                end_screen[0] - 5, end_screen[1] - 5, end_screen[0] + 5,
                end_screen[1] + 5, fill=color, outline="#ffffff")
            self.scene_canvas.create_text(
                end_screen[0] + 10, end_screen[1] - 8, text=label,
                fill=color, font=("Yu Gothic UI", 9, "bold"))
            self.scene_gizmo_axes.append(
                (axis, origin_screen[:2], end_screen[:2], pick, origin,
                 axis_length))
        self.scene_canvas.create_oval(
            origin_screen[0] - 4, origin_screen[1] - 4,
            origin_screen[0] + 4, origin_screen[1] + 4,
            fill="#ffffff", outline="#222222")

    def _draw_scene_compass(self, basis, width):
        _camera, right, up, _forward = basis
        center = (width - 48, 48)
        for axis, color, label in (((1, 0, 0), "#ff7777", "X"),
                                   ((0, 1, 0), "#77ff99", "Y"),
                                   ((0, 0, 1), "#77aaff", "Z")):
            dx = sum(axis[i] * right[i] for i in range(3)) * 26
            dy = -sum(axis[i] * up[i] for i in range(3)) * 26
            self.scene_canvas.create_line(center[0], center[1],
                                          center[0] + dx, center[1] + dy,
                                          fill=color, width=2)
            self.scene_canvas.create_text(center[0] + dx * 1.25,
                                          center[1] + dy * 1.25, text=label,
                                          fill=color,
                                          font=("Yu Gothic UI", 8, "bold"))

    @staticmethod
    def _point_in_polygon(x, y, coords):
        inside = False
        points = list(zip(coords[0::2], coords[1::2]))
        for (x1, y1), (x2, y2) in zip(points, points[1:] + points[:1]):
            if (y1 > y) != (y2 > y):
                cross_x = x1 + (y - y1) * (x2 - x1) / (y2 - y1)
                if x < cross_x:
                    inside = not inside
        return inside

    @staticmethod
    def _distance_to_segment(px, py, x1, y1, x2, y2):
        dx, dy = x2 - x1, y2 - y1
        length_sq = dx * dx + dy * dy
        if length_sq == 0:
            return math.hypot(px - x1, py - y1)
        t = max(0.0, min(1.0, ((px - x1) * dx + (py - y1) * dy) / length_sq))
        return math.hypot(px - (x1 + t * dx), py - (y1 + t * dy))

    def _select_scene_pick(self, pick):
        if pick[0] in ("pillars", "covers"):
            self.selected_obstacle = pick
            node = "arena"
        elif pick[0] == "spawn":
            self.selected_spawn_index = pick[1]
            node = "spawn"
        elif pick[0] == "enemy":
            self.selected_enemy_type = pick[1]
            node = f"enemy:{pick[1]}"
        else:
            node = pick[0]
        if node == self.selected_node:
            self.refresh_inspector()
            self.draw_preview()
        else:
            self.select_node(node)

    def _on_scene_click_3d(self, event):
        self.scene_canvas.focus_set()
        if event.state & 0x0001:  # Shift: パン
            self.scene_drag_mode = "pan"
            self.scene_drag_last = (event.x, event.y)
            return
        for axis, origin, end, pick, origin_world, axis_length in \
                self.scene_gizmo_axes:
            if self._distance_to_segment(event.x, event.y, origin[0], origin[1],
                                         end[0], end[1]) <= 10:
                screen_dx, screen_dy = end[0] - origin[0], end[1] - origin[1]
                screen_length = math.hypot(screen_dx, screen_dy) or 1.0
                self.scene_gizmo_drag = {
                    "axis": axis, "pick": pick,
                    "start_mouse": (event.x, event.y),
                    "start_position": self._scene_pick_position(pick),
                    "screen_unit": (screen_dx / screen_length,
                                    screen_dy / screen_length),
                    "pixels_per_unit": screen_length / axis_length,
                    "moved": False,
                }
                self.scene_drag_mode = "gizmo"
                return
        hits = [(depth, pick) for depth, coords, pick in self.scene_pick_items
                if self._point_in_polygon(event.x, event.y, coords)]
        if hits:
            hits.sort(key=lambda item: item[0])
            self._select_scene_pick(hits[0][1])
        # モデルは動かさず、ドラッグでカメラだけを回す。クリック
        # 選択と競合しないよう、少し動いてから回転を始める。
        self.scene_drag_mode = "maybe_orbit"
        self.scene_drag_last = (event.x, event.y)

    def _on_scene_drag_3d(self, event):
        if self.scene_drag_mode == "maybe_orbit":
            dx = event.x - self.scene_drag_last[0]
            dy = event.y - self.scene_drag_last[1]
            if dx * dx + dy * dy < 16:
                return
            self.scene_drag_mode = "orbit"
        if self.scene_drag_mode in ("orbit", "pan"):
            self._apply_scene_orbit_drag(event, self.scene_drag_mode)
            return
        if self.scene_drag_mode != "gizmo" or self.scene_gizmo_drag is None:
            return
        drag = self.scene_gizmo_drag
        mouse_dx = event.x - drag["start_mouse"][0]
        mouse_dy = event.y - drag["start_mouse"][1]
        along = (mouse_dx * drag["screen_unit"][0] +
                 mouse_dy * drag["screen_unit"][1])
        world_delta = along / max(1.0, drag["pixels_per_unit"])
        start = drag["start_position"]
        axis = drag["axis"]
        position = tuple(start[i] + axis[i] * world_delta for i in range(3))
        self._apply_scene_pick_position(drag["pick"], position)
        drag["moved"] = True
        self.draw_preview()

    def _apply_scene_orbit_drag(self, event, mode):
        dx = event.x - self.scene_drag_last[0]
        dy = event.y - self.scene_drag_last[1]
        self.scene_drag_last = (event.x, event.y)
        if mode == "orbit":
            self.scene_orbit_yaw += dx * 0.008
            self.scene_orbit_pitch = max(
                -1.45, min(1.45, self.scene_orbit_pitch + dy * 0.006))
        else:
            _camera, right, up, _forward = self._scene_camera_basis()
            scale = self.scene_orbit_distance / max(
                100, self.scene_canvas.winfo_height()) * 1.6
            for i in range(3):
                self.scene_orbit_target[i] += (
                    -right[i] * dx + up[i] * dy) * scale
        self.draw_preview()

    def _on_scene_orbit_start(self, event):
        if self.selected_node in ("ui", "title", "loading") or \
                self.scene_view_mode != "3d":
            return
        self.scene_canvas.focus_set()
        # 右・中ドラッグは平行移動（パン）。回転は左ドラッグ。
        self.scene_drag_mode = "pan"
        self.scene_drag_last = (event.x, event.y)

    def _on_scene_orbit_drag(self, event):
        if self.scene_drag_mode in ("orbit", "pan"):
            self._apply_scene_orbit_drag(event, self.scene_drag_mode)

    def _on_scene_orbit_release(self, _event):
        if self.scene_drag_mode in ("orbit", "pan"):
            self.scene_drag_mode = None
            # ドラッグ中の粗いLODから通常品質へ戻す。
            self.draw_preview(force=True)

    def _on_scene_wheel(self, event):
        if self.selected_node in ("ui", "title", "loading"):
            return
        if self.scene_view_mode != "3d":
            return
        delta = getattr(event, "delta", 0)
        if getattr(event, "num", None) == 4:
            delta = 120
        elif getattr(event, "num", None) == 5:
            delta = -120
        if delta == 0:
            return
        # 大きいモデルでも全体が収まるよう、かなり遠くまで引ける。
        # Shift併用で速く前後する。近づく側も従来より寄れる。
        steps = max(1.0, abs(delta) / 120.0)
        if event.state & 0x0001:
            steps *= 3.0
        factor = (0.85 ** steps) if delta > 0 else (1.18 ** steps)
        self.scene_orbit_distance = max(
            0.5, min(2000.0, self.scene_orbit_distance * factor))
        self.draw_preview()

    def _draw_side_preview(self):
        canvas = self.side_canvas
        canvas.delete("all")
        width = max(100, canvas.winfo_width())
        height = max(80, canvas.winfo_height())
        ground_y = height - 24
        scale_x = width / 78.0
        scale_y = (height - 40) / 16.0

        def to_side(z, y):
            return width / 2 + z * scale_x, ground_y - y * scale_y

        canvas.create_line(0, ground_y, width, ground_y, fill="#7a6758", width=2)
        for kind, fill in (("pillars", "#7a6758"), ("covers", "#57463c")):
            for item in self.config["arena"][kind]:
                x1, y1 = to_side(item["z"] - item["halfDepth"], item["height"])
                x2, y2 = to_side(item["z"] + item["halfDepth"], 0)
                canvas.create_rectangle(x1, y1, x2, y2, fill=fill, outline="")
        px, py = to_side(0, 1.7 * self.config["player"]["scale"] / 0.024)
        canvas.create_rectangle(px - 5, py, px + 5, ground_y, fill="#00cdb4")
        canvas.create_text(px, py - 8, text="Player", fill="#c8fff2",
                           font=("Yu Gothic UI", 8))
        camera = self.config["camera"]
        cam_x, cam_y = to_side(-camera["normalDistance"],
                               camera["normalHeight"] + 1.7)
        canvas.create_oval(cam_x - 6, cam_y - 6, cam_x + 6, cam_y + 6,
                           fill="#7dd87d")
        canvas.create_line(cam_x, cam_y, px, ground_y - 1.7 * scale_y,
                           fill="#7dd87d", dash=(4, 3))
        canvas.create_text(cam_x, cam_y - 12, text="Camera", fill="#c8f2c8",
                           font=("Yu Gothic UI", 8))
        throw = self.config["coin"]["throwOffset"]
        coin_x, coin_y = to_side(throw["z"], throw["y"])
        coin_radius = max(3.0, self.config["coin"]["radius"] * scale_y)
        canvas.create_oval(coin_x - coin_radius, coin_y - coin_radius,
                           coin_x + coin_radius, coin_y + coin_radius,
                           fill="#ffbf46")
        gun_offset = self.config["gun"]["offset"]
        gun_x, gun_y = to_side(0.38 + gun_offset["z"], 1.44 + gun_offset["y"])
        canvas.create_rectangle(gun_x - 5, gun_y - 4, gun_x + 5, gun_y + 4,
                               fill="#ffd166")

    def _on_scene_click(self, event):
        if self.selected_node in ("title", "loading"):
            return
        if self.selected_node != "ui" and self.scene_view_mode == "3d":
            self._on_scene_click_3d(event)
            return
        if self.selected_node == "ui":
            origin_x, origin_y, scale = self._ui_preview_transform()
            ui_x = (event.x - origin_x) / scale
            ui_y = (event.y - origin_y) / scale
            # 小さい要素を優先して選べるよう、後ろの要素から探す。
            for key, _label, rect, _accent in reversed(UI_ELEMENT_KEYS):
                element = self.config["ui"]["elements"][key]
                if not element["visible"]:
                    continue
                left = rect[0] + element["offsetX"]
                top = rect[1] + element["offsetY"]
                if left <= ui_x <= left + rect[2] * element["scale"] and \
                        top <= ui_y <= top + rect[3] * element["scale"]:
                    self.selected_ui_element = key
                    self.drag_target = ("ui", key, ui_x - left, ui_y - top)
                    self.refresh_inspector()
                    self.draw_preview()
                    return
            self.drag_target = None
            return
        world_x, world_z = self._scene_to_world(event.x, event.y)
        # 出現地点を優先し、次に柱・遮蔽物を選ぶ。
        best = None
        for index, point in enumerate(self.config["spawnPoints"]):
            distance = math.hypot(point["x"] - world_x, point["z"] - world_z)
            if distance < 2.0 and (best is None or distance < best[0]):
                best = (distance, ("spawn", index))
        if best is None:
            for kind in ("pillars", "covers"):
                for index, item in enumerate(self.config["arena"][kind]):
                    if abs(world_x - item["x"]) <= item["halfWidth"] + 0.5 and \
                            abs(world_z - item["z"]) <= item["halfDepth"] + 0.5:
                        best = (0.0, (kind, index))
        if best is None:
            self.drag_target = None
            return
        self.drag_target = best[1]
        if best[1][0] == "spawn":
            self.selected_spawn_index = best[1][1]
            self.select_node("spawn")
        else:
            self.selected_obstacle = best[1]
            self.select_node("arena")

    def _on_scene_drag(self, event):
        if self.selected_node in ("title", "loading"):
            return
        if self.selected_node != "ui" and self.scene_view_mode == "3d":
            self._on_scene_drag_3d(event)
            return
        if self.drag_target is None:
            return
        if self.drag_target[0] == "ui":
            _kind, key, grab_x, grab_y = self.drag_target
            rect = next(item[2] for item in UI_ELEMENT_KEYS
                        if item[0] == key)
            origin_x, origin_y, scale = self._ui_preview_transform()
            ui_x = (event.x - origin_x) / scale
            ui_y = (event.y - origin_y) / scale
            element = self.config["ui"]["elements"][key]
            element["offsetX"] = round(ui_x - grab_x - rect[0], 1)
            element["offsetY"] = round(ui_y - grab_y - rect[1], 1)
            self.mark_dirty()
            self.draw_preview()
            return
        world_x, world_z = self._scene_to_world(event.x, event.y)
        world_x = max(-34.0, min(34.0, world_x))
        world_z = max(-34.0, min(34.0, world_z))
        kind, index = self.drag_target
        if kind == "spawn":
            point = self.config["spawnPoints"][index]
            point["x"], point["z"] = world_x, world_z
        else:
            item = self.config["arena"][kind][index]
            item["x"], item["z"] = world_x, world_z
        self.mark_dirty()
        self.draw_preview()

    def _on_scene_release(self, _event):
        if self.scene_drag_mode == "gizmo" and self.scene_gizmo_drag:
            if self.scene_gizmo_drag["moved"]:
                self.push_history()
                self.refresh_inspector()
                self.draw_preview()
            self.scene_gizmo_drag = None
            self.scene_drag_mode = None
            return
        if self.scene_drag_mode in ("orbit", "pan", "maybe_orbit"):
            self.scene_drag_mode = None
            self.draw_preview(force=True)
            return
        if self.drag_target is not None:
            self.push_history()
            self.refresh_inspector()
        self.drag_target = None

    # ------------------------------------------------------------------
    # Project / 音声 / シェーダー
    # ------------------------------------------------------------------
    def update_project_panel(self, selected_path="", source_path=""):
        lines = [f"リポジトリ: {self.repository_root}",
                 f"設定: {self.config_path}"]
        source_label = "元VRM" if source_path.lower().endswith(
            ".vrm") else "元FBX"
        for label, value in (("選択中", selected_path),
                             (source_label, source_path)):
            if value:
                exists = self.resolve_path(value).exists()
                lines.append(f"{label}: {value} "
                             f"[{'存在' if exists else '⚠ 見つかりません'}]")
        # FBX・MV1・テクスチャの有無をまとめて出す。
        model_paths = [
            self.config["player"]["modelPath"],
            self.config["player"]["modelSourcePath"],
            self.config["enemy"]["modelPath"],
            self.config["enemy"]["modelSourcePath"],
            self.config["gun"]["modelPath"],
            self.config["gun"]["modelSourcePath"],
        ]
        for value in model_paths:
            if value:
                exists = self.resolve_path(value).exists()
                lines.append(f"{'✓' if exists else '⚠'} {value}")
                if value.lower().endswith(".vrm") and exists:
                    meta = self._vrm_metadata(self.resolve_path(value))
                    if meta is not None:
                        lines.append(
                            f"  VRM: {meta['title'] or value} / "
                            f"作者: {meta['author'] or '（不明）'} / "
                            f"{meta['specVersion']} / 埋め込みテクスチャ"
                            f"{meta['embeddedTextureCount']}件")
                if value.lower().endswith(".fbx") and exists:
                    textures = self._textures_beside(self.resolve_path(value))
                    lines.append("  テクスチャ: " + (
                        ", ".join(path.name for path in textures)
                        if textures else "⚠ 同階層に見つかりません"))
        self.project_text.configure(state=tk.NORMAL)
        self.project_text.delete("1.0", tk.END)
        self.project_text.insert(tk.END, "\n".join(lines))
        self.project_text.configure(state=tk.DISABLED)

    @staticmethod
    def _textures_beside(path):
        """モデルと同じフォルダと、その下のテクスチャフォルダを探す。

        銃などのFBXは textures/ や maps/ のようなサブフォルダへ
        テクスチャを置く配布が多いため、同階層だけでは取りこぼす。
        同名が複数ある場合は浅い階層を優先する。
        """
        extensions = {".png", ".jpg", ".jpeg", ".bmp", ".tga", ".dds"}
        if not path.parent.is_dir():
            return []
        found = {}
        for item in sorted(path.parent.rglob("*")):
            if not item.is_file() or item.suffix.lower() not in extensions:
                continue
            depth = len(item.relative_to(path.parent).parts)
            if depth > 3:
                continue
            key = item.name.lower()
            if key not in found or depth < found[key][0]:
                found[key] = (depth, item)
        return sorted(item for _depth, item in found.values())

    def audition_audio(self, path):
        value = self.get_value((*path, "path")).strip()
        if not value:
            self.log("空欄のため合成音が使われます。試聴はゲームの"
                     "プレビューで確認してください。", "warning")
            return
        file_path = self.resolve_path(value)
        self.waveform_path = str(file_path)
        self._draw_waveform()
        if not file_path.exists():
            self.log(f"音声ファイルが見つかりません: {value}", "warning")
            return
        if len(path) >= 2 and path[1] == "bgm" and \
                file_path.suffix.lower() == ".wav":
            try:
                with wave.open(str(file_path), "rb") as wav_file:
                    duration = (wav_file.getnframes() /
                                max(1, wav_file.getframerate()))
                if duration < 4.0:
                    self.log(f"警告: BGM欄の音声が{duration:.2f}秒しか"
                             "ありません。ループ再生で定期的に鳴ります。"
                             "効果音ならSE欄へ入れてください。",
                             "warning")
            except (OSError, wave.Error):
                pass
        try:
            if winsound is not None and file_path.suffix.lower() == ".wav":
                # 前の試聴を止めてから、ループなしで1回だけ鳴らす。
                winsound.PlaySound(None, winsound.SND_PURGE)
                winsound.PlaySound(str(file_path),
                                   winsound.SND_FILENAME | winsound.SND_ASYNC)
            elif hasattr(os, "startfile"):
                os.startfile(str(file_path))  # noqa: S606 - 利用者の選択ファイル
            else:
                subprocess.Popen(["xdg-open", str(file_path)])
            self.log(f"試聴: {value}", "ok")
        except OSError as error:
            self.log(f"試聴できません: {error}", "error")

    def _draw_waveform(self):
        if not hasattr(self, "waveform_canvas"):
            return
        canvas = self.waveform_canvas
        canvas.delete("all")
        width = max(100, canvas.winfo_width())
        height = 70
        canvas.create_line(0, height / 2, width, height / 2, fill="#3a4150")
        if not self.waveform_path:
            canvas.create_text(width / 2, height / 2,
                               text="試聴すると波形を表示します（WAVのみ）",
                               fill=COLORS["muted"])
            return
        path = Path(self.waveform_path)
        if path.suffix.lower() != ".wav" or not path.exists():
            canvas.create_text(width / 2, height / 2,
                               text="波形表示不可（WAV以外／ファイルなし）",
                               fill=COLORS["warning"])
            return
        try:
            with wave.open(str(path), "rb") as wav_file:
                frames = wav_file.readframes(wav_file.getnframes())
                sample_width = wav_file.getsampwidth()
                channels = wav_file.getnchannels()
        except (OSError, wave.Error) as error:
            canvas.create_text(width / 2, height / 2,
                               text=f"波形を読めません: {error}",
                               fill=COLORS["warning"])
            return
        if sample_width != 2 or not frames:
            canvas.create_text(width / 2, height / 2,
                               text="波形表示は16bit WAVのみ対応です",
                               fill=COLORS["warning"])
            return
        samples = []
        step = max(1, len(frames) // (width * 2 * channels))
        for offset in range(0, len(frames) - 1, 2 * channels * step):
            samples.append(int.from_bytes(
                frames[offset:offset + 2], "little", signed=True) / 32768.0)
        for index, sample in enumerate(samples[:width]):
            y = height / 2 - sample * (height / 2 - 4)
            canvas.create_line(index, height / 2, index, y, fill="#00cdb4")

    def load_shader_source(self):
        source = self.config["shader"]["sourcePath"]
        path = self.resolve_path(source) if source else \
            self.repository_root / "shaders" / "postprocess.hlsl"
        try:
            text = path.read_text(encoding="utf-8")
        except OSError:
            text = "// シェーダーソースが見つかりません。\n"
            self.log(f"シェーダーソースが見つかりません: {path}", "warning")
        self.shader_text.delete("1.0", tk.END)
        self.shader_text.insert(tk.END, text)

    def save_shader_source(self):
        source = self.config["shader"]["sourcePath"] or \
            "shaders/postprocess.hlsl"
        path = self.resolve_path(source)
        try:
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(self.shader_text.get("1.0", tk.END),
                            encoding="utf-8")
            self.log(f"シェーダーソースを保存しました: {source}", "ok")
            self.log_shader_compile_steps()
        except OSError as error:
            self.log(f"シェーダーソースを保存できません: {error}", "error")

    def _find_fxc(self):
        found = shutil.which("fxc") or shutil.which("fxc.exe")
        if found:
            return Path(found)
        roots = [Path(os.environ.get("ProgramFiles(x86)", "")) /
                 "Windows Kits" / "10" / "bin",
                 Path(os.environ.get("ProgramFiles", "")) /
                 "Windows Kits" / "10" / "bin"]
        for root in roots:
            if root.is_dir():
                candidates = sorted(root.glob("*/x64/fxc.exe"),
                                    reverse=True)
                if candidates:
                    return candidates[0]
        return None

    def compile_shader(self):
        """fxcで .hlsl を .pso へ変換する。無ければ手順だけ出す。"""
        self.save_shader_source()
        source = self.config["shader"]["sourcePath"] or \
            "shaders/postprocess.hlsl"
        source_path = self.resolve_path(source)
        output_path = source_path.with_suffix(".pso")
        fxc = self._find_fxc()
        if fxc is None:
            self.log("fxc.exe が見つかりません。Windows SDKを入れるか、"
                     "近似描画のまま使えます。", "warning")
            self.log_shader_compile_steps()
            return
        command = [str(fxc), "/T", "ps_5_0", "/E", "main",
                   "/Fo", str(output_path), str(source_path)]
        try:
            result = subprocess.run(
                command, capture_output=True, text=True, timeout=60,
                **self._hidden_subprocess_kwargs())
        except (OSError, subprocess.TimeoutExpired) as error:
            self.log(f"シェーダーのコンパイルに失敗しました: {error}",
                     "error")
            return
        if result.returncode != 0 or not output_path.exists():
            detail = (result.stdout or result.stderr or "").strip()
            self.log(f"シェーダーのコンパイルに失敗しました: {detail}",
                     "error")
            return
        try:
            relative = output_path.relative_to(
                self.repository_root).as_posix()
        except ValueError:
            relative = str(output_path)
        self.set_value(("shader", "path"), relative,
                       record_history=False)
        self.log(f"シェーダーをコンパイルしました: {relative}。"
                 "ゲーム再起動かプレビューのRキーで反映されます。", "ok")

    def compile_toon_shaders(self):
        """段階シェーディング用シェーダー4種を fxc で変換する。"""
        fxc = self._find_fxc()
        if fxc is None:
            self.log("fxc.exe が見つかりません。Windows SDKを入れるか、"
                     "近似表示のまま使えます。", "warning")
            return
        shaders_dir = self.repository_root / "shaders"
        jobs = [
            (["/T", "vs_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "toon_vs_rigid.vso"),
              str(shaders_dir / "toon_vs.hlsl")], "toon_vs_rigid.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN4=1",
              "/Fo", str(shaders_dir / "toon_vs_skin4.vso"),
              str(shaders_dir / "toon_vs.hlsl")], "toon_vs_skin4.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN8=1",
              "/Fo", str(shaders_dir / "toon_vs_skin8.vso"),
              str(shaders_dir / "toon_vs.hlsl")], "toon_vs_skin8.vso"),
            (["/T", "ps_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "toon_ps.pso"),
              str(shaders_dir / "toon_ps.hlsl")], "toon_ps.pso"),
        ]
        for arguments, name in jobs:
            try:
                result = subprocess.run(
                    [str(fxc)] + arguments, capture_output=True,
                    text=True, timeout=60,
                    **self._hidden_subprocess_kwargs())
            except (OSError, subprocess.TimeoutExpired) as error:
                self.log(f"{name} のコンパイルに失敗しました: {error}",
                         "error")
                return
            if result.returncode != 0:
                detail = (result.stdout or result.stderr or "").strip()
                self.log(f"{name} のコンパイルに失敗しました: {detail}",
                         "error")
                return
        self.log("段階シェーディング用シェーダーをコンパイルしました。"
                 "ゲームを再起動すると反映されます。", "ok")

    def compile_soft_shadow_shaders(self):
        """ソフトシャドウ用シェーダー6種を fxc で変換する。"""
        fxc = self._find_fxc()
        if fxc is None:
            self.log("fxc.exe が見つかりません。Windows SDKを入れるか、"
                     "従来シャドウマップのまま使えます。", "warning")
            return
        shaders_dir = self.repository_root / "shaders"
        jobs = [
            (["/T", "vs_5_0", "/E", "main", "/D", "POLYGON=1",
              "/Fo", str(shaders_dir / "soft_shadow_vs_polygon.vso"),
              str(shaders_dir / "soft_shadow_vs.hlsl")],
             "soft_shadow_vs_polygon.vso"),
            (["/T", "vs_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "soft_shadow_vs_rigid.vso"),
              str(shaders_dir / "soft_shadow_vs.hlsl")],
             "soft_shadow_vs_rigid.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN4=1",
              "/Fo", str(shaders_dir / "soft_shadow_vs_skin4.vso"),
              str(shaders_dir / "soft_shadow_vs.hlsl")],
             "soft_shadow_vs_skin4.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN8=1",
              "/Fo", str(shaders_dir / "soft_shadow_vs_skin8.vso"),
              str(shaders_dir / "soft_shadow_vs.hlsl")],
             "soft_shadow_vs_skin8.vso"),
            (["/T", "ps_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "soft_shadow_depth_ps.pso"),
              str(shaders_dir / "soft_shadow_depth_ps.hlsl")],
             "soft_shadow_depth_ps.pso"),
            (["/T", "ps_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "soft_shadow_receiver_ps.pso"),
              str(shaders_dir / "soft_shadow_receiver_ps.hlsl")],
             "soft_shadow_receiver_ps.pso"),
        ]
        for arguments, name in jobs:
            try:
                result = subprocess.run(
                    [str(fxc)] + arguments, capture_output=True,
                    text=True, timeout=60,
                    **self._hidden_subprocess_kwargs())
            except (OSError, subprocess.TimeoutExpired) as error:
                self.log(f"{name} のコンパイルに失敗しました: {error}",
                         "error")
                return
            if result.returncode != 0:
                detail = (result.stdout or result.stderr or "").strip()
                self.log(f"{name} のコンパイルに失敗しました: {detail}",
                         "error")
                return
        self.log("ソフトシャドウ用シェーダーをコンパイルしました。"
                 "ゲームを再起動すると反映されます。", "ok")

    def compile_reflection_shaders(self):
        """反射用シェーダー5種を fxc で変換する。"""
        fxc = self._find_fxc()
        if fxc is None:
            self.log("fxc.exe が見つかりません。Windows SDKを入れるか、"
                     "従来表示のまま使えます。", "warning")
            return
        shaders_dir = self.repository_root / "shaders"
        jobs = [
            (["/T", "vs_5_0", "/E", "main", "/D", "POLYGON=1",
              "/Fo", str(shaders_dir / "reflection_vs_polygon.vso"),
              str(shaders_dir / "reflection_vs.hlsl")],
             "reflection_vs_polygon.vso"),
            (["/T", "vs_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "reflection_vs_rigid.vso"),
              str(shaders_dir / "reflection_vs.hlsl")],
             "reflection_vs_rigid.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN4=1",
              "/Fo", str(shaders_dir / "reflection_vs_skin4.vso"),
              str(shaders_dir / "reflection_vs.hlsl")],
             "reflection_vs_skin4.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN8=1",
              "/Fo", str(shaders_dir / "reflection_vs_skin8.vso"),
              str(shaders_dir / "reflection_vs.hlsl")],
             "reflection_vs_skin8.vso"),
            (["/T", "ps_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "reflection_ps.pso"),
              str(shaders_dir / "reflection_ps.hlsl")],
             "reflection_ps.pso"),
        ]
        for arguments, name in jobs:
            try:
                result = subprocess.run(
                    [str(fxc)] + arguments, capture_output=True,
                    text=True, timeout=60,
                    **self._hidden_subprocess_kwargs())
            except (OSError, subprocess.TimeoutExpired) as error:
                self.log(f"{name} のコンパイルに失敗しました: {error}",
                         "error")
                return
            if result.returncode != 0:
                detail = (result.stdout or result.stderr or "").strip()
                self.log(f"{name} のコンパイルに失敗しました: {detail}",
                         "error")
                return
        self.log("反射用シェーダーをコンパイルしました。"
                 "ゲームを再起動すると反映されます。", "ok")

    def compile_volumetric_shaders(self):
        """霧と光の滲み用シェーダー7種を fxc で変換する。"""
        fxc = self._find_fxc()
        if fxc is None:
            self.log("fxc.exe が見つかりません。Windows SDKを入れるか、"
                     "従来の距離霧のまま使えます。", "warning")
            return
        shaders_dir = self.repository_root / "shaders"
        jobs = [
            (["/T", "vs_5_0", "/E", "main", "/D", "POLYGON=1",
              "/Fo", str(shaders_dir / "volumetric_vs_polygon.vso"),
              str(shaders_dir / "volumetric_vs.hlsl")],
             "volumetric_vs_polygon.vso"),
            (["/T", "vs_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "volumetric_vs_rigid.vso"),
              str(shaders_dir / "volumetric_vs.hlsl")],
             "volumetric_vs_rigid.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN4=1",
              "/Fo", str(shaders_dir / "volumetric_vs_skin4.vso"),
              str(shaders_dir / "volumetric_vs.hlsl")],
             "volumetric_vs_skin4.vso"),
            (["/T", "vs_5_0", "/E", "main", "/D", "SKIN8=1",
              "/Fo", str(shaders_dir / "volumetric_vs_skin8.vso"),
              str(shaders_dir / "volumetric_vs.hlsl")],
             "volumetric_vs_skin8.vso"),
            (["/T", "ps_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "volumetric_depth_ps.pso"),
              str(shaders_dir / "volumetric_depth_ps.hlsl")],
             "volumetric_depth_ps.pso"),
            (["/T", "ps_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "volumetric_raymarch_ps.pso"),
              str(shaders_dir / "volumetric_raymarch_ps.hlsl")],
             "volumetric_raymarch_ps.pso"),
            (["/T", "ps_5_0", "/E", "main",
              "/Fo", str(shaders_dir / "volumetric_combine_ps.pso"),
              str(shaders_dir / "volumetric_combine_ps.hlsl")],
             "volumetric_combine_ps.pso"),
        ]
        for arguments, name in jobs:
            try:
                result = subprocess.run(
                    [str(fxc)] + arguments, capture_output=True,
                    text=True, timeout=60,
                    **self._hidden_subprocess_kwargs())
            except (OSError, subprocess.TimeoutExpired) as error:
                self.log(f"{name} のコンパイルに失敗しました: {error}",
                         "error")
                return
            if result.returncode != 0:
                detail = (result.stdout or result.stderr or "").strip()
                self.log(f"{name} のコンパイルに失敗しました: {detail}",
                         "error")
                return
        self.log("霧と光の滲み用シェーダーをコンパイルしました。"
                 "ゲームを再起動すると反映されます。", "ok")

    def log_shader_compile_steps(self):
        self.log("DxLibは .hlsl を直接読めません。Windows SDKの fxc で "
                 ".pso へ変換してください。")
        self.log("例: fxc /T ps_5_0 /E main /Fo shaders\\postprocess.pso "
                 "shaders\\postprocess.hlsl")
        self.log("変換後は設定を保存し、プレビューのRキーで再読み込み、"
                 "Fキーでオン／オフ比較ができます。")

    # ------------------------------------------------------------------
    # FBX取込・変換
    # ------------------------------------------------------------------
    def import_fbx(self, model_path, source_path, chosen=None):
        """FBX / GLB / glTF をプロジェクト内へ取り込む。

        取り込めたら True。モデル欄でGLBを選んだ場合は、この後に
        convert_fbx が続けてMV1化まで行う。
        """
        if not chosen:
            chosen = filedialog.askopenfilename(
                title="FBX / GLBモデルを取り込む",
                filetypes=[("FBX / GLB / glTF", "*.fbx *.glb *.gltf"),
                           ("FBX", "*.fbx"),
                           ("GLB/glTFモデル", "*.glb *.gltf"),
                           ("すべてのファイル", "*.*")])
        if not chosen:
            return False
        source = Path(chosen)
        destination_dir = (self.repository_root / "assets" / "models" /
                           "imported" / source.stem)
        try:
            destination_dir.mkdir(parents=True, exist_ok=True)
            destination = destination_dir / source.name
            if source.resolve() != destination.resolve():
                shutil.copy2(source, destination)
            textures = self._textures_beside(source)
            for texture in textures:
                target = destination_dir / texture.name
                if texture.resolve() != target.resolve():
                    shutil.copy2(texture, target)
        except OSError as error:
            self.log(f"モデルを取り込めません: {error}", "error")
            messagebox.showerror("モデル取込",
                                 f"取り込めませんでした。\n{error}")
            return False
        self.set_value(source_path, self.to_relative_path(destination),
                       record_history=False)
        self.push_history()
        self.refresh_inspector()
        self.update_project_panel(self.get_value(model_path),
                                  self.get_value(source_path))
        self.log(f"モデルを取り込みました: "
                 f"{self.to_relative_path(destination)}", "ok")
        if textures:
            self.log(f"テクスチャ{len(textures)}件もコピーしました。")
        elif source.suffix.lower() in (".glb", ".gltf"):
            self.log("GLB内のテクスチャ・マテリアル色は変換時に"
                     "FBXへ引き継ぎます。")
        else:
            self.log("同階層にテクスチャが見つかりません。"
                     "変換後に模様が出ない場合はテクスチャ配置を確認して"
                     "ください。", "warning")
        self.log("DxLibはFBX/GLBを直接読めません。「MV1へ変換」を"
                 "押すとMV1へ変換して設定へ自動で反映します。",
                 "warning")
        return True

    def find_model_viewer(self):
        configured = self.editor_settings.get("modelViewerPath", "")
        if configured and Path(configured).exists():
            return Path(configured)
        candidates = [
            self.repository_root / "DxLibModelViewer.exe",
            self.repository_root / "tools" / "DxLibModelViewer.exe",
            self.repository_root / "EffekseerForDXLib" / "DxLibModelViewer.exe",
        ]
        for candidate in candidates:
            if candidate.exists():
                return candidate
        # リポジトリ内を浅く探す。
        for depth_pattern in ("DxLibModelViewer.exe", "*/DxLibModelViewer.exe",
                              "*/*/DxLibModelViewer.exe"):
            for found in self.repository_root.glob(depth_pattern):
                return found
        return None

    def _open_model_viewer(self, viewer, fbx_path):
        try:
            subprocess.Popen([str(viewer), str(fbx_path)],
                             cwd=str(self.repository_root))
        except OSError as error:
            self.log(f"DxLibModelViewerを起動できません: {error}", "error")
            return
        self.log(f"DxLibModelViewerを起動しました: {viewer}", "ok")
        self.log("手順: モデルが開けたらメニューから .mv1 形式で"
                 "FBXと同じフォルダへ保存し、エディタの"
                 "「変換後MV1を選ぶ」でそのファイルを指定してください。"
                 "テクスチャ参照の検証と不足補完もそのとき行います。")

    def _fbx_embed_blender_script(self):
        """FBX/GLBを読み、テクスチャ埋め込みFBXへ書き出す脚本。

        GLB/glTFはBlender標準のglTFインポータで読む。テクスチャが
        無くマテリアル色だけのモデル（銃など）は、色をそのまま
        書き出すとMV1で白くなりやすいため、単色テクスチャを
        作って接続し、UVが無ければ展開してから埋め込む。
        """
        return """import bpy
import os
import re
import sys
import traceback

argv = sys.argv[sys.argv.index('--') + 1:]
source, destination = argv[0], argv[1]
texture_dir = os.path.dirname(os.path.abspath(destination))
stem = re.sub(r'[^A-Za-z0-9_]+', '_',
              os.path.splitext(os.path.basename(destination))[0])


def fail(stage, error):
    print('FBX_ERROR ' + stage + ': ' + repr(error), flush=True)
    traceback.print_exc()
    sys.exit(4)


for obj in list(bpy.data.objects):
    bpy.data.objects.remove(obj, do_unlink=True)
try:
    if source.lower().endswith(('.glb', '.gltf')):
        bpy.ops.import_scene.gltf(filepath=source)
    else:
        bpy.ops.import_scene.fbx(filepath=source)
except Exception as error:
    fail('import', error)
print('FBX_IMPORTED_OBJECTS ' + str(len(bpy.data.objects)), flush=True)

saved = {}
for material in list(bpy.data.materials):
    if material is None or not material.use_nodes:
        continue
    tree = material.node_tree
    principled = None
    image_node = None
    for node in tree.nodes:
        if node.type == 'BSDF_PRINCIPLED' and principled is None:
            principled = node
        if node.type == 'TEX_IMAGE' and node.image is not None:
            # ベースカラーへつながっている画像を優先する。
            linked = any(link.from_node == node
                         for link in tree.links)
            if image_node is None or linked:
                image_node = node
    if image_node is None or image_node.image is None:
        # テクスチャ無し・マテリアル色だけのモデル。単色画像を
        # 作って接続しないと、MV1化で色が落ちて白くなる。
        if principled is None:
            continue
        base_input = principled.inputs.get('Base Color')
        color = tuple(base_input.default_value) if base_input else \
            (1.0, 1.0, 1.0, 1.0)
        material.diffuse_color = color
        image = bpy.data.images.new(
            stem + '_' + re.sub(r'[^A-Za-z0-9_.-]+', '_',
                                material.name) + '.png',
            width=4, height=4, alpha=True)
        image.pixels = list(color) * 16
        image_node = tree.nodes.new('ShaderNodeTexImage')
        image_node.image = image
        if base_input is not None and not base_input.links:
            tree.links.new(image_node.outputs['Color'], base_input)
        # UVが無いメッシュは単色でもUVが要るため展開する。
        for obj in bpy.data.objects:
            if obj.type != 'MESH' or \
                    material.name not in [slot.material.name
                                          for slot in obj.material_slots
                                          if slot.material]:
                continue
            if not obj.data.uv_layers:
                bpy.context.view_layer.objects.active = obj
                obj.select_set(True)
                bpy.ops.object.mode_set(mode='EDIT')
                bpy.ops.mesh.select_all(action='SELECT')
                bpy.ops.uv.smart_project(angle_limit=1.15)
                bpy.ops.object.mode_set(mode='OBJECT')
                obj.select_set(False)
    image = image_node.image
    if id(image) not in saved:
        name = re.sub(r'[^A-Za-z0-9_.-]+', '_',
                      os.path.basename(image.name) or 'texture')
        if '.' not in name:
            name += '.png'
        path = os.path.join(texture_dir, stem + '_' + name)
        try:
            image.filepath_raw = path
            image.file_format = 'PNG' if path.lower().endswith('.png') \
                else image.file_format
            image.save()
        except Exception:
            try:
                image.save_render(path)
            except Exception as error:
                print('FBX_TEXTURE_SAVE_FAILED ' + repr(error),
                      flush=True)
                continue
        saved[id(image)] = path
        print('FBX_TEXTURE_SAVED ' + path, flush=True)
    # 書き出したファイルを指し直し、標準マテリアルへ接続する。
    try:
        image.filepath = saved[id(image)]
    except Exception:
        pass
    if principled is None:
        principled = tree.nodes.new('ShaderNodeBsdfPrincipled')
        output = None
        for node in tree.nodes:
            if node.type == 'OUTPUT_MATERIAL':
                output = node
        if output is None:
            output = tree.nodes.new('ShaderNodeOutputMaterial')
        tree.links.new(principled.outputs['BSDF'],
                       output.inputs['Surface'])
    base = principled.inputs.get('Base Color')
    if base is not None and not base.links:
        tree.links.new(image_node.outputs['Color'], base)
    if base is not None and not base.links:
        material.diffuse_color = tuple(base.default_value)
    # 不透明マテリアルへアルファをつなぐとメッシュが抜けるため、
    # 透過設定のマテリアルだけに限る。
    if getattr(material, 'blend_method', 'OPAQUE') != 'OPAQUE':
        alpha = principled.inputs.get('Alpha')
        if alpha is not None and not alpha.links:
            tree.links.new(image_node.outputs['Alpha'], alpha)
print('FBX_TEXTURES %d %s' % (len(saved), texture_dir), flush=True)
try:
    try:
        bpy.ops.export_scene.fbx(
            filepath=destination, use_selection=False,
            object_types={'ARMATURE', 'MESH', 'EMPTY'},
            add_leaf_bones=False, bake_anim=True, path_mode='COPY',
            embed_textures=True, axis_forward='-Z', axis_up='Y')
    except TypeError:
        bpy.ops.export_scene.fbx(
            filepath=destination, use_selection=False,
            object_types={'ARMATURE', 'MESH', 'EMPTY'},
            add_leaf_bones=False, bake_anim=True, path_mode='COPY',
            axis_forward='-Z', axis_up='Y')
except Exception as error:
    fail('export', error)
if not os.path.isfile(destination) or os.path.getsize(destination) == 0:
    fail('export', RuntimeError('FBXが書かれませんでした'))
print('FBX_EMBED_OK ' + str(os.path.getsize(destination)), flush=True)
"""

    def _run_blender_fbx_embed(self, blender, fbx_path, output_path,
                               timeout_seconds=600):
        """Blenderを窓なしで実行し、テクスチャ埋め込みFBXを作る。"""
        script_dir = Path(__file__).resolve().parent / "cache"
        try:
            script_dir.mkdir(parents=True, exist_ok=True)
            script_path = script_dir / "embed_fbx_textures.py"
            script_path.write_text(self._fbx_embed_blender_script(),
                                   encoding="utf-8")
        except OSError as error:
            return False, f"変換スクリプトを書けません: {error}"
        command = [str(blender), "--background", "--python",
                   str(script_path), "--", str(fbx_path),
                   str(output_path)]
        self._post_to_ui(self.log, "実行: " + " ".join(command))
        try:
            popen_kwargs = self._hidden_process_kwargs()
            if not sys.platform.startswith("win"):
                popen_kwargs["start_new_session"] = True
            process = subprocess.Popen(
                command, cwd=str(self.repository_root),
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, encoding="utf-8", errors="replace",
                bufsize=1, **popen_kwargs)
        except OSError as error:
            return False, f"Blenderを起動できません: {error}"
        output_lines = []
        deadline = time.monotonic() + timeout_seconds
        try:
            for line in process.stdout:
                if time.monotonic() > deadline:
                    process.kill()
                    return False, "Blender変換が時間切れになりました。"
                line = line.rstrip()
                if not line:
                    continue
                output_lines.append(line)
                if line.startswith("FBX_TEXTURES "):
                    parts = line.split(" ", 2)
                    try:
                        count = int(parts[1])
                    except (IndexError, ValueError):
                        count = 0
                    if count > 0:
                        self._post_to_ui(
                            self.log,
                            f"テクスチャを{count}件、モデルと同じ"
                            "フォルダへ書き出してFBXへ埋め込み"
                            "ました。", "ok")
                    else:
                        self._post_to_ui(
                            self.log,
                            "警告: 書き出せたテクスチャが0件です。"
                            "元のFBXにテクスチャが含まれているか、"
                            "同じフォルダ以下に画像があるか確認して"
                            "ください。", "warning")
                elif line.startswith("FBX_TEXTURE_SAVE_FAILED"):
                    self._post_to_ui(self.log, line, "warning")
            return_code = process.wait()
        except OSError as error:
            return False, f"Blender変換に失敗しました: {error}"
        errors = [line for line in output_lines
                  if line.startswith("FBX_ERROR ")]
        if errors:
            return False, errors[-1][len("FBX_ERROR "):]
        if return_code == 0 and output_path.exists() and \
                output_path.stat().st_size > 0:
            return True, ""
        tail = output_lines[-1] if output_lines else ""
        return False, (f"Blender変換に失敗しました"
                       f"（終了コード {return_code}）"
                       + (f": {tail}" if tail else ""))

    def _run_glb_to_fbx_fallback(self, glb_path, output_path):
        """同梱の変換スクリプトでGLB/glTFをFBXへ変換する。

        Blenderが無い環境向けのフォールバック。マテリアル色と
        テクスチャ参照をFBXへ書き出す。
        """
        script = (self.repository_root / "tools" / "glb_to_fbx.py")
        if not script.is_file():
            return False, f"変換スクリプトが見つかりません: {script}"
        command = [sys.executable, str(script), str(glb_path),
                   str(output_path)]
        self._post_to_ui(self.log, "実行: " + " ".join(command))
        try:
            result = subprocess.run(
                command, cwd=str(self.repository_root),
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, encoding="utf-8", errors="replace",
                timeout=300, **self._hidden_process_kwargs())
        except (OSError, subprocess.TimeoutExpired) as error:
            return False, f"GLB変換に失敗しました: {error}"
        lines = [line for line in (result.stdout or "").splitlines()
                 if line.strip()]
        for line in lines:
            if line.startswith("GLB_TEXTURE_SAVED"):
                self._post_to_ui(self.log, line, "ok")
        if result.returncode == 0 and output_path.exists() and \
                output_path.stat().st_size > 0:
            return True, ""
        errors = [line for line in lines
                  if line.startswith("GLB_ERROR")]
        detail = errors[-1][len("GLB_ERROR "):] if errors else \
            (lines[-1] if lines else "")
        return False, (f"GLB変換に失敗しました"
                       f"（終了コード {result.returncode}）"
                       + (f": {detail}" if detail else ""))

    def convert_fbx(self, model_path, source_path):
        """FBX/GLBをMV1へ変換し、設定へ反映まで行う。

        以前はDxLibModelViewerを開くだけで、保存と設定への反映を
        手作業に任せていたため「変換を押したのにMV1にならない」
        状態になっていた。VRMポン入れと同じ自動変換経路を使い、
        成功したらモデル欄へ相対パスを入れて保存する。
        """
        if getattr(self, "fbx_conversion_running", False) or \
                self.vrm_job is not None:
            self.log("モデル変換が既に実行中です。終わってから"
                     "もう一度押してください。", "warning")
            return
        source_value = self.get_value(source_path)
        if not source_value:
            self.log("先に「FBX/GLB取込」でモデルを指定してください。", "warning")
            messagebox.showwarning(
                "MV1へ変換",
                "先に「FBX/GLB取込」でモデルを指定してください。")
            return
        if source_value.lower().endswith(".vrm"):
            derived = self.resolve_path(source_value).with_suffix(".fbx")
            if not derived.exists():
                self.log("VRMから変換したFBXがまだありません。先に"
                         "「VRM→FBX変換（Blender）」を実行してください。",
                         "warning")
                messagebox.showwarning(
                    "MV1へ変換",
                    "VRMから変換したFBXがまだありません。先に"
                    "「VRM→FBX変換（Blender）」を実行してください。")
                return
            source_value = self.to_relative_path(derived)
        fbx_path = self.resolve_path(source_value)
        if not fbx_path.exists():
            self.log(f"変換失敗: 元モデルが見つかりません: "
                     f"{source_value}", "error")
            messagebox.showerror(
                "MV1へ変換",
                f"元モデルが見つかりません。\n{source_value}\n"
                "「FBX/GLB取込」で取り込み直してください。")
            return
        viewer = self.find_model_viewer()
        if viewer is None:
            chosen = filedialog.askopenfilename(
                title="DxLibModelViewer.exe を選ぶ",
                filetypes=[("実行ファイル", "*.exe"),
                           ("すべてのファイル", "*.*")])
            if not chosen:
                self.log("変換失敗: DxLibModelViewerが見つかり"
                         "ません。DxLib公式のモデルビューアを"
                         "用意してください。", "error")
                messagebox.showerror(
                    "MV1へ変換",
                    "DxLibModelViewerが見つかりません。DxLib公式の"
                    "モデルビューアを用意してから、もう一度"
                    "「MV1へ変換」を押してください。")
                return
            viewer = Path(chosen)
            self.editor_settings["modelViewerPath"] = str(viewer)
            self.save_editor_settings()
        blender = self.find_blender()
        self.fbx_conversion_running = True
        self.vrm_job_cancelled = False
        self.log(f"MV1へ変換します: {source_value}")

        def finish(success, message, mv1_path=None):
            self.fbx_conversion_running = False
            if not success:
                self.log(f"変換失敗: {message}", "error")
                messagebox.showerror("MV1へ変換",
                                     f"変換に失敗しました。\n{message}")
                return
            self.set_value(model_path, self.to_relative_path(mv1_path),
                           record_history=False)
            for text, level in self._verify_mv1_textures(mv1_path):
                self.log(text, level)
            if self.save_config(create_backup=False):
                self.log("MV1へ変換して設定へ保存しました: "
                         + self.to_relative_path(mv1_path)
                         + "。ゲーム再起動で反映されます。", "ok")
            else:
                self.log("MV1へ変換しました: "
                         + self.to_relative_path(mv1_path)
                         + "。ただし設定の保存に失敗しました。",
                         "warning")
            self.refresh_inspector()

        def worker():
            target = fbx_path
            if fbx_path.suffix.lower() in (".glb", ".gltf"):
                # GLB/glTFはまずFBXへ変換する。Blenderがあれば
                # テクスチャ埋め込みまで行い、無ければ同梱の
                # 変換スクリプトでFBXを作る。どちらも失敗したら
                # 理由を表示して止める（白いモデルのまま進めない）。
                converted = fbx_path.with_suffix(".fbx")
                success = False
                reason = ""
                if blender is not None:
                    self._post_to_ui(
                        self.log,
                        "BlenderでGLBをテクスチャ埋め込みFBXへ"
                        "変換します…")
                    success, reason = self._run_blender_fbx_embed(
                        blender, fbx_path, converted)
                    if not success:
                        self._post_to_ui(
                            self.log,
                            "BlenderでのGLB変換に失敗したため、"
                            f"同梱スクリプトで変換します: {reason}",
                            "warning")
                if not success:
                    success, reason = self._run_glb_to_fbx_fallback(
                        fbx_path, converted)
                if not success:
                    self._post_to_ui(finish, False, reason)
                    return
                target = converted
                self._post_to_ui(
                    self.log,
                    "GLBからFBXを用意しました: "
                    + self.to_relative_path(converted), "ok")
            elif blender is not None and \
                    fbx_path.suffix.lower() == ".fbx":
                # テクスチャがサブフォルダ参照や未接続マテリアルの
                # ままだとMV1へ埋め込まれず白くなるため、VRM変換と
                # 同じ対策（書き出し・接続・埋め込み）を先に通す。
                embedded = fbx_path.with_name(
                    fbx_path.stem + "_embedded.fbx")
                self._post_to_ui(
                    self.log,
                    "Blenderでテクスチャを埋め込んだFBXへ整えます…")
                success, reason = self._run_blender_fbx_embed(
                    blender, fbx_path, embedded)
                if success:
                    target = embedded
                    self._post_to_ui(
                        self.set_value, source_path,
                        self.to_relative_path(embedded),
                        record_history=False)
                    self._post_to_ui(
                        self.log,
                        "テクスチャ埋め込みFBXを用意しました: "
                        + self.to_relative_path(embedded), "ok")
                else:
                    self._post_to_ui(
                        self.log,
                        "テクスチャ埋め込みに失敗したため元のFBXで"
                        f"変換します: {reason}", "warning")
            else:
                self._post_to_ui(
                    self.log,
                    "Blenderが見つからないため、テクスチャ埋め込みを"
                    "行わずに変換します。白くなる場合はBlenderを"
                    "入れてください。", "warning")
            # ビューアの保存名は開いたFBXと同名になるため、
            # まずその名前で待ち、成功後に元の名前へ揃える。
            saved_mv1 = target.with_suffix(".mv1")
            success, reason = self._convert_fbx_to_mv1(
                viewer, target, saved_mv1,
                retry_hint="もう一度「MV1へ変換」を押してください。")
            if not success:
                self._post_to_ui(finish, False, reason)
                return
            mv1_path = fbx_path.with_suffix(".mv1")
            if saved_mv1.resolve() != mv1_path.resolve():
                try:
                    saved_mv1.replace(mv1_path)
                except OSError as error:
                    self._post_to_ui(
                        self.log,
                        f"MV1の名前を揃えられませんでした: {error}",
                        "warning")
                    mv1_path = saved_mv1
            self._post_to_ui(finish, True, "", mv1_path)

        threading.Thread(target=worker, daemon=True).start()

    # ------------------------------------------------------------------
    # VRMポン入れ
    # ------------------------------------------------------------------
    @staticmethod
    def _hidden_process_kwargs():
        """コンソール窓を出さずに子プロセスを起動するための指定。

        blender.exe はコンソールアプリのため、そのまま起動すると
        コマンドウィンドウが出て、出力もそちらへ流れてしまう。
        Windowsでは CREATE_NO_WINDOW と SW_HIDE の両方を指定し、
        出力はパイプ経由でエディタConsoleへ流す。
        """
        kwargs = {}
        if sys.platform.startswith("win"):
            startupinfo = subprocess.STARTUPINFO()
            startupinfo.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startupinfo.wShowWindow = subprocess.SW_HIDE
            kwargs["startupinfo"] = startupinfo
            kwargs["creationflags"] = subprocess.CREATE_NO_WINDOW
        return kwargs

    def _register_vrm_drop_target(self):
        if TkinterDnD is None:
            return
        try:
            self.root.drop_target_register(DND_FILES)
            self.root.dnd_bind("<<Drop>>", self._on_vrm_drop)
        except (tk.TclError, AttributeError):
            self.log("ドラッグ＆ドロップを有効にできませんでした。"
                     "「VRMを入れる」ボタンから選んでください。",
                     "warning")

    def _on_vrm_drop(self, event):
        try:
            paths = self.root.tk.splitlist(event.data)
        except tk.TclError:
            paths = [event.data]
        for path in paths:
            if str(path).lower().endswith(".vrm"):
                self._ask_vrm_target_and_start(Path(path))
                return
        self.log("ドロップされたファイルに .vrm がありません。",
                 "warning")

    def choose_vrm_pon_ire(self):
        chosen = filedialog.askopenfilename(
            title="VRMモデルを選ぶ",
            filetypes=[("VRoidモデル", "*.vrm"),
                       ("すべてのファイル", "*.*")])
        if chosen:
            self._ask_vrm_target_and_start(Path(chosen))

    def _ask_vrm_target_and_start(self, source):
        if self.vrm_job is not None:
            self.log("VRMポン入れは既に実行中です。終わるか、"
                     "キャンセルしてから次を入れてください。", "warning")
            return
        dialog = tk.Toplevel(self.root)
        dialog.title("VRMを入れる")
        dialog.transient(self.root)
        dialog.grab_set()
        ttk.Label(dialog, text=f"{source.name} をどちらへ入れますか？"
                  ).pack(padx=12, pady=(12, 6), anchor=tk.W)
        default = (f"enemy:{self.selected_enemy_type}"
                   if self.selected_node == "enemy" or
                   self.selected_node.startswith("enemy:")
                   else "player")
        target_var = tk.StringVar(value=default)
        target_choices = (("player", "プレイヤー"),
                          ("enemy", "敵（全タイプ共通）")) + tuple(
            (f"enemy:{key}", f"敵 {label}")
            for key, label in self.ENEMY_TYPE_LABELS)
        for value, text in target_choices:
            ttk.Radiobutton(dialog, text=text, value=value,
                            variable=target_var).pack(
                                padx=12, anchor=tk.W)
        ttk.Label(dialog, text="取り込み・揺れもの・大きさ・向き・足元は"
                               "自動で合わせ、Blenderがあれば変換も"
                               "バックグラウンドで自動実行します。"
                  ).pack(padx=12, pady=6, anchor=tk.W)
        buttons = ttk.Frame(dialog)
        buttons.pack(padx=12, pady=(6, 12), anchor=tk.E)

        def start():
            target = target_var.get()
            dialog.destroy()
            self.start_vrm_pon_ire(source, target)

        ttk.Button(buttons, text="入れる", command=start).pack(
            side=tk.LEFT, padx=2)
        ttk.Button(buttons, text="キャンセル",
                   command=dialog.destroy).pack(side=tk.LEFT, padx=2)

    def _set_vrm_status(self, text, percent=None, running=False,
                        finished=False, prefix="VRMポン入れ"):
        if self.vrm_status_label is not None:
            self.vrm_status_label.configure(text=f"{prefix}: {text}")
        if self.vrm_progress is not None and percent is not None:
            self.vrm_progress.configure(value=max(0, min(100, percent)))
        if self.vrm_cancel_button is not None:
            self.vrm_cancel_button.configure(
                state=tk.NORMAL if running else tk.DISABLED)
        if self.vrm_preview_button is not None:
            self.vrm_preview_button.configure(
                state=tk.NORMAL if finished else tk.DISABLED)
        if self.vrm_flip_button is not None:
            self.vrm_flip_button.configure(
                state=tk.NORMAL if finished else tk.DISABLED)

    @staticmethod
    def _ascii_stem(name):
        stem = re.sub(r"[^A-Za-z0-9_-]+", "_", name).strip("_-")
        return stem or "vrm_model"

    @classmethod
    def _vrm_bounds(cls, path):
        """GLBのアクセサ最小・最大から身長と足元を軽く見積もる。

        頂点全体は読まず、POSITIONアクセサのmin/maxとノード変換
        だけを使う。スキニングのバインドポーズ前提の概算であり、
        MV1変換後に実測値で直す。
        """
        parsed = cls._read_glb(path)
        if parsed is None:
            return None
        gltf, _binary = parsed
        accessors = gltf.get("accessors", []) or []
        meshes = gltf.get("meshes", []) or []
        nodes = gltf.get("nodes", []) or []

        def node_matrix(node):
            if isinstance(node.get("matrix"), list) and \
                    len(node["matrix"]) == 16:
                m = [float(v) for v in node["matrix"]]
                # glTFは列優先。行優先の4x4へ並べ替える。
                return [[m[c * 4 + r] for c in range(4)]
                        for r in range(4)]
            tx, ty, tz = [float(v) for v in
                          (node.get("translation") or [0, 0, 0])[:3]]
            qx, qy, qz, qw = [float(v) for v in
                              (node.get("rotation") or [0, 0, 0, 1])[:4]]
            sx, sy, sz = [float(v) for v in
                          (node.get("scale") or [1, 1, 1])[:3]]
            rot = [
                [1 - 2 * (qy * qy + qz * qz), 2 * (qx * qy - qz * qw),
                 2 * (qx * qz + qy * qw)],
                [2 * (qx * qy + qz * qw), 1 - 2 * (qx * qx + qz * qz),
                 2 * (qy * qz - qx * qw)],
                [2 * (qx * qz - qy * qw), 2 * (qy * qz + qx * qw),
                 1 - 2 * (qx * qx + qy * qy)],
            ]
            return [
                [rot[0][0] * sx, rot[0][1] * sy, rot[0][2] * sz, tx],
                [rot[1][0] * sx, rot[1][1] * sy, rot[1][2] * sz, ty],
                [rot[2][0] * sx, rot[2][1] * sy, rot[2][2] * sz, tz],
                [0.0, 0.0, 0.0, 1.0],
            ]

        def multiply(a, b):
            return [[sum(a[r][k] * b[k][c] for k in range(4))
                     for c in range(4)] for r in range(4)]

        identity = [[1.0 if r == c else 0.0 for c in range(4)]
                    for r in range(4)]
        world = {}

        def compute(index, parent):
            if index in world or not (0 <= index < len(nodes)):
                return
            matrix = multiply(parent, node_matrix(nodes[index]))
            world[index] = matrix
            for child in nodes[index].get("children", []) or []:
                if isinstance(child, int):
                    compute(child, matrix)

        scenes = gltf.get("scenes", []) or []
        roots = []
        if scenes:
            roots = scenes[gltf.get("scene", 0) % len(scenes)].get(
                "nodes", []) or []
        for root_index in roots:
            if isinstance(root_index, int):
                compute(root_index, identity)
        for index in range(len(nodes)):
            compute(index, identity)

        minimum = [float("inf")] * 3
        maximum = [float("-inf")] * 3
        found = False
        for index, node in enumerate(nodes):
            mesh_index = node.get("mesh")
            if not isinstance(mesh_index, int) or \
                    not (0 <= mesh_index < len(meshes)):
                continue
            matrix = world.get(index, identity)
            for primitive in meshes[mesh_index].get("primitives", []) or []:
                accessor_index = (primitive.get("attributes", {}) or {}
                                  ).get("POSITION")
                if not isinstance(accessor_index, int) or \
                        not (0 <= accessor_index < len(accessors)):
                    continue
                accessor = accessors[accessor_index]
                low = accessor.get("min")
                high = accessor.get("max")
                if not (isinstance(low, list) and isinstance(high, list)
                        and len(low) >= 3 and len(high) >= 3):
                    continue
                for corner in range(8):
                    point = [float(high[axis] if corner & (1 << axis)
                                   else low[axis]) for axis in range(3)]
                    transformed = [
                        sum(matrix[r][k] * point[k] for k in range(3))
                        + matrix[r][3] for r in range(3)]
                    for axis in range(3):
                        minimum[axis] = min(minimum[axis],
                                            transformed[axis])
                        maximum[axis] = max(maximum[axis],
                                            transformed[axis])
                    found = True
        if not found:
            return None
        return {"min": minimum, "max": maximum,
                "height": maximum[1] - minimum[1]}

    def start_vrm_pon_ire(self, source, target="player",
                          auto_convert=True):
        """VRMを1つ入れて、割り当て・保存・変換まで自動で進める。"""
        if self.vrm_job is not None:
            self.log("VRMポン入れは既に実行中です。", "warning")
            return False
        source = Path(source)
        if not source.exists() or source.suffix.lower() != ".vrm":
            self.log(f"VRMファイルが見つかりません: {source}", "error")
            return False
        if target != "player" and not target.startswith("enemy"):
            target = "player"
        base = self._target_base_path(target)
        self.vrm_job_cancelled = False
        self._set_vrm_status("取り込み中…", 5, running=True)
        stem = self._ascii_stem(source.stem)
        base_dir = (self.repository_root / "assets" / "models" /
                    "imported")
        destination_dir = base_dir / stem
        suffix = 2
        while destination_dir.exists():
            existing = destination_dir / f"{stem}.vrm"
            if existing.exists() and \
                    existing.stat().st_size == source.stat().st_size:
                break
            destination_dir = base_dir / f"{stem}_{suffix}"
            suffix += 1
        destination = destination_dir / f"{destination_dir.name}.vrm"
        try:
            destination_dir.mkdir(parents=True, exist_ok=True)
            if source.resolve() != destination.resolve():
                shutil.copy2(source, destination)
        except OSError as error:
            self._set_vrm_status(f"取り込めませんでした: {error}", 0)
            self.log(f"VRMを取り込めません: {error}", "error")
            return False
        relative = self.to_relative_path(destination)
        if stem != source.stem:
            self.log(f"ファイル名を英数字へ変えて取り込みました: "
                     f"{source.name} → {destination.name}")
        # メタ情報・ライセンス
        meta = self._vrm_metadata(destination)
        if meta is None:
            self.log("VRMのメタ情報を読めませんでした。ファイルが"
                     "壊れている可能性があります。", "warning")
        else:
            self.log(f"VRM: {meta['title'] or destination.name} / "
                     f"作者: {meta['author'] or '（不明）'} / "
                     f"{meta['specVersion']}"
                     + (f" / バージョン: {meta['version']}"
                        if meta["version"] else ""), "ok")
            license_text = meta["license"] or meta["licenseUrl"]
            if license_text:
                self.log(f"ライセンス表記: {license_text}", "warning")
            if meta["commercialUsage"] or meta["avatarPermission"]:
                self.log(f"利用条件: 商用利用={meta['commercialUsage'] or '不明'}"
                         f" / 利用者区分={meta['avatarPermission'] or '不明'}",
                         "warning")
            self.log("利用条件（商用利用・改変・再配布など）はモデル"
                     "ごとのライセンス表記に従ってください。", "warning")
        # 揺れもの
        spring_chains = self._vrm_spring_bones(destination)
        self.set_value((*base, "springBones"),
                       {"enabled": True, "unitScale": 100.0,
                        "chains": spring_chains},
                       record_history=False)
        if spring_chains:
            bone_count = sum(len(chain["bones"])
                             for chain in spring_chains)
            self.log(f"揺れもの: {len(spring_chains)}チェーン / "
                     f"{bone_count}ボーンを読み取りました。", "ok")
        else:
            self.log("このVRMには揺れもの設定がありませんでした。")
        # 大きさ・足元・向き（変換前はcm単位前提の仮値）
        bounds = self._vrm_bounds(destination)
        height_m = bounds["height"] if bounds else 1.6
        min_y_m = bounds["min"][1] if bounds else 0.0
        if not (0.3 <= height_m <= 4.0):
            height_m = 1.6
            min_y_m = 0.0
        target_height = (1.7 if target == "player"
                         else 2.7 if target in ("enemy:heavy",
                                                "enemy:boss")
                         else 1.85)
        scale = target_height / (height_m * 100.0)
        foot_offset = -min_y_m * 100.0 * scale
        self._apply_vrm_transform(target, scale, foot_offset)
        self.set_value((*base, "modelSourcePath"), relative,
                       record_history=False)
        self.set_value((*base, "modelPath"), relative,
                       record_history=False)
        # 既存アニメーションは別モデルの骨前提のため外す。
        # 空欄ならゲーム側は静止ポーズ＋上下動の代替表示になる。
        cleared = []
        animations = self.get_value((*base, "animations"))
        for key, value in list(animations.items()):
            if isinstance(value, dict) and value.get("path"):
                cleared.append(value["path"])
                value["path"] = ""
        self.mark_dirty()
        self.push_history()
        self.save_config(create_backup=False)
        self.select_node("enemy" if target.startswith("enemy")
                         else target)
        self.refresh_inspector()
        self.update_project_panel(relative, relative)
        self.draw_preview(force=True)
        label = self._target_label(target)
        self.log(f"VRMを{label}へ入れて保存しました: {relative} "
                 f"(身長約{height_m:.2f}m → 高さ{target_height:.1f}m、"
                 f"scale={scale:.4f}、足元オフセット={foot_offset:.3f}m)",
                 "ok")
        self.log("アニメーション: 既存アニメーションは別モデルの骨"
                 "前提のため外しました"
                 + (f"（{', '.join(cleared)}）" if cleared else "")
                 + "。このモデル用のアニメーションを割り当てるまでは、"
                   "静止ポーズに上下動・前傾を付けた代替表示で"
                   "待機・移動します。表情は持ち込めません。",
                 "warning")
        job = {"target": target, "vrm_path": destination,
               "relative": relative, "height_m": height_m,
               "target_height": target_height}
        self.vrm_job = job
        if not auto_convert:
            self._finish_vrm_pon_ire(
                job, False,
                "あと足りないもの: Blender＋VRM Add-onでのFBX変換と、"
                "DxLibModelViewerでのMV1変換です。")
            return True
        blender = self.find_blender()
        if blender is None:
            self._finish_vrm_pon_ire(
                job, False,
                "あと足りないもの: Blender（とVRM Add-on）です。"
                "入れたらもう一度「VRMを入れる」から同じファイルを"
                "選ぶと、変換まで自動で進みます。")
            return True
        self._set_vrm_status(
            "BlenderでFBXへ変換中（バックグラウンド）…", 25,
            running=True)
        self.log("Blender変換をバックグラウンドで開始します。"
                 "Blenderの画面やコンソール窓は開きません。"
                 "出力はこのConsoleへ出ます。")
        threading.Thread(
            target=self._vrm_pon_ire_worker, args=(job, blender),
            daemon=True).start()
        return True

    def _apply_vrm_transform(self, target, scale, foot_offset):
        if target == "player":
            self.set_value(("player", "scale"), round(scale, 6),
                           record_history=False)
            offset = dict(self.get_value(("player", "offset")))
            offset["y"] = round(foot_offset, 4)
            self.set_value(("player", "offset"), offset,
                           record_history=False)
            self.set_value(("player", "yawOffsetDegrees"), 180.0,
                           record_history=False)
        elif target.startswith("enemy:"):
            # 種類別モデルはその種類だけ大きさ・足元・向きを合わせる。
            key = target.split(":", 1)[1]
            ratio = {"melee": 1.0, "shooter": 1.05, "heavy": 1.0,
                     "shield": 1.0, "boss": 1.0}.get(key, 1.0)
            base = ("enemy", "types", key)
            self.set_value((*base, "scale"), round(scale * ratio, 6),
                           record_history=False)
            offset = dict(self.get_value((*base, "offset")))
            offset["y"] = round(foot_offset * ratio, 4)
            self.set_value((*base, "offset"), offset,
                           record_history=False)
            self.set_value((*base, "yawOffsetDegrees"), 180.0,
                           record_history=False)
            self.set_value((*base, "pitchOffsetDegrees"), 0.0,
                           record_history=False)
            self.set_value((*base, "rollOffsetDegrees"), 0.0,
                           record_history=False)
        else:
            for key, ratio in (("melee", 1.0), ("shooter", 1.05),
                               ("heavy", 1.65), ("shield", 1.0),
                               ("boss", 1.65)):
                base = ("enemy", "types", key)
                self.set_value((*base, "scale"),
                               round(scale * ratio, 6),
                               record_history=False)
                offset = dict(self.get_value((*base, "offset")))
                offset["y"] = round(foot_offset * ratio, 4)
                self.set_value((*base, "offset"), offset,
                               record_history=False)
            self.set_value(("enemy", "yawOffsetDegrees"), 180.0,
                           record_history=False)
            self.set_value(("enemy", "pitchOffsetDegrees"), 0.0,
                           record_history=False)
            self.set_value(("enemy", "rollOffsetDegrees"), 0.0,
                           record_history=False)

    def _vrm_blender_script(self):
        # 工場出荷設定へ戻すと、入れた拡張機能の有効化状態まで
        # 落ちてしまうため使わない。既存オブジェクトの削除で空にする。
        return """import addon_utils
import bpy
import os
import re
import sys
import traceback

argv = sys.argv[sys.argv.index('--') + 1:]
source, destination = argv[0], argv[1]


def fail(stage, error):
    print('VRM_ERROR ' + stage + ': ' + repr(error), flush=True)
    traceback.print_exc()
    sys.exit(4 if stage == 'import' else 5)


def vrm_operator():
    try:
        operator = bpy.ops.import_scene.vrm
        operator.get_rna_type()
        return operator
    except Exception:
        return None



def ascii_stem(name):
    stem = re.sub(r'[^0-9A-Za-z_-]+', '_', name).strip('_-')
    return stem or 'model'


def collect_image_candidates(node_tree, visited=None):
    # MToon等のグループ内も含め、画像テクスチャ候補を集める。
    # メインカラー系の入力へつながるものを優先し、
    # 法線・陰影・発光などは避ける。
    candidates = []
    if node_tree is None:
        return candidates
    if visited is None:
        visited = set()
    if id(node_tree) in visited:
        return candidates
    visited.add(id(node_tree))
    links = list(getattr(node_tree, 'links', []))
    for node in list(getattr(node_tree, 'nodes', [])):
        node_type = getattr(node, 'type', '')
        if node_type == 'GROUP':
            candidates.extend(collect_image_candidates(
                getattr(node, 'node_tree', None), visited))
            continue
        if node_type != 'TEX_IMAGE':
            continue
        image = getattr(node, 'image', None)
        if image is None:
            continue
        score = 1
        label = (getattr(node, 'label', '') + ' '
                 + getattr(node, 'name', '')).lower()
        if 'main' in label or 'diffuse' in label or 'albedo' in label:
            score += 10
        for link in links:
            if getattr(link, 'from_node', None) is not node:
                continue
            socket = getattr(
                getattr(link, 'to_socket', None), 'name', '').lower()
            if any(word in socket for word in (
                    'main tex', 'main texture', 'base color',
                    'diffuse', 'albedo')):
                score += 20
            elif socket == 'color':
                score += 8
            elif any(word in socket for word in (
                    'normal', 'shade', 'emission', 'matcap', 'rim',
                    'outline', 'alpha', 'bump', 'roughness',
                    'metallic')):
                score -= 20
        uv_map = ''
        for link in links:
            if getattr(link, 'to_node', None) is not node:
                continue
            if getattr(getattr(link, 'to_socket', None),
                       'name', '') != 'Vector':
                continue
            from_node = getattr(link, 'from_node', None)
            if getattr(from_node, 'type', '') == 'UVMAP':
                uv_map = getattr(from_node, 'uv_map', '') or ''
        candidates.append((score, image, uv_map))
    return candidates


def save_texture_image(image, index, texture_dir, stem):
    # VRM内蔵テクスチャはパックされたままではFBX/MV1から
    # 参照できないため、モデルと同じフォルダへPNGで書き出す。
    # 連番で同名衝突を避け、名前は英数字だけにする。
    filename = '%s_tex%02d.png' % (stem, index)
    path = os.path.join(texture_dir, filename)
    try:
        image.file_format = 'PNG'
    except Exception:
        pass
    image.filepath_raw = path
    try:
        image.save()
    except Exception:
        image.save_render(path)
    if not os.path.isfile(path) or os.path.getsize(path) == 0:
        raise RuntimeError('テクスチャを書き出せませんでした: ' + path)
    try:
        # '//名前' のような相対参照は、ビューアでは解決できても
        # ゲーム側で解決できず白くなることがあるため絶対パスにする。
        image.filepath = path
        image.reload()
    except Exception:
        pass
    print('VRM_TEXTURE ' + filename, flush=True)
    return filename


def image_alpha_range(image):
    # 縮小コピーでアルファの範囲だけ見る。全画素を読むと重いため。
    # 戻り値は (最小, 最大)。読めなければ None。
    try:
        probe = image.copy()
        try:
            probe.scale(64, 64)
            pixels = list(probe.pixels)
        finally:
            bpy.data.images.remove(probe)
    except Exception:
        return None
    alphas = pixels[3::4]
    if not alphas:
        return None
    return min(alphas), max(alphas)


def rewire_material(material, image, uv_map):
    # MToon等の専用シェーダーはFBX書き出しで画像参照が
    # 落ちるため、標準のPrincipled BSDFへつなぎ直す。
    if not getattr(material, 'use_nodes', False):
        return
    # 元の透過方式を控える。不透明マテリアルへ無条件にAlphaを
    # つなぐと、テクスチャのアルファが0の部分まで消えて
    # メッシュが抜けて見える（髪の切り抜き等だけが対象）。
    blend_method = getattr(material, 'blend_method', '')
    surface_method = getattr(material, 'surface_render_method', '')
    was_transparent = blend_method in ('BLEND', 'CLIP', 'HASHED') \
        or surface_method == 'BLENDED'
    # 髪・スカート等の薄い板ポリゴンは両面表示が前提のため、
    # 裏面カリングを切っておく。FBX側で落ちてもゲーム側で補う。
    try:
        material.use_backface_culling = False
    except Exception:
        pass
    node_tree = getattr(material, 'node_tree', None)
    if node_tree is None:
        return
    diffuse = tuple(getattr(material, 'diffuse_color',
                            (1.0, 1.0, 1.0, 1.0)))
    if len(diffuse) < 4:
        diffuse = diffuse + (1.0,) * (4 - len(diffuse))
    node_tree.nodes.clear()
    output = node_tree.nodes.new('ShaderNodeOutputMaterial')
    principled = node_tree.nodes.new('ShaderNodeBsdfPrincipled')
    node_tree.links.new(principled.outputs['BSDF'],
                        output.inputs['Surface'])
    base_input = principled.inputs['Base Color']
    roughness = principled.inputs.get('Roughness')
    if roughness is not None:
        roughness.default_value = 1.0
    if image is None:
        base_input.default_value = diffuse
        return
    texture = node_tree.nodes.new('ShaderNodeTexImage')
    texture.image = image
    if uv_map:
        uv_node = node_tree.nodes.new('ShaderNodeUVMap')
        uv_node.uv_map = uv_map
        node_tree.links.new(uv_node.outputs['UV'],
                            texture.inputs['Vector'])
    node_tree.links.new(texture.outputs['Color'], base_input)
    alpha_input = principled.inputs.get('Alpha')
    alpha_range = image_alpha_range(image) if was_transparent else None
    # アルファが全て0のテクスチャは、つなぐと全体が消えるため外す。
    alpha_usable = alpha_range is None or alpha_range[1] > 0.02
    if was_transparent and alpha_usable and alpha_input is not None \
            and 'Alpha' in texture.outputs:
        node_tree.links.new(texture.outputs['Alpha'], alpha_input)
        try:
            # 切り抜きの閾値が高いと毛先などが欠けて見えるため下げる。
            material.alpha_threshold = 0.1
        except Exception:
            pass
        try:
            material.blend_method = blend_method or 'BLEND'
        except Exception:
            pass
    else:
        # 不透明として書き出す。切り抜き以外で消えないようにする。
        try:
            material.blend_method = 'OPAQUE'
        except Exception:
            pass
        try:
            material.surface_render_method = 'DITHERED'
        except Exception:
            pass
        if was_transparent and not alpha_usable:
            print('VRM_ALPHA_SKIPPED ' + str(
                getattr(material, 'name', '')), flush=True)
    try:
        material.diffuse_color = (1.0, 1.0, 1.0, 1.0)
    except Exception:
        pass


def mesh_stats(stage):
    objects = list(bpy.data.objects)
    meshes = [obj for obj in objects
              if getattr(obj, 'type', '') == 'MESH']
    vertices = 0
    polygons = 0
    for obj in meshes:
        data = getattr(obj, 'data', None)
        vertices += len(getattr(data, 'vertices', []) or [])
        polygons += len(getattr(data, 'polygons', []) or [])
    hidden = sum(1 for obj in objects
                 if getattr(obj, 'hide_viewport', False)
                 or getattr(obj, 'hide_render', False))
    negative = sum(1 for obj in objects
                   if any(value < 0 for value in
                          getattr(obj, 'scale', (1, 1, 1))))
    print('VRM_MESH_STATS %s objects=%d meshes=%d vertices=%d '
          'polygons=%d hidden=%d negative_scale=%d'
          % (stage, len(objects), len(meshes), vertices, polygons,
             hidden, negative), flush=True)
    return len(meshes), polygons


def unhide_all_objects():
    # 非表示・選択外のまま書き出しから漏れないよう全て出す。
    # 書き出し自体も use_selection=False で全オブジェクト対象。
    for obj in list(bpy.data.objects):
        try:
            obj.hide_viewport = False
        except Exception:
            pass
        try:
            obj.hide_render = False
        except Exception:
            pass
        try:
            obj.hide_set(False)
        except Exception:
            pass
        try:
            obj.select_set(True)
        except Exception:
            pass


def export_textures_and_materials():
    texture_dir = os.path.dirname(os.path.abspath(destination))
    os.makedirs(texture_dir, exist_ok=True)
    stem = ascii_stem(os.path.splitext(
        os.path.basename(destination))[0])
    materials = []
    seen_materials = set()
    for obj in list(bpy.data.objects):
        data = getattr(obj, 'data', None)
        for material in list(getattr(data, 'materials', []) or []):
            if material is not None and id(material) not in seen_materials:
                seen_materials.add(id(material))
                materials.append(material)
    if not materials:
        materials = list(bpy.data.materials)
    choices = []
    for material in materials:
        candidates = collect_image_candidates(
            getattr(material, 'node_tree', None))
        candidates = [item for item in candidates if item[0] > 0]
        if candidates:
            candidates.sort(key=lambda item: item[0], reverse=True)
            choices.append((material, candidates[0][1],
                            candidates[0][2]))
        else:
            choices.append((material, None, ''))
    saved = {}
    for _material, image, _uv_map in choices:
        if image is None or id(image) in saved:
            continue
        saved[id(image)] = save_texture_image(
            image, len(saved) + 1, texture_dir, stem)
    for material, image, uv_map in choices:
        rewire_material(material, image, uv_map)
    print('VRM_TEXTURES %d %s' % (len(saved), texture_dir),
          flush=True)
    return len(saved)


print('VRM_STAGE import', flush=True)
for obj in list(bpy.data.objects):
    bpy.data.objects.remove(obj, do_unlink=True)

if vrm_operator() is None:
    candidates = []
    for module in addon_utils.modules():
        name = module.__name__
        if name == 'io_scene_vrm' or name.endswith('.vrm'):
            candidates.append(name)
    print('VRM_ADDON_CANDIDATES ' + ','.join(candidates), flush=True)
    for name in candidates:
        try:
            addon_utils.enable(name, default_set=True)
            print('VRM_ADDON_ENABLED ' + name, flush=True)
        except Exception as error:
            print('VRM_ADDON_ENABLE_FAILED ' + name + ': '
                  + repr(error), flush=True)
        if vrm_operator() is not None:
            break
if vrm_operator() is None:
    print('VRM_ADDON_NOT_FOUND', flush=True)
    sys.exit(3)
try:
    bpy.ops.import_scene.vrm(filepath=source)
except Exception as error:
    fail('import', error)
print('VRM_IMPORTED_OBJECTS ' + str(len(bpy.data.objects)),
      flush=True)
mesh_stats('imported')
unhide_all_objects()
print('VRM_STAGE textures', flush=True)
try:
    export_textures_and_materials()
except Exception as error:
    fail('export', error)
mesh_stats('before_export')
print('VRM_STAGE export', flush=True)
try:
    try:
        bpy.ops.export_scene.fbx(
            filepath=destination, use_selection=False,
            object_types={'ARMATURE', 'MESH', 'EMPTY'},
            add_leaf_bones=False, bake_anim=False, path_mode='COPY',
            embed_textures=True,
            axis_forward='-Z', axis_up='Y')
    except TypeError:
        # 古いBlenderでは埋め込み指定が無いため、外部ファイル
        # 参照（モデルと同じフォルダのPNG）だけで書き出す。
        bpy.ops.export_scene.fbx(
            filepath=destination, use_selection=False,
            object_types={'ARMATURE', 'MESH', 'EMPTY'},
            add_leaf_bones=False, bake_anim=False, path_mode='COPY',
            axis_forward='-Z', axis_up='Y')
except Exception as error:
    fail('export', error)
if not os.path.isfile(destination) or os.path.getsize(destination) == 0:
    fail('export', RuntimeError('FBXが書かれませんでした: '
                                 + destination))
print('VRM_CONVERT_OK ' + str(os.path.getsize(destination)),
      flush=True)
"""

    def _run_blender_vrm_conversion(self, blender, vrm_path, fbx_path,
                                    timeout_seconds=600):
        """Blenderを窓なしで実行し、出力をConsoleへ流す。

        戻り値は (成功したか, 失敗理由)。キャンセルとタイムアウトで
        プロセスを止める。
        """
        script_dir = Path(__file__).resolve().parent / "cache"
        try:
            script_dir.mkdir(parents=True, exist_ok=True)
            script_path = script_dir / "convert_vrm_to_fbx.py"
            script_path.write_text(self._vrm_blender_script(),
                                   encoding="utf-8")
        except OSError as error:
            return False, f"変換スクリプトを書けません: {error}"
        command = [str(blender), "--background", "--python",
                   str(script_path), "--", str(vrm_path), str(fbx_path)]
        self._post_to_ui(self.log, "実行: " + " ".join(command))
        try:
            popen_kwargs = self._hidden_process_kwargs()
            if not sys.platform.startswith("win"):
                popen_kwargs["start_new_session"] = True
            process = subprocess.Popen(
                command, cwd=str(self.repository_root),
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, encoding="utf-8", errors="replace",
                bufsize=1, **popen_kwargs)
        except OSError as error:
            return False, f"Blenderを起動できません: {error}"
        self.vrm_conversion_process = process
        self.vrm_conversion_running = True
        output_lines = []
        deadline = time.monotonic() + timeout_seconds
        timed_out = False

        def stop_process():
            # 子プロセスがパイプを掴んだまま残らないよう、
            # 止まらなければ強制終了まで行う。
            try:
                if sys.platform.startswith("win"):
                    process.terminate()
                else:
                    os.killpg(os.getpgid(process.pid), signal.SIGTERM)
            except (OSError, ProcessLookupError):
                pass
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                try:
                    if sys.platform.startswith("win"):
                        process.kill()
                    else:
                        os.killpg(os.getpgid(process.pid),
                                  signal.SIGKILL)
                except (OSError, ProcessLookupError):
                    pass

        def watchdog():
            nonlocal timed_out
            while process.poll() is None:
                if self.vrm_job_cancelled:
                    stop_process()
                    return
                if time.monotonic() > deadline:
                    timed_out = True
                    stop_process()
                    return
                time.sleep(0.25)

        threading.Thread(target=watchdog, daemon=True).start()
        try:
            for line in process.stdout:
                line = line.rstrip()
                if not line:
                    continue
                output_lines.append(line)
                if line == "VRM_STAGE import":
                    self._post_to_ui(
                        self._set_vrm_status,
                        "BlenderでVRMを読み込み中…", 35, True)
                elif line == "VRM_STAGE textures":
                    self._post_to_ui(
                        self._set_vrm_status,
                        "テクスチャを書き出し中…", 48, True)
                elif line == "VRM_STAGE export":
                    self._post_to_ui(
                        self._set_vrm_status,
                        "BlenderでFBXを書き出し中…", 55, True)
                elif line.startswith("VRM_TEXTURES "):
                    parts = line.split(" ", 2)
                    try:
                        texture_count = int(parts[1])
                    except (IndexError, ValueError):
                        texture_count = 0
                    texture_dir = parts[2] if len(parts) > 2 else ""
                    if texture_count > 0:
                        self._post_to_ui(
                            self.log,
                            f"テクスチャを{texture_count}件、モデルと"
                            f"同じフォルダへ書き出しました: "
                            f"{texture_dir}", "ok")
                    else:
                        self._post_to_ui(
                            self.log,
                            "警告: 書き出せたテクスチャが0件です。"
                            "モデルが白く表示される場合は、元のVRMに"
                            "テクスチャが含まれているか確認して"
                            "ください。", "warning")
                elif line.startswith("VRM_MESH_STATS "):
                    self._post_to_ui(
                        self.log,
                        "メッシュ件数: " + line[len("VRM_MESH_STATS "):]
                        + "（importedとbefore_exportで減っていたら"
                        "変換側、同じならビューア／描画側の問題）")
                elif line.startswith("VRM_ALPHA_SKIPPED "):
                    self._post_to_ui(
                        self.log,
                        "アルファが全て0のため透過を外しました: "
                        + line[len("VRM_ALPHA_SKIPPED "):],
                        "warning")
                elif not line.startswith("VRM_CONVERT_OK") and \
                        line != "VRM_ADDON_NOT_FOUND":
                    self._post_to_ui(self.log, f"[Blender] {line}")
            return_code = process.wait()
        finally:
            self.vrm_conversion_process = None
            self.vrm_conversion_running = False
        if self.vrm_job_cancelled:
            return False, "キャンセルしました。"
        if timed_out:
            return False, (f"Blender変換が{timeout_seconds}秒で"
                           "終わらなかったため止めました。")
        joined = "\n".join(output_lines)
        if "VRM_ADDON_NOT_FOUND" in joined:
            return False, ("BlenderでVRMアドオンが見つかりませんでした。"
                           "Blenderの Preferences > Extensions で"
                           "「VRM format」が入って有効になっているか"
                           "確認してください。")
        errors = [line for line in output_lines
                  if line.startswith("VRM_ERROR ")]
        if errors:
            return False, ("Blender変換に失敗しました: "
                           + errors[-1][len("VRM_ERROR "):])
        if return_code == 0 and fbx_path.exists() and \
                fbx_path.stat().st_size > 0:
            return True, ""
        tail = output_lines[-1] if output_lines else ""
        return False, (f"Blender変換に失敗しました"
                       f"（終了コード {return_code}）"
                       + (f": {tail}" if tail else ""))

    def _vrm_pon_ire_worker(self, job, blender):
        vrm_path = job["vrm_path"]
        fbx_path = vrm_path.with_suffix(".fbx")
        mv1_path = vrm_path.with_suffix(".mv1")
        success, reason = self._run_blender_vrm_conversion(
            blender, vrm_path, fbx_path)
        if not success:
            self._post_to_ui(
                self._finish_vrm_pon_ire, job, False,
                f"あと足りないもの: FBX変換です。{reason}")
            return
        self._post_to_ui(self.log,
                         f"FBXへ変換しました: "
                         f"{self.to_relative_path(fbx_path)}", "ok")
        if self.vrm_job_cancelled:
            self._post_to_ui(self._finish_vrm_pon_ire, job, False,
                             "キャンセルしました。")
            return
        viewer = self.find_model_viewer()
        if viewer is None:
            self._post_to_ui(
                self._finish_vrm_pon_ire, job, False,
                "あと足りないもの: DxLibModelViewerです。"
                "DxLib公式のモデルビューアを用意して、もう一度"
                "「VRMを入れる」から同じファイルを選んでください。")
            return
        self._post_to_ui(
            self._set_vrm_status,
            "DxLibModelViewerでMV1へ変換中…", 70, True)
        success, reason = self._convert_fbx_to_mv1(viewer, fbx_path,
                                                   mv1_path)
        if not success:
            self._post_to_ui(
                self._finish_vrm_pon_ire, job, False,
                f"あと足りないもの: MV1変換です。{reason}")
            return
        for message, level in self._verify_mv1_textures(mv1_path):
            self._post_to_ui(self.log, message, level)
        self._post_to_ui(self._assign_vrm_mv1, job, mv1_path)

    def _convert_fbx_to_mv1(self, viewer, fbx_path, mv1_path,
                            timeout_seconds=300, retry_hint=None):
        """DxLibModelViewerでFBXをMV1へ変換する。

        ビューアにコマンドライン変換が無いため、FBXを開いて
        保存操作を自動送信し、.mv1 が書かれるのを待つ。
        自動送信が効かない環境では、ビューアの画面で
        Ctrl+S を押して同名 .mv1 で保存すれば、そのまま
        検知して続きへ進む。
        """
        before = mv1_path.stat().st_mtime if mv1_path.exists() else 0
        try:
            process = subprocess.Popen(
                [str(viewer), str(fbx_path)],
                cwd=str(self.repository_root))
        except OSError as error:
            return False, f"DxLibModelViewerを起動できません: {error}"
        self.vrm_conversion_process = process
        self._post_to_ui(
            self.log,
            "DxLibModelViewerを開きました。保存操作を自動送信します。"
            "進まない場合はビューア画面で Ctrl+S を押し、"
            f"{mv1_path.name} として保存してください。"
            "保存を検知したら自動で続きへ進みます。", "warning")
        deadline = time.monotonic() + timeout_seconds
        sent_at = 0.0
        try:
            while time.monotonic() < deadline:
                if self.vrm_job_cancelled:
                    process.terminate()
                    return False, "キャンセルしました。"
                if mv1_path.exists() and \
                        mv1_path.stat().st_mtime > before and \
                        mv1_path.stat().st_size > 0:
                    # 書き込み完了を少し待ってから使う。
                    size = mv1_path.stat().st_size
                    time.sleep(0.5)
                    if mv1_path.stat().st_size == size:
                        process.terminate()
                        return True, ""
                if process.poll() is not None:
                    if mv1_path.exists() and \
                            mv1_path.stat().st_mtime > before:
                        return True, ""
                    return False, ("DxLibModelViewerが保存前に"
                                   "閉じられました。")
                if time.monotonic() - sent_at > 5.0:
                    sent_at = time.monotonic()
                    self._send_model_viewer_save(process.pid)
                time.sleep(0.25)
        finally:
            self.vrm_conversion_process = None
        process.terminate()
        return False, (f"{timeout_seconds}秒待っても .mv1 が"
                       "保存されませんでした。ビューアで Ctrl+S を"
                       "押して保存してから、"
                       + (retry_hint or
                          "もう一度「VRMを入れる」から同じファイルを"
                          "選んでください。"))

    @staticmethod
    def _send_model_viewer_save(process_id):
        """ビューアのウィンドウへ Ctrl+S と Enter を送る（Windowsのみ）。"""
        if not sys.platform.startswith("win"):
            return
        try:
            import ctypes
            from ctypes import wintypes
            user32 = ctypes.windll.user32
            handles = []

            @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND,
                                wintypes.LPARAM)
            def collect(handle, _param):
                owner = wintypes.DWORD()
                user32.GetWindowThreadProcessId(
                    handle, ctypes.byref(owner))
                if owner.value == process_id and \
                        user32.IsWindowVisible(handle):
                    handles.append(handle)
                return True

            user32.EnumWindows(collect, 0)
            wm_keydown, wm_keyup, wm_char = 0x0100, 0x0101, 0x0102
            vk_control, vk_s, vk_return = 0x11, 0x53, 0x0D
            for handle in handles:
                user32.PostMessageW(handle, wm_keydown, vk_control, 0)
                user32.PostMessageW(handle, wm_keydown, vk_s, 0)
                user32.PostMessageW(handle, wm_char, 0x13, 0)
                user32.PostMessageW(handle, wm_keyup, vk_s, 0)
                user32.PostMessageW(handle, wm_keyup, vk_control, 0)
                time.sleep(0.4)
                user32.PostMessageW(handle, wm_keydown, vk_return, 0)
                user32.PostMessageW(handle, wm_keyup, vk_return, 0)
        except Exception:
            pass

    @staticmethod
    def _mv1_texture_references(mv1_path):
        """MV1バイナリから画像ファイル参照らしき文字列を集める。"""
        try:
            data = mv1_path.read_bytes()
        except OSError:
            return []
        extensions = (".png", ".jpg", ".jpeg", ".bmp", ".tga",
                      ".dds", ".gif")
        references = []
        # ASCII / Shift_JIS想定とUTF-16LEの両方を見る。
        texts = [data.decode("latin-1", errors="ignore")]
        try:
            texts.append(data.decode("utf-16-le", errors="ignore"))
            texts.append(data[1:].decode("utf-16-le",
                                         errors="ignore"))
        except Exception:
            pass
        for text in texts:
            for match in re.finditer(
                    r"[^\x00-\x1f\"<>|]{1,260}?\.(?:png|jpe?g|bmp|"
                    r"tga|dds|gif)", text, re.IGNORECASE):
                reference = match.group(0).strip()
                # 直前のゴミ文字を落とし、パスらしい部分だけ残す。
                reference = re.split(r"[^0-9A-Za-z_./\\:\-]",
                                     reference)[-1]
                if reference.lower().endswith(extensions) and \
                        reference not in references:
                    references.append(reference)
        return references

    def _verify_mv1_textures(self, mv1_path):
        """MV1が参照するテクスチャが同じフォルダにあるか揃える。

        戻り値はConsoleへ出す文のリスト。不足分は同じフォルダ以下
        （.fbmフォルダ等）から探して、参照名の場所へ複製する。
        """
        messages = []
        references = self._mv1_texture_references(mv1_path)
        if not references:
            messages.append(
                ("警告: MV1の中にテクスチャ参照が見つかりません。"
                 "ゲームで白く表示される場合は、変換をやり直して"
                 "ください。", "warning"))
            return messages
        folder = mv1_path.parent
        present = 0
        for reference in references:
            normalized = reference.replace("\\", "/")
            # 絶対パス参照はファイル名だけを同じフォルダで探す。
            relative = normalized.split("/")[-1] \
                if (":" in normalized or normalized.startswith("/")) \
                else normalized.lstrip("./")
            if not relative or ".." in relative.split("/"):
                relative = normalized.split("/")[-1]
            target = folder / relative
            if target.is_file() and target.stat().st_size > 0:
                present += 1
                continue
            source = None
            for candidate in folder.rglob(Path(relative).name):
                if candidate.is_file() and candidate != target:
                    source = candidate
                    break
            if source is None:
                messages.append(
                    (f"警告: MV1が参照するテクスチャがありません: "
                     f"{reference}（{target} に置くと読めます）",
                     "warning"))
                continue
            try:
                target.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(source, target)
                present += 1
                messages.append(
                    (f"テクスチャを参照先へ揃えました: {relative}",
                     "ok"))
            except OSError as error:
                messages.append(
                    (f"テクスチャを複製できません: {relative}: "
                     f"{error}", "error"))
        messages.append(
            (f"MV1のテクスチャ参照: {present}/{len(references)}件が"
             f"モデルと同じフォルダにあります。", "ok"))
        return messages

    def _assign_vrm_mv1(self, job, mv1_path):
        target = job["target"]
        relative = self.to_relative_path(mv1_path)
        self.set_value((*self._target_base_path(target), "modelPath"),
                       relative, record_history=False)
        # 変換後モデルの実測で大きさと足元を直す。
        bounds = self._measure_mv1_bounds(mv1_path)
        if bounds is not None and bounds["height"] > 0:
            scale = job["target_height"] / bounds["height"]
            foot_offset = -bounds["min_y"] * scale
            self._apply_vrm_transform(target, scale, foot_offset)
            self.log(f"変換後モデルを実測して合わせました: "
                     f"高さ{bounds['height']:.1f}単位 → "
                     f"scale={scale:.4f}、"
                     f"足元オフセット={foot_offset:.3f}m", "ok")
        else:
            self.log("変換後モデルの実測ができなかったため、"
                     "VRMの身長からの仮の大きさのままです。"
                     "大きさが合わない場合はInspectorのScaleで"
                     "調整してください。", "warning")
        self.mark_dirty()
        self.push_history()
        self.save_config(create_backup=False)
        self.refresh_inspector()
        self.update_project_panel(relative, job["relative"])
        self.draw_preview(force=True)
        self._finish_vrm_pon_ire(job, True, "")

    def _measure_mv1_bounds(self, mv1_path):
        executable = self.find_game_executable(prompt=False)
        if executable is None:
            return None
        output = (Path(__file__).resolve().parent / "cache" /
                  "vrm_measure.json")
        try:
            output.parent.mkdir(parents=True, exist_ok=True)
            process = subprocess.Popen(
                [str(executable), "--export-model-mesh",
                 str(mv1_path), str(output)],
                cwd=str(self.repository_root),
                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                **self._hidden_process_kwargs())
            process.wait(timeout=60)
            data = json.loads(output.read_text(encoding="utf-8"))
            bounds = data["bounds"]
            return {"height": float(bounds["max"][1])
                    - float(bounds["min"][1]),
                    "min_y": float(bounds["min"][1])}
        except (OSError, ValueError, KeyError, IndexError,
                subprocess.TimeoutExpired):
            return None

    def _finish_vrm_pon_ire(self, job, success, message):
        self.vrm_job = None
        self.vrm_conversion_running = False
        label = self._target_label(job["target"])
        if success:
            self._set_vrm_status(
                f"完了: {label}として使えます。"
                "「プレビューで確認」から見てください", 100,
                finished=True)
            self.log(f"VRMポン入れ完了: {label}モデルとして"
                     "割り当て・保存済みです。"
                     "「プレビューで確認」で見てください。向きが逆なら"
                     "「向きを180°反転」を押してください。", "ok")
        else:
            self._set_vrm_status(
                f"取り込みと保存は完了。{message}", 100,
                finished=True)
            self.log(f"VRMの取り込み・割り当て・保存は完了しています"
                     f"（Sceneには静止メッシュ表示）。"
                     f"{message}", "warning")
            self.log("この状態でもゲームは落ちません。変換前のモデルは"
                     "読めないため代替表示になります。", "warning")

    def cancel_vrm_pon_ire(self):
        # 実際の停止は変換側の監視スレッドが行う。ここで直接止めると
        # 子プロセスが残って出力パイプを掴み続けることがある。
        self.vrm_job_cancelled = True
        self._set_vrm_status("キャンセル中…", running=True)
        self.log("VRM変換のキャンセルを受け付けました。", "warning")

    def flip_vrm_yaw(self):
        if self.selected_node == "enemy" or \
                self.selected_node.startswith("enemy:"):
            # 種類別モデルが入っている種類は、その種類の向きを反転する。
            type_base = ("enemy", "types", self.selected_enemy_type)
            if self.get_value((*type_base, "modelPath")):
                target = f"enemy:{self.selected_enemy_type}"
            else:
                target = "enemy"
        else:
            target = "player"
        path = (*self._target_base_path(target), "yawOffsetDegrees")
        current = float(self.get_value(path) or 0.0)
        self.set_value(path, (current + 180.0) % 360.0)
        self.save_config(create_backup=False)
        self.log(f"{self._target_label(target)}の向きを"
                 "180°反転して保存しました。", "ok")

    # ------------------------------------------------------------------
    # Mixamoアニメーション取込（リターゲット）
    # ------------------------------------------------------------------
    @staticmethod
    def _target_base_path(target):
        """割り当て先の名前をconfig上の場所へ変える。

        "player" / "enemy"（共通）/ "enemy:melee"（種類別）。
        """
        if target.startswith("enemy:"):
            return ("enemy", "types", target.split(":", 1)[1])
        return (target,)

    def _target_label(self, target):
        if target == "player":
            return "プレイヤー"
        if target.startswith("enemy:"):
            key = target.split(":", 1)[1]
            return "敵" + dict(self.ENEMY_TYPE_LABELS).get(key, key)
        return "敵（全タイプ共通）"

    MIXAMO_SLOT_LABELS = {
        "player": (("idle", "待機（Idle）"), ("move", "移動（Move）"),
                   ("jump", "ジャンプ（Jump）"),
                   ("dodge", "回避（Dodge）"), ("aim", "構え（Aim）"),
                   ("shoot", "射撃（Shoot）"),
                   ("coinThrow", "コイン投げ（CoinThrow）"),
                   ("reload", "リロード（Reload）"),
                   ("dash", "ダッシュ（Dash）")),
        "enemy": (("idle", "待機（Idle）"), ("move", "移動（Move）"),
                  ("attack", "攻撃（Attack）"),
                  ("hit", "被弾（Hit）"), ("down", "ダウン（Down）"),
                  ("death", "死亡（Death）")),
    }

    def _mixamo_slot_labels(self, target):
        if target.startswith("enemy"):
            return self.MIXAMO_SLOT_LABELS["enemy"]
        return self.MIXAMO_SLOT_LABELS["player"]

    def choose_mixamo_animation(self):
        if self.vrm_job is not None:
            self.log("変換が実行中です。終わるか、キャンセルしてから"
                     "次を入れてください。", "warning")
            return
        chosen = filedialog.askopenfilename(
            title="Mixamoアニメーション（FBX）を選ぶ",
            filetypes=[("FBX", "*.fbx"), ("すべてのファイル", "*.*")])
        if chosen:
            self._ask_mixamo_target_and_start(Path(chosen))

    def _ask_mixamo_target_and_start(self, source):
        dialog = tk.Toplevel(self.root)
        dialog.title("Mixamoアニメーションを入れる")
        dialog.transient(self.root)
        dialog.grab_set()
        ttk.Label(dialog, text=f"{source.name} をどちらへ付けますか？"
                  ).pack(padx=12, pady=(12, 6), anchor=tk.W)
        default = (f"enemy:{self.selected_enemy_type}"
                   if self.selected_node == "enemy" or
                   self.selected_node.startswith("enemy:")
                   else "player")
        target_var = tk.StringVar(value=default)
        slot_var = tk.StringVar(value="")
        slot_combo = ttk.Combobox(dialog, textvariable=slot_var,
                                  state="readonly", width=24)

        def refresh_slots():
            labels = self._mixamo_slot_labels(target_var.get())
            slot_combo.configure(values=[label for _key, label in labels])
            guessed = guess_animation_slot(source.stem, target_var.get())
            chosen_label = ""
            for key, label in labels:
                if key == guessed:
                    chosen_label = label
            # 推定できない場合は先頭を仮置きし、選んでもらう。
            slot_var.set(chosen_label or labels[0][1])
            guess_label.configure(
                text=(f"ファイル名から「{chosen_label}」と推定しました。"
                      if chosen_label else
                      "ファイル名からスロットを推定できませんでした。"
                      "下から選んでください。"))

        target_choices = (("player", "プレイヤー"),
                          ("enemy", "敵（全タイプ共通）")) + tuple(
            (f"enemy:{key}", f"敵 {label}")
            for key, label in self.ENEMY_TYPE_LABELS)
        for value, text in target_choices:
            ttk.Radiobutton(dialog, text=text, value=value,
                            variable=target_var,
                            command=refresh_slots).pack(
                                padx=12, anchor=tk.W)
        guess_label = ttk.Label(dialog, text="")
        guess_label.pack(padx=12, pady=(8, 2), anchor=tk.W)
        slot_combo.pack(padx=12, anchor=tk.W)
        ttk.Label(dialog, text="ボーン名の違いは自動で対応付けし、"
                               "対象モデルのリグへ動きを移してから"
                               "MV1変換とスロット割り当てまで"
                               "自動で進みます。メッシュ抜き"
                               "（Without Skin）のFBXで構いません。"
                  ).pack(padx=12, pady=6, anchor=tk.W)
        refresh_slots()
        buttons = ttk.Frame(dialog)
        buttons.pack(padx=12, pady=(6, 12), anchor=tk.E)

        def start():
            target = target_var.get()
            slot = ""
            for key, label in self._mixamo_slot_labels(target):
                if label == slot_var.get():
                    slot = key
            dialog.destroy()
            self.start_mixamo_animation(source, target, slot)

        ttk.Button(buttons, text="入れる", command=start).pack(
            side=tk.LEFT, padx=2)
        ttk.Button(buttons, text="キャンセル",
                   command=dialog.destroy).pack(side=tk.LEFT, padx=2)

    def _mixamo_target_source(self, target):
        """リターゲット先モデルの元データ（VRM/FBX）を探す。

        MV1しか無い場合は (None, 理由) を返す。
        """
        config = self.get_value(self._target_base_path(target)) or {}
        if target.startswith("enemy:") and not config.get("modelPath"):
            # 種類別モデルが無ければ敵共通モデルのリグへ移す。
            config = self.config.get("enemy", {})
        candidates = [config.get("modelSourcePath", ""),
                      config.get("modelPath", "")]
        for value in candidates:
            if value and value.lower().endswith((".vrm", ".fbx")):
                path = self.resolve_path(value)
                if path.exists():
                    return path, ""
        # MV1と同じフォルダに元データが残っていないか探す。
        model_value = config.get("modelPath", "")
        if model_value:
            model_path = self.resolve_path(model_value)
            for suffix in (".vrm", ".fbx"):
                sibling = model_path.with_suffix(suffix)
                if sibling.exists():
                    return sibling, ""
            folder = model_path.parent
            if folder.is_dir():
                for pattern in ("*.vrm", "*.fbx"):
                    for found in sorted(folder.glob(pattern)):
                        # アニメーション用FBXを誤って掴まない。
                        stem = found.stem.lower()
                        if "anim" not in stem and "mixamo" not in stem \
                                and not stem.endswith(
                                    ("_idle", "_move", "_jump",
                                     "_dodge", "_aim", "_attack",
                                     "_shoot", "_cointhrow",
                                     "_reload")):
                            return found, ""
        label = self._target_label(target)
        return None, (
            f"{label}モデルの元データ（VRM/FBX）が見つかりません。"
            "MV1だけではリグへ動きを移せません。先に「VRMを入れる」"
            "でモデルを入れるか、モデルと同じフォルダへ元の"
            "VRM/FBXを置いてから、もう一度試してください。")

    def start_mixamo_animation(self, source, target="player", slot=""):
        """Mixamo FBXを対象リグへ移し、スロットへ割り当てる。"""
        if self.vrm_job is not None:
            self.log("変換が実行中です。", "warning")
            return False
        source = Path(source)
        if not source.exists() or source.suffix.lower() != ".fbx":
            self.log(f"MixamoのFBXが見つかりません: {source}", "error")
            return False
        if target != "player" and not target.startswith("enemy"):
            target = "player"
        valid_slots = [key for key, _label
                       in self._mixamo_slot_labels(target)]
        if slot not in valid_slots:
            slot = guess_animation_slot(source.stem, target)
        if slot not in valid_slots:
            self.log("アニメーションスロットを推定できませんでした。"
                     "ダイアログで選んでください。", "warning")
            return False
        target_source, reason = self._mixamo_target_source(target)
        if target_source is None:
            self._set_vrm_status("対象モデルの元データがありません",
                                 0, prefix="Mixamoアニメーション")
            self.log(reason, "error")
            return False
        blender = self.find_blender()
        if blender is None:
            self._set_vrm_status("Blenderが必要です", 0,
                                 prefix="Mixamoアニメーション")
            self.log("MixamoアニメーションのリターゲットにはBlenderが"
                     "必要です。blender.org から入れて、もう一度"
                     "「Mixamoアニメーションを入れる」から同じ"
                     "ファイルを選んでください。", "error")
            return False
        stem = self._ascii_stem(source.stem)
        folder = (self.repository_root / "assets" / "models" /
                  "imported" /
                  f"{target.replace(':', '_')}_animations")
        try:
            folder.mkdir(parents=True, exist_ok=True)
            imported = folder / f"{stem}_mixamo.fbx"
            if source.resolve() != imported.resolve():
                shutil.copy2(source, imported)
        except OSError as error:
            self.log(f"Mixamo FBXを取り込めません: {error}", "error")
            return False
        job = {"kind": "mixamo", "target": target, "slot": slot,
               "source_path": imported,
               "target_source": target_source,
               "fbx_path": folder / f"{stem}_{slot}.fbx",
               "mv1_path": folder / f"{stem}_{slot}.mv1",
               "duration": 0.0, "root_motion_meters": 0.0}
        self.vrm_job = job
        self.vrm_job_cancelled = False
        label = self._target_label(target)
        self._set_vrm_status(
            f"{label}の{slot}へリターゲット中"
            "（バックグラウンド）…", 15, running=True,
            prefix="Mixamoアニメーション")
        self.log(f"Mixamoアニメーションを取り込みました: "
                 f"{self.to_relative_path(imported)}")
        self.log(f"対象モデル: {self.to_relative_path(target_source)} / "
                 f"スロット: {slot}。Blenderの画面やコンソール窓は"
                 "開きません。")
        threading.Thread(target=self._mixamo_worker,
                         args=(job, blender), daemon=True).start()
        return True

    def _mixamo_worker(self, job, blender):
        (success, reason, duration,
         root_motion_meters) = self._run_blender_mixamo_conversion(
            blender, job["target_source"], job["source_path"],
            job["fbx_path"])
        if not success:
            self._post_to_ui(self._finish_mixamo_animation, job, False,
                             reason)
            return
        job["duration"] = duration
        job["root_motion_meters"] = root_motion_meters
        self._post_to_ui(
            self.log,
            f"リターゲットしたFBXを書き出しました: "
            f"{self.to_relative_path(job['fbx_path'])}"
            f"（再生時間 {duration:.2f}秒）", "ok")
        if self.vrm_job_cancelled:
            self._post_to_ui(self._finish_mixamo_animation, job, False,
                             "キャンセルしました。")
            return
        viewer = self.find_model_viewer()
        if viewer is None:
            self._post_to_ui(
                self._finish_mixamo_animation, job, False,
                "あと足りないもの: DxLibModelViewerです。"
                "用意して、もう一度「Mixamoアニメーションを入れる」"
                "から同じファイルを選んでください。")
            return
        self._post_to_ui(self._set_vrm_status,
                         "DxLibModelViewerでMV1へ変換中…", 75, True,
                         False, "Mixamoアニメーション")
        success, reason = self._convert_fbx_to_mv1(
            viewer, job["fbx_path"], job["mv1_path"])
        if not success:
            self._post_to_ui(self._finish_mixamo_animation, job, False,
                             f"あと足りないもの: MV1変換です。{reason}")
            return
        self._post_to_ui(self._assign_mixamo_animation, job)

    def _assign_mixamo_animation(self, job):
        target, slot = job["target"], job["slot"]
        relative = self.to_relative_path(job["mv1_path"])
        base = (*self._target_base_path(target), "animations", slot)
        self.set_value((*base, "path"), relative, record_history=False)
        if job["duration"] > 0:
            self.set_value((*base, "durationSeconds"),
                           round(job["duration"], 3),
                           record_history=False)
        self.set_value((*base, "sourcePath"),
                       self.to_relative_path(job["source_path"]),
                       record_history=False)
        self.mark_dirty()
        self.push_history()
        self.save_config(create_backup=False)
        root_meters = float(job.get("root_motion_meters") or 0.0)
        if root_meters > 0.3:
            label = self._target_label(target)
            if slot in ("dodge", "attack", "hit", "death"):
                self.log(
                    f"このアニメーションは水平に約{root_meters:.2f}m"
                    "移動します（In Placeではありません）。回避・攻撃は"
                    "ルートモーション向きです。Animatorの"
                    f"{label} {slot} で「ルートモーション」を"
                    "有効にすると、その移動量で実際に動きます。"
                    "勝手には有効化していません。", "warning")
            else:
                self.log(
                    f"このアニメーションは水平に約{root_meters:.2f}m"
                    "移動します（In Placeではありません）。"
                    "ルートモーション候補です。Animatorの"
                    f"{label} {slot} で「ルートモーション」を"
                    "有効にすると、その移動量で実際に動きます。"
                    "その場で動かしたい場合はIn Placeで"
                    "ダウンロードし直してください。"
                    "勝手には有効化していません。", "warning")
        self.select_node("enemy" if target.startswith("enemy")
                         else target)
        self.refresh_inspector()
        self.draw_preview(force=True)
        self._finish_mixamo_animation(job, True, "")

    def _finish_mixamo_animation(self, job, success, message):
        self.vrm_job = None
        self.vrm_conversion_running = False
        label = self._target_label(job["target"])
        if success:
            self._set_vrm_status(
                f"完了: {label}の{job['slot']}へ割り当て済み。"
                "「プレビューで確認」から見てください", 100,
                finished=True, prefix="Mixamoアニメーション")
            self.log(f"Mixamoアニメーション完了: {label}の"
                     f"{job['slot']}スロットへ割り当て・保存済みです"
                     f"（再生時間 {job['duration']:.2f}秒）。"
                     "ゲーム再起動かプレビューのF5キー再読み込みで"
                     "反映されます。", "ok")
        else:
            self._set_vrm_status(f"失敗: {message}", 100,
                                 finished=True,
                                 prefix="Mixamoアニメーション")
            self.log(f"Mixamoアニメーションに失敗しました: {message}",
                     "error")
            self.log("既存のアニメーション設定は変更していません。"
                     "ゲームはそのまま動きます。", "warning")

    def _run_blender_mixamo_conversion(self, blender, target_source,
                                       mixamo_path, fbx_path,
                                       timeout_seconds=600):
        """Blenderを窓なしで実行し、リターゲット結果を受け取る。

        戻り値は (成功したか, 失敗理由, 再生時間秒, 水平移動量m)。
        """
        script_dir = Path(__file__).resolve().parent / "cache"
        try:
            script_dir.mkdir(parents=True, exist_ok=True)
            script_path = script_dir / "retarget_mixamo.py"
            script_path.write_text(self._mixamo_blender_script(),
                                   encoding="utf-8")
        except OSError as error:
            return False, f"変換スクリプトを書けません: {error}", 0.0, 0.0
        command = [str(blender), "--background", "--python",
                   str(script_path), "--", str(target_source),
                   str(mixamo_path), str(fbx_path)]
        self._post_to_ui(self.log, "実行: " + " ".join(command))
        try:
            popen_kwargs = self._hidden_process_kwargs()
            if not sys.platform.startswith("win"):
                popen_kwargs["start_new_session"] = True
            process = subprocess.Popen(
                command, cwd=str(self.repository_root),
                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                text=True, encoding="utf-8", errors="replace",
                bufsize=1, **popen_kwargs)
        except OSError as error:
            return False, f"Blenderを起動できません: {error}", 0.0, 0.0
        self.vrm_conversion_process = process
        self.vrm_conversion_running = True
        output_lines = []
        duration = 0.0
        root_motion_meters = 0.0
        deadline = time.monotonic() + timeout_seconds
        timed_out = False

        def stop_process():
            try:
                if sys.platform.startswith("win"):
                    process.terminate()
                else:
                    os.killpg(os.getpgid(process.pid), signal.SIGTERM)
            except (OSError, ProcessLookupError):
                pass
            try:
                process.wait(timeout=3)
            except subprocess.TimeoutExpired:
                try:
                    if sys.platform.startswith("win"):
                        process.kill()
                    else:
                        os.killpg(os.getpgid(process.pid),
                                  signal.SIGKILL)
                except (OSError, ProcessLookupError):
                    pass

        def watchdog():
            nonlocal timed_out
            while process.poll() is None:
                if self.vrm_job_cancelled:
                    stop_process()
                    return
                if time.monotonic() > deadline:
                    timed_out = True
                    stop_process()
                    return
                time.sleep(0.25)

        threading.Thread(target=watchdog, daemon=True).start()
        stage_status = {
            "target": ("対象モデルを読み込み中…", 25),
            "mixamo": ("Mixamoアニメーションを読み込み中…", 35),
            "bake": ("動きを対象リグへ移しています…", 55),
            "export": ("FBXを書き出し中…", 68),
        }
        try:
            for line in process.stdout:
                line = line.rstrip()
                if not line:
                    continue
                output_lines.append(line)
                if line.startswith("MIXAMO_STAGE "):
                    stage = line[len("MIXAMO_STAGE "):].split(" ")[0]
                    if stage in stage_status:
                        text, percent = stage_status[stage]
                        self._post_to_ui(self._set_vrm_status, text,
                                         percent, True, False,
                                         "Mixamoアニメーション")
                elif line.startswith("MIXAMO_MAPPED "):
                    self._post_to_ui(
                        self.log,
                        "ボーン対応付け: "
                        + line[len("MIXAMO_MAPPED "):] + "件", "ok")
                elif line.startswith("MIXAMO_UNMAPPED "):
                    self._post_to_ui(
                        self.log,
                        "対応付けできなかったボーン: "
                        + line[len("MIXAMO_UNMAPPED "):], "warning")
                elif line.startswith("MIXAMO_DURATION "):
                    try:
                        duration = float(
                            line[len("MIXAMO_DURATION "):])
                    except ValueError:
                        duration = 0.0
                elif line.startswith("MIXAMO_ROOT_MOTION "):
                    try:
                        root_motion_meters = float(
                            line[len("MIXAMO_ROOT_MOTION "):]
                            .split(" ")[0])
                    except ValueError:
                        root_motion_meters = 0.0
                elif line.startswith("MIXAMO_"):
                    continue
                else:
                    self._post_to_ui(self.log, f"[Blender] {line}")
            return_code = process.wait()
        finally:
            self.vrm_conversion_process = None
            self.vrm_conversion_running = False
        if self.vrm_job_cancelled:
            return False, "キャンセルしました。", 0.0, 0.0
        if timed_out:
            return False, (f"Blender変換が{timeout_seconds}秒で"
                           "終わらなかったため止めました。"), 0.0, 0.0
        joined = "\n".join(output_lines)
        if "VRM_ADDON_NOT_FOUND" in joined:
            return False, ("対象モデルがVRMのため、Blenderの"
                           "「VRM format」アドオンが必要です。"
                           "Preferences > Extensions で有効に"
                           "なっているか確認してください。"), 0.0, 0.0
        errors = [line for line in output_lines
                  if line.startswith("MIXAMO_ERROR ")]
        if errors:
            return False, errors[-1][len("MIXAMO_ERROR "):], 0.0, 0.0
        if return_code == 0 and fbx_path.exists() and \
                fbx_path.stat().st_size > 0:
            return True, "", duration, root_motion_meters
        tail = output_lines[-1] if output_lines else ""
        return False, (f"Blender変換に失敗しました"
                       f"（終了コード {return_code}）"
                       + (f": {tail}" if tail else "")), 0.0, 0.0

    def _mixamo_blender_script(self):
        # 対応表はエディタ側の定義をそのまま埋め込む。
        aliases = json.dumps(BONE_ALIASES)
        required = json.dumps(list(REQUIRED_BONES))
        script = r'''
import addon_utils
import bpy
import json
import os
import re
import sys
import traceback
from mathutils import Matrix

argv = sys.argv[sys.argv.index('--') + 1:]
target_source, mixamo_source, destination = argv[0], argv[1], argv[2]
ALIASES = json.loads('__ALIASES__')
REQUIRED = json.loads('__REQUIRED__')
FINGERS = ("thumb", "index", "middle", "ring", "pinky", "little")
SIDED = ("shoulder", "upperarm", "forearm", "hand",
         "upperleg", "lowerleg", "foot", "toe")


def fail(message):
    print('MIXAMO_ERROR ' + message, flush=True)
    sys.exit(6)


def canonical(name):
    text = str(name or '').strip()
    if ':' in text:
        text = text.rsplit(':', 1)[-1]
    lowered = text.lower()
    for prefix in ('j_bip_', 'j_adj_', 'j_sec_'):
        if lowered.startswith(prefix):
            lowered = lowered[len(prefix):]
            break
    if lowered.startswith('c_'):
        lowered = lowered[2:]
    side = ''
    if 'left' in lowered:
        side = 'left'
        lowered = lowered.replace('left', '')
    elif 'right' in lowered:
        side = 'right'
        lowered = lowered.replace('right', '')
    else:
        match = re.search(r'(?:^|[_. \-])([lr])(?:[_. \-]|$)', lowered)
        if match:
            side = 'left' if match.group(1) == 'l' else 'right'
            lowered = lowered[:match.start()] + '_' + lowered[match.end():]
    core = re.sub(r'[^a-z0-9]', '', lowered)
    if not core:
        return None
    finger_core = core[4:] if core.startswith('hand') else core
    for finger in FINGERS:
        if finger_core.startswith(finger):
            rest = finger_core[len(finger):]
            if rest == '' or rest.isdigit():
                if not side:
                    return None
                joint = rest or '1'
                finger = 'pinky' if finger == 'little' else finger
                return side + '_' + finger + joint
    for canonical_name, names in ALIASES.items():
        if core in names:
            if canonical_name in SIDED:
                return side + '_' + canonical_name if side else None
            return canonical_name
    return None


def vrm_operator():
    try:
        operator = bpy.ops.import_scene.vrm
        operator.get_rna_type()
        return operator
    except Exception:
        return None


def ensure_vrm_addon():
    if vrm_operator() is not None:
        return True
    for module in addon_utils.modules():
        name = module.__name__
        if name == 'io_scene_vrm' or name.endswith('.vrm'):
            try:
                addon_utils.enable(name, default_set=True)
            except Exception:
                pass
            if vrm_operator() is not None:
                return True
    print('VRM_ADDON_NOT_FOUND', flush=True)
    return False


def armatures():
    return [obj for obj in bpy.data.objects if obj.type == 'ARMATURE']


def pick_armature(candidates):
    # 腰ボーンを持ち、ボーン数が多いものを本体リグとみなす。
    best = None
    best_score = -1
    for obj in candidates:
        names = [canonical(bone.name) for bone in obj.data.bones]
        score = len(obj.data.bones) + (1000 if 'hips' in names else 0)
        if score > best_score:
            best, best_score = obj, score
    return best


def import_file(path):
    before = set(bpy.data.objects)
    lower = path.lower()
    if lower.endswith('.vrm'):
        if not ensure_vrm_addon():
            sys.exit(3)
        bpy.ops.import_scene.vrm(filepath=path)
    elif lower.endswith('.fbx'):
        bpy.ops.import_scene.fbx(filepath=path)
    else:
        fail('対応していない対象モデル形式です: ' + path)
    return [obj for obj in bpy.data.objects if obj not in before]


for obj in list(bpy.data.objects):
    bpy.data.objects.remove(obj, do_unlink=True)

print('MIXAMO_STAGE target', flush=True)
try:
    target_objects = import_file(target_source)
except SystemExit:
    raise
except Exception as error:
    traceback.print_exc()
    fail('対象モデルを読み込めません: ' + repr(error))
target_rig = pick_armature(
    [obj for obj in target_objects if obj.type == 'ARMATURE']
    or armatures())
if target_rig is None:
    fail('対象モデルにリグ（アーマチュア）がありません。'
         'ボーン付きのVRM/FBXを用意してください。')

print('MIXAMO_STAGE mixamo', flush=True)
try:
    mixamo_objects = import_file(mixamo_source)
except SystemExit:
    raise
except Exception as error:
    traceback.print_exc()
    fail('Mixamo FBXを読み込めません: ' + repr(error))
# メッシュ抜き（Without Skin）が前提。メッシュ付きでも、
# 動きだけを使うのでそのまま進める。
source_rig = pick_armature(
    [obj for obj in mixamo_objects if obj.type == 'ARMATURE'])
if source_rig is None or source_rig is target_rig:
    fail('Mixamo FBXにリグがありません。'
         'アニメーション付きFBXを選んでください。')

target_bones = {}
for bone in target_rig.data.bones:
    key = canonical(bone.name)
    if key and key not in target_bones:
        target_bones[key] = bone.name
source_bones = {}
unmapped = []
for bone in source_rig.data.bones:
    key = canonical(bone.name)
    if key and key in target_bones and key not in source_bones:
        source_bones[key] = bone.name
    elif 'end' not in bone.name.lower():
        unmapped.append(bone.name)
pairs = [(key, source_bones[key], target_bones[key])
         for key in source_bones]
print('MIXAMO_MAPPED ' + str(len(pairs)), flush=True)
if unmapped:
    print('MIXAMO_UNMAPPED ' + ', '.join(unmapped[:40])
          + (' 他%d件' % (len(unmapped) - 40)
             if len(unmapped) > 40 else ''), flush=True)
missing = [key for key in REQUIRED if key not in source_bones]
if missing:
    fail('主要ボーンを対応付けできません: ' + ', '.join(missing)
         + '。対象モデルのボーン名を確認してください。')

action = None
if source_rig.animation_data and source_rig.animation_data.action:
    action = source_rig.animation_data.action
elif bpy.data.actions:
    action = max(bpy.data.actions,
                 key=lambda item: len(item.fcurves))
if action is None:
    fail('Mixamo FBXにアニメーションがありません。'
         'ダウンロード時にアニメーションを含めてください。')
frame_start = int(action.frame_range[0])
frame_end = int(action.frame_range[1])
if frame_end <= frame_start:
    frame_end = frame_start + 1
scene = bpy.context.scene
fps = scene.render.fps / max(scene.render.fps_base, 0.001)
duration = (frame_end - frame_start) / fps
print('MIXAMO_DURATION %.3f' % duration, flush=True)


def rest_world(rig, bone_name):
    bone = rig.data.bones[bone_name]
    return rig.matrix_world @ bone.matrix_local


def depth_of(rig, bone_name):
    depth = 0
    bone = rig.data.bones[bone_name]
    while bone.parent is not None:
        depth += 1
        bone = bone.parent
    return depth


# レストポーズの差を吸収する補正を部位ごとに用意する。
# 対象の姿勢 = Mixamoのレストからの変化量 × 対象のレスト姿勢。
# TポーズとAポーズの違いがあっても、静止時は対象のレストのままになる。
prepared = []
for key, source_name, target_name in pairs:
    source_rest = rest_world(source_rig, source_name).to_3x3().normalized()
    target_rest = rest_world(target_rig, target_name).to_3x3().normalized()
    prepared.append({
        'key': key,
        'source': source_name,
        'target': target_name,
        'correction': source_rest.inverted() @ target_rest,
        'depth': depth_of(target_rig, target_name),
    })
prepared.sort(key=lambda item: item['depth'])

# 腰の移動は身長比（腰の高さ比）でスケールする。
source_hips_rest = rest_world(source_rig, source_bones['hips'])
target_hips_rest = rest_world(target_rig, target_bones['hips'])
source_height = abs(source_hips_rest.translation.z)
target_height = abs(target_hips_rest.translation.z)
height_ratio = 1.0
if source_height > 0.001 and target_height > 0.001:
    height_ratio = max(0.05, min(20.0, target_height / source_height))
print('MIXAMO_HEIGHT_RATIO %.3f' % height_ratio, flush=True)

for pose_bone in target_rig.pose.bones:
    pose_bone.rotation_mode = 'QUATERNION'
if target_rig.animation_data is None:
    target_rig.animation_data_create()
target_action = bpy.data.actions.new(name='RetargetedAnimation')
target_rig.animation_data.action = target_action

root_start = None
root_end = None
print('MIXAMO_STAGE bake', flush=True)
target_world_inverse = target_rig.matrix_world.inverted()
total_frames = frame_end - frame_start + 1
for offset in range(total_frames):
    frame = frame_start + offset
    scene.frame_set(frame)
    bpy.context.view_layer.update()
    # 対象をレストへ戻してから、親から順に姿勢を決める。
    for pose_bone in target_rig.pose.bones:
        pose_bone.rotation_quaternion = (1.0, 0.0, 0.0, 0.0)
        pose_bone.location = (0.0, 0.0, 0.0)
        pose_bone.scale = (1.0, 1.0, 1.0)
    bpy.context.view_layer.update()
    for item in prepared:
        source_pose = source_rig.pose.bones[item['source']]
        source_world = source_rig.matrix_world @ source_pose.matrix
        desired_rotation = (source_world.to_3x3().normalized()
                            @ item['correction'])
        target_pose = target_rig.pose.bones[item['target']]
        if item['key'] == 'hips':
            # ルートモーション候補か分かるよう水平移動量を記録する。
            if root_start is None:
                root_start = source_world.translation.copy()
            root_end = source_world.translation.copy()
            # In Placeなら水平移動はほぼ0のまま、上下動だけが移る。
            displacement = (source_world.translation
                            - source_hips_rest.translation)
            translation = (target_hips_rest.translation
                           + displacement * height_ratio)
        else:
            head_world = (target_rig.matrix_world
                          @ target_pose.head)
            translation = head_world
        desired_world = (Matrix.Translation(translation)
                         @ desired_rotation.to_4x4())
        target_pose.matrix = target_world_inverse @ desired_world
        bpy.context.view_layer.update()
    for item in prepared:
        target_pose = target_rig.pose.bones[item['target']]
        target_pose.keyframe_insert(
            data_path='rotation_quaternion', frame=frame)
        if item['key'] == 'hips':
            target_pose.keyframe_insert(
                data_path='location', frame=frame)
    if offset % 60 == 0:
        print('MIXAMO_STAGE bake %d/%d' % (offset + 1, total_frames),
              flush=True)

scene.frame_start = frame_start
scene.frame_end = frame_end
if root_start is not None and root_end is not None:
    # BlenderはZが上。水平成分だけを身長比で換算して知らせる。
    root_delta = root_end - root_start
    root_meters = ((root_delta.x ** 2 + root_delta.y ** 2) ** 0.5
                   * height_ratio)
    print('MIXAMO_ROOT_MOTION %.3f' % root_meters, flush=True)

# Mixamo側のオブジェクトは書き出さない。対象モデルのリグと
# メッシュだけを残し、モデル変換時と同じ軸設定で書き出す。
print('MIXAMO_STAGE export', flush=True)
for obj in list(mixamo_objects):
    bpy.data.objects.remove(obj, do_unlink=True)
for obj in bpy.data.objects:
    obj.select_set(obj in target_objects)
bpy.context.view_layer.objects.active = target_rig
try:
    bpy.ops.export_scene.fbx(
        filepath=destination, use_selection=True,
        object_types={'ARMATURE', 'MESH', 'EMPTY'},
        add_leaf_bones=False, bake_anim=True,
        bake_anim_use_all_bones=True,
        bake_anim_use_nla_strips=False,
        bake_anim_use_all_actions=False,
        bake_anim_force_startend_keying=True,
        axis_forward='-Z', axis_up='Y')
except Exception as error:
    traceback.print_exc()
    fail('FBXを書き出せません: ' + repr(error))
if not os.path.isfile(destination) or os.path.getsize(destination) == 0:
    fail('FBXが書かれませんでした: ' + destination)
print('MIXAMO_OK ' + str(os.path.getsize(destination)), flush=True)
'''
        return (script.replace("__ALIASES__", aliases)
                .replace("__REQUIRED__", required))

    # ------------------------------------------------------------------
    # VRoid（VRM）取込・Blender変換
    # ------------------------------------------------------------------
    def import_vrm(self, model_path, source_path):
        chosen = filedialog.askopenfilename(
            title="VRoidモデル（.vrm）を取り込む",
            filetypes=[("VRoidモデル", "*.vrm"),
                       ("すべてのファイル", "*.*")])
        if not chosen:
            return
        source = Path(chosen)
        destination_dir = (self.repository_root / "assets" / "models" /
                           "imported" / source.stem)
        try:
            destination_dir.mkdir(parents=True, exist_ok=True)
            destination = destination_dir / source.name
            if source.resolve() != destination.resolve():
                shutil.copy2(source, destination)
        except OSError as error:
            self.log(f"VRMを取り込めません: {error}", "error")
            return
        relative = self.to_relative_path(destination)
        # 元VRMパスを保持し、モデル欄にも入れてSceneへ静止メッシュを
        # 表示する。ゲームで使う段階でFBX→MV1へ変換して差し替える。
        self.set_value(source_path, relative, record_history=False)
        self.set_value(model_path, relative, record_history=False)
        # 揺れもの設定を設定ファイルへ書き出す。銃には付けない。
        kind = model_path[0] if model_path else ""
        spring_chains = self._vrm_spring_bones(destination)
        if kind in ("player", "enemy"):
            # 種類別モデルなら、その種類の揺れもの欄へ入れる。
            self.set_value(
                (*model_path[:-1], "springBones"),
                {"enabled": True, "unitScale": 100.0,
                 "chains": spring_chains},
                record_history=False)
        self.push_history()
        self.refresh_inspector()
        self.update_project_panel(relative, relative)
        self.draw_preview(force=True)
        self.log(f"VRMを取り込みました: {relative}", "ok")
        meta = self._vrm_metadata(destination)
        if meta is None:
            self.log("VRMのメタ情報を読めませんでした。ファイルが"
                     "壊れている可能性があります。", "warning")
        else:
            self.log(f"VRM: {meta['title'] or destination.name} / "
                     f"作者: {meta['author'] or '（不明）'} / "
                     f"{meta['specVersion']}"
                     + (f" / バージョン: {meta['version']}"
                        if meta["version"] else ""))
            license_text = meta["license"] or meta["licenseUrl"]
            if license_text:
                self.log(f"ライセンス表記: {license_text}", "warning")
            self.log("利用条件（商用利用・改変・再配布など）はモデル"
                     "ごとのライセンス表記に従ってください。", "warning")
            self.log(f"埋め込みテクスチャ: "
                     f"{meta['embeddedTextureCount']}件"
                     f"（全{meta['textureCount']}件）。")
        if spring_chains:
            bone_count = sum(len(chain["bones"])
                             for chain in spring_chains)
            collider_count = sum(len(chain["colliders"])
                                 for chain in spring_chains)
            self.log(f"揺れもの: {len(spring_chains)}チェーン / "
                     f"{bone_count}ボーン / 衝突球{collider_count}個を"
                     "設定へ書き出しました。Inspectorの"
                     "「揺れもの（SpringBone）」で調整できます。", "ok")
        else:
            self.log("このVRMには揺れもの設定がありませんでした。")
        self.log("Sceneには静止メッシュとして表示されます。ゲームで"
                 "使うには「VRM→FBX変換（Blender）」の後、「FBXを変換」"
                 "でMV1へ変換してください。", "warning")

    def find_blender(self):
        configured = self.editor_settings.get("blenderPath", "")
        if configured and Path(configured).exists():
            return Path(configured)
        found = shutil.which("blender")
        if found:
            return Path(found)
        candidates = []
        for base in (os.environ.get("ProgramFiles", ""),
                     os.environ.get("ProgramFiles(x86)", "")):
            if base:
                candidates.extend(
                    Path(base).glob(
                        "Blender Foundation/Blender */blender.exe"))
                candidates.append(
                    Path(base) / "Steam" / "steamapps" / "common" /
                    "Blender" / "blender.exe")
        candidates.extend(Path("/Applications").glob(
            "Blender.app/Contents/MacOS/Blender"))
        existing = [path for path in candidates if path.exists()]
        return sorted(existing)[-1] if existing else None

    def _log_vrm_conversion_steps(self):
        self.log("VRM→FBX変換にはBlenderとVRM Add-onが必要です。", "warning")
        self.log("手順: 1) blender.org からBlenderを入れる "
                 "2) VRM Add-on（extensions.blender.org の VRM）を"
                 "Blenderへ入れる "
                 "3) エディタの「VRM→FBX変換（Blender）」を押す。")
        self.log("手動でも変換できます。BlenderでVRMを開き、"
                 "ファイル→エクスポート→FBXで書き出して、"
                 "assets/models/imported/ の同じフォルダへ置いてから"
                 "「FBXを変換」を押してください。")
        self.log("Blenderが無い間も、VRMの静止メッシュ表示と"
                 "メタ情報確認は使えます。")

    def convert_vrm_to_fbx(self, model_path, source_path):
        if self.vrm_conversion_running:
            self.log("VRM変換は既に実行中です。終わるまで待って"
                     "ください。", "warning")
            return
        vrm_value = ""
        for value in (self.get_value(source_path),
                      self.get_value(model_path)):
            if value and value.lower().endswith(".vrm"):
                vrm_value = value
                break
        if not vrm_value:
            self.log("先に「VRoid取込（.vrm）」でVRMを指定して"
                     "ください。", "warning")
            return
        vrm_path = self.resolve_path(vrm_value)
        if not vrm_path.exists():
            self.log(f"VRMが見つかりません: {vrm_value}", "error")
            return
        blender = self.find_blender()
        if blender is None:
            chosen = filedialog.askopenfilename(
                title="blender.exe を選ぶ（無ければキャンセル）",
                filetypes=[("実行ファイル", "*.exe"),
                           ("すべてのファイル", "*.*")])
            if not chosen:
                self._log_vrm_conversion_steps()
                return
            blender = Path(chosen)
            self.editor_settings["blenderPath"] = str(blender)
            self.save_editor_settings()
        output_path = vrm_path.with_suffix(".fbx")
        self.log(f"VRM→FBX変換をバックグラウンドで開始します: {vrm_value}")
        self.log("Blenderの画面やコンソール窓は開きません。"
                 "出力はこのConsoleへ出ます。")
        self.vrm_job_cancelled = False
        self._set_vrm_status("BlenderでFBXへ変換中…", 25, running=True)

        def worker():
            success, reason = self._run_blender_vrm_conversion(
                blender, vrm_path, output_path)
            self._post_to_ui(self._finish_vrm_conversion, success,
                             reason, output_path)

        threading.Thread(target=worker, daemon=True).start()

    def _finish_vrm_conversion(self, success, message, output_path):
        self.vrm_conversion_running = False
        self.vrm_conversion_process = None
        self._set_vrm_status(
            "FBX変換が終わりました" if success else
            f"FBX変換に失敗しました: {message}", 100, finished=success)
        if success:
            self.log(f"FBXへ変換しました: "
                     f"{self.to_relative_path(output_path)}", "ok")
            self.log("次に「FBXを変換」でDxLibModelViewerを開き、"
                     ".mv1として保存してから「変換後MV1を選ぶ」で"
                     "設定へ反映してください。", "warning")
        else:
            self.log(message, "error")
            self._log_vrm_conversion_steps()

    # ------------------------------------------------------------------
    # 設定ファイル・プリセット・起動
    # ------------------------------------------------------------------
    def load_config(self):
        if self.config_path.exists():
            try:
                loaded = json.loads(
                    self.config_path.read_text(encoding="utf-8-sig"))
                self.config = merge_defaults(loaded, default_config())
                if migrate_enemy_types(loaded, self.config):
                    self.log("盾・ボスの種類別設定を従来の土台から"
                             "移しました。保存すると設定へ残ります。",
                             "ok")
                if migrate_legacy_scale_and_camera(self.config):
                    self.log("旧既定値のモデル寸法とカメラを新しい既定値へ"
                             "移しました。保存すると設定へ残ります。", "ok")
                if migrate_legacy_magazine_capacity(self.config):
                    self.log("旧既定値の装填数を6発へ移しました。"
                             "保存すると設定へ残ります。", "ok")
                self.log(f"設定を読み込みました: {self.config_path}", "ok")
            except (OSError, ValueError) as error:
                self.config = default_config()
                self.log(f"設定を読めないため既定値で開始します: {error}",
                         "warning")
        else:
            self.config = default_config()
            self.log("設定ファイルが無いため既定値で開始します。"
                     "保存すると config/tuning.json が作られます。")
        self.is_dirty = False
        self.save_state_label.configure(text="保存済み")
        self.undo_stack = [copy.deepcopy(self.config)]
        self.redo_stack = []
        self._update_history_buttons()
        self.update_project_panel()

    def save_config(self, create_backup=True, quiet=False,
                    record_history=True):
        if self._autosave_timer is not None:
            self.root.after_cancel(self._autosave_timer)
            self._autosave_timer = None
        try:
            self.config_path.parent.mkdir(parents=True, exist_ok=True)
            if create_backup and self.config_path.exists():
                backup_dir = self.config_path.parent / "backups"
                backup_dir.mkdir(parents=True, exist_ok=True)
                stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
                backup = backup_dir / f"tuning_{stamp}.json"
                shutil.copy2(self.config_path, backup)
                self.log(f"バックアップ: {backup.name}")
            self.config_path.write_text(
                json.dumps(self.config, ensure_ascii=False, indent=2) + "\n",
                encoding="utf-8")
        except OSError as error:
            self.log(f"保存できません: {error}", "error")
            if not quiet:
                messagebox.showerror("保存エラー", str(error))
            return False
        self.is_dirty = False
        self.save_state_label.configure(text="保存済み（実行中へ反映）")
        if record_history:
            self.push_history()
        if not quiet:
            self.log(f"保存しました: {self.config_path}", "ok")
        return True

    def save_preset(self):
        preset_dir = self.repository_root / "config" / "presets"
        preset_dir.mkdir(parents=True, exist_ok=True)
        chosen = filedialog.asksaveasfilename(
            title="プリセットを保存", initialdir=str(preset_dir),
            defaultextension=".json",
            filetypes=[("JSON", "*.json")])
        if not chosen:
            return
        try:
            Path(chosen).write_text(
                json.dumps(self.config, ensure_ascii=False, indent=2) + "\n",
                encoding="utf-8")
            self.log(f"プリセットを保存しました: {chosen}", "ok")
        except OSError as error:
            self.log(f"プリセットを保存できません: {error}", "error")

    def load_preset(self):
        preset_dir = self.repository_root / "config" / "presets"
        chosen = filedialog.askopenfilename(
            title="プリセットを読み込む",
            initialdir=str(preset_dir) if preset_dir.is_dir()
            else str(self.repository_root),
            filetypes=[("JSON", "*.json"), ("すべてのファイル", "*.*")])
        if not chosen:
            return
        try:
            loaded = json.loads(Path(chosen).read_text(encoding="utf-8-sig"))
        except (OSError, ValueError) as error:
            self.log(f"プリセットを読めません: {error}", "error")
            return
        self.config = merge_defaults(loaded, default_config())
        migrate_enemy_types(loaded, self.config)
        self.mark_dirty()
        self.push_history()
        self.refresh_inspector()
        self.draw_preview()
        self.log(f"プリセットを読み込みました: {chosen}"
                 "（自動保存され、実行中へ反映されます）", "ok")

    def reset_defaults(self):
        if not messagebox.askyesno("既定値へ戻す",
                                   "現在の編集内容を既定値へ戻しますか？"):
            return
        self.config = default_config()
        self.mark_dirty()
        self.push_history()
        self.refresh_inspector()
        self.draw_preview()
        self.log("既定値へ戻しました。自動保存され、実行中へ反映されます。")

    # 表示モードや生成モードの挙動を決めるソース。
    # これらより実行ファイルが古いと、引数を無視して通常ゲームとして
    # 起動する等の症状になるため、鮮度を確認する。
    _EXECUTABLE_SOURCE_PATHS = (
        "Code/WinMain.cpp",
        "App/ModelPreviewRenderer.cpp",
        "App/ModelPreviewRenderer.h",
        "App/GameApplication.cpp",
        "App/GameApplication.h",
        "Sys/TuningConfig.cpp",
        "Game/PlayerDraw.cpp",
        "Game/PlayerCombat.cpp",
        "Game/Animator.cpp",
    )

    def _game_executable_candidates(self):
        candidates = []
        configured = self.editor_settings.get("gameExecutablePath", "")
        if configured:
            candidates.append(Path(configured))
        candidates.extend([
            self.repository_root / "x64" / "Release" / "ThroallIn.exe",
            self.repository_root / "x64" / "Debug" / "ThroallIn.exe",
            self.repository_root / "Release" / "ThroallIn.exe",
            self.repository_root / "Debug" / "ThroallIn.exe",
            self.repository_root / "ThroallIn.exe",
        ])
        existing = []
        seen = set()
        for candidate in candidates:
            key = str(candidate).lower()
            if key not in seen and candidate.exists():
                seen.add(key)
                existing.append(candidate)
        return existing

    def find_game_executable(self, prompt=True):
        # ルート直下の古いコピー等を掴まないよう、候補の中で
        # 最も新しい実行ファイルを使う。
        candidates = self._game_executable_candidates()
        if candidates:
            return max(candidates,
                       key=lambda path: path.stat().st_mtime_ns)
        if not prompt:
            return None
        chosen = filedialog.askopenfilename(
            title="ゲーム実行ファイルを選ぶ",
            initialdir=str(self.repository_root),
            filetypes=[("実行ファイル", "*.exe"),
                       ("すべてのファイル", "*.*")])
        if not chosen:
            return None
        self.editor_settings["gameExecutablePath"] = chosen
        self.save_editor_settings()
        return Path(chosen)

    def _executable_freshness(self, executable=None):
        """(古いか, 実行ファイル, 最も新しい関係ソース) を返す。"""
        if executable is None:
            executable = self.find_game_executable(prompt=False)
        if executable is None:
            return False, None, None
        try:
            executable_time = executable.stat().st_mtime
        except OSError:
            return False, executable, None
        newest_source = None
        newest_time = 0.0
        for relative in self._EXECUTABLE_SOURCE_PATHS:
            source = self.repository_root / relative
            try:
                modified = source.stat().st_mtime
            except OSError:
                continue
            if modified > newest_time:
                newest_time = modified
                newest_source = source
        # ファイルコピー直後等の誤判定を避けるため数秒の猶予を持つ。
        is_stale = newest_source is not None and \
            executable_time + 2.0 < newest_time
        return is_stale, executable, newest_source

    def _update_executable_status(self):
        is_stale, executable, newest_source = \
            self._executable_freshness()
        if self.exe_status_label is not None:
            if executable is None:
                text, color = "exe未ビルド", COLORS["warning"]
            elif is_stale:
                text, color = "要再ビルド", COLORS["error"]
            else:
                text, color = "exe最新", COLORS["muted"]
            try:
                self.exe_status_label.configure(text=text, foreground=color)
            except tk.TclError:
                pass
        if executable is None:
            self._log_model_preview_once(
                "no-executable",
                "ゲーム実行ファイルがありません。Visual Studioで"
                "ビルドしてください。", "warning")
        elif is_stale:
            key = f"{executable}:{executable.stat().st_mtime_ns}"
            if key != self._exe_stale_warned_key:
                self._exe_stale_warned_key = key
                self.log(
                    f"ゲームの再ビルドが必要です。実行ファイル "
                    f"{executable} が {newest_source.name} より古いため、"
                    "表示モードや実モデル生成の引数が効かない可能性が"
                    "あります。HierarchyのBuildかVisual Studioで"
                    "ビルドしてください。", "error")
        return is_stale, executable, newest_source

    def _warn_if_executable_stale(self, context):
        """古ければ警告してTrue（生成は止める）。"""
        is_stale, executable, newest_source = \
            self._update_executable_status()
        if not is_stale:
            return False
        self.log(
            f"{context}を中止しました。実行ファイルが古いままでは"
            "引数が無視され、通常ゲームとして起動してしまいます。"
            "先にゲームを再ビルドしてください。", "error")
        if messagebox.askyesno(
                "ゲームの再ビルドが必要です",
                f"実行ファイルが {newest_source.name} より古いため、"
                f"{context}の引数が効かない可能性があります。\n\n"
                "今すぐビルドしますか？"):
            self.run_build(
                self.editor_settings.get("buildConfiguration", "Release"),
                self.editor_settings.get("buildPlatform", "x64"),
                launch_after=False)
        return True

    def _on_display_setting_changed(self):
        self.editor_settings["displayMode"] = (
            "fullscreen"
            if self.display_mode_var.get() == "フルスクリーン"
            else "windowed")
        self.editor_settings["windowResolution"] = \
            self.window_resolution_var.get()
        self.save_editor_settings()
        self._update_display_controls()

    def _update_display_controls(self):
        if self.window_resolution_combo is None:
            return
        is_fullscreen = (
            self.display_mode_var is not None and
            self.display_mode_var.get() == "フルスクリーン")
        self.window_resolution_combo.configure(
            state="disabled" if is_fullscreen else "readonly")

    def _display_arguments(self):
        if self.display_mode_var is not None and \
                self.display_mode_var.get() == "フルスクリーン":
            return ["--fullscreen"]
        resolution = "1280x720"
        if self.window_resolution_var is not None:
            resolution = self.window_resolution_var.get()
        return ["--windowed", f"--resolution={resolution}"]

    def _is_game_running(self):
        return (self.game_process is not None and
                self.game_process.poll() is None)

    def _update_play_button(self):
        if self.play_button is not None:
            self.play_button.configure(
                text="■ 停止" if self._is_game_running() else "▶ Play")

    def _poll_game_process(self):
        if self.game_process is None:
            return
        if self.game_process.poll() is None:
            return
        kind = self.game_process_kind or "ゲーム"
        self.game_process = None
        self.game_process_kind = ""
        self._update_play_button()
        self.log(f"{kind}を終了しました。")

    def toggle_play(self):
        # Play中は停止ボタンとして働く。連打しても多重起動しない。
        if self._is_game_running():
            self.stop_game()
        else:
            self.launch_game(preview=True)

    def _kill_process_tree(self, process):
        """ゲーム本体と子プロセスをまとめて止める。音も一緒に止まる。"""
        if process is None or process.poll() is not None:
            return
        if sys.platform.startswith("win"):
            try:
                subprocess.run(
                    ["taskkill", "/PID", str(process.pid), "/T", "/F"],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                    timeout=5, **self._hidden_subprocess_kwargs())
                return
            except (OSError, subprocess.TimeoutExpired):
                pass
        try:
            process.kill()
        except OSError:
            pass

    def _untracked_game_pids(self, executable_name):
        """前回のエディタ等から残ったゲームプロセスのPID一覧。"""
        if not sys.platform.startswith("win"):
            return []
        tracked_pid = (self.game_process.pid
                       if self.game_process is not None else None)
        try:
            result = subprocess.run(
                ["tasklist", "/FI", f"IMAGENAME eq {executable_name}",
                 "/FO", "CSV", "/NH"],
                capture_output=True, text=True, timeout=5,
                **self._hidden_subprocess_kwargs())
        except (OSError, subprocess.TimeoutExpired):
            return []
        pids = []
        for line in result.stdout.splitlines():
            parts = [part.strip().strip('"') for part in line.split('","')]
            if len(parts) < 2 or parts[0].lower() != executable_name.lower():
                continue
            try:
                pid = int(parts[1].strip('"'))
            except ValueError:
                continue
            if pid != tracked_pid:
                pids.append(pid)
        return pids

    def stop_game(self, wait=False):
        if winsound is not None:
            try:
                winsound.PlaySound(None, winsound.SND_PURGE)
            except RuntimeError:
                pass
        if not self._is_game_running():
            self._poll_game_process()
            self._update_play_button()
            return
        process = self.game_process
        kind = self.game_process_kind or "ゲーム"
        self.log(f"{kind}を停止します。")
        try:
            process.terminate()
        except OSError as error:
            self.log(f"停止できません: {error}", "error")
            return

        if wait:
            try:
                process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self._kill_process_tree(process)
                try:
                    process.wait(timeout=2)
                except subprocess.TimeoutExpired:
                    pass
            self._poll_game_process()
            self._update_play_button()
            return

        def force_kill_if_needed():
            try:
                process.wait(timeout=2)
            except subprocess.TimeoutExpired:
                self._kill_process_tree(process)

        threading.Thread(target=force_kill_if_needed, daemon=True).start()
        # 終了確認とボタン復帰は _poll_game_process が行う。

    def _on_close(self):
        if self.is_dirty:
            self.save_config(create_backup=False, quiet=True,
                             record_history=False)
        # エディタだけ閉じてゲームが残ると、次回起動時に音が重なる。
        self.stop_game(wait=True)
        self.root.destroy()

    def launch_game(self, preview=False, animation_preview=False):
        self._poll_game_process()
        if self._is_game_running():
            self.log("既に起動中です。停止してから起動してください。",
                     "warning")
            self._update_play_button()
            return False
        if self.is_dirty:
            self.log("未保存の変更を設定ファイルへ保存してから起動します。")
            if not self.save_config():
                return False
        gun_offset = self.config["gun"]["offset"]
        self.log(f"設定ファイル: {self.config_path}"
                 f"（銃オフセット X{gun_offset['x']:.2f} "
                 f"Y{gun_offset['y']:.2f} Z{gun_offset['z']:.2f}）")
        executable = self.find_game_executable()
        if executable is None:
            self.log("ゲーム実行ファイルが見つかりません。Visual Studioで"
                     "ビルドしてから起動してください。", "warning")
            return False
        is_stale, _exe, newest_source = self._update_executable_status()
        if is_stale:
            choice = messagebox.askyesnocancel(
                "ゲームの再ビルドが必要です",
                f"実行ファイルが {newest_source.name} より古いため、"
                "ウィンドウ／フルスクリーンの選択が効かない可能性が"
                "あります。\n\n「はい」: 今すぐビルドする\n"
                "「いいえ」: このまま起動する\n"
                "「キャンセル」: 起動しない")
            if choice is None:
                self.log("起動を取り消しました。先に再ビルドして"
                         "ください。", "warning")
                return False
            if choice:
                self.run_build(
                    self.editor_settings.get(
                        "buildConfiguration", "Release"),
                    self.editor_settings.get("buildPlatform", "x64"),
                    launch_after=False)
                return False
            self.log("古い実行ファイルのまま起動します。表示モードが"
                     "効かない場合は再ビルドしてください。", "warning")
        leftover_pids = self._untracked_game_pids(executable.name)
        if leftover_pids:
            self.log("前回のゲームプロセスが残っています: "
                     + ", ".join(str(pid) for pid in leftover_pids)
                     + "。音が重なるため、止めてから起動します。",
                     "warning")
            if not messagebox.askyesno(
                    "残っているゲームプロセス",
                    "前回のゲームが残っています（PID: "
                    + ", ".join(str(pid) for pid in leftover_pids)
                    + "）。\n音が重なるため、止めてから起動しますか？"):
                self.log("起動を取り消しました。タスクマネージャーで"
                         f"{executable.name}を終了してください。",
                         "warning")
                return False
            for pid in leftover_pids:
                try:
                    subprocess.run(
                        ["taskkill", "/PID", str(pid), "/T", "/F"],
                        stdout=subprocess.DEVNULL,
                        stderr=subprocess.DEVNULL, timeout=5,
                        **self._hidden_subprocess_kwargs())
                except (OSError, subprocess.TimeoutExpired):
                    pass
            time.sleep(0.3)
        arguments = [str(executable)]
        if animation_preview:
            arguments.append("--animation-preview")
        elif preview:
            arguments.append("--tuning-preview")
        arguments.extend(self._display_arguments())
        self.log("起動コマンド: " + self._format_command(arguments))
        try:
            self.game_process = subprocess.Popen(
                arguments, cwd=str(self.repository_root))
            self.game_process_kind = (
                "アニメーションプレビュー" if animation_preview else
                "プレビュー" if preview else "ゲーム")
            self._update_play_button()
            self.log(self.game_process_kind +
                     f"を起動しました: {executable}", "ok")
            return True
        except OSError as error:
            self.game_process = None
            self.game_process_kind = ""
            self._update_play_button()
            self.log(f"起動できません: {error}", "error")
            return False

    def launch_preview(self):
        self.launch_game(preview=True)

    def launch_animation_preview(self):
        # Play／ゲーム起動と同じ単一プロセス管理を通すため、
        # 既に起動中なら多重起動せずConsoleへ知らせる。
        self.launch_game(animation_preview=True)

    def open_folder(self, path):
        try:
            if hasattr(os, "startfile"):
                os.startfile(str(path))  # noqa: S606 - リポジトリフォルダ
            elif sys.platform == "darwin":
                subprocess.Popen(["open", str(path)])
            else:
                subprocess.Popen(["xdg-open", str(path)])
        except OSError as error:
            self.log(f"フォルダを開けません: {error}", "error")


def main():
    root = TkinterDnD.Tk() if TkinterDnD is not None else tk.Tk()
    TunerApp(root)
    root.mainloop()


if __name__ == "__main__":
    try:
        main()
    except Exception:
        # pythonw起動ではコンソールが無いため、失敗理由をログへ残して
        # ダイアログでも知らせる。窓が出ないまま終わらせない。
        detail = traceback.format_exc()
        log_path = Path(__file__).resolve().parent / "editor_error.log"
        try:
            with open(log_path, "a", encoding="utf-8") as log_file:
                log_file.write(
                    f"[{datetime.now().isoformat(timespec='seconds')}]\n"
                    f"{detail}\n")
        except OSError:
            pass
        try:
            messagebox.showerror(
                "THROALL`IN Editor",
                "エディタの起動に失敗しました。\n"
                f"詳細は {log_path} を確認してください。\n\n"
                + detail.strip().splitlines()[-1])
        except Exception:
            pass
        raise
