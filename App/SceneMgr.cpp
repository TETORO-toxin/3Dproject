#include "SceneMgr.h"
#include "../Game/Player.h"
#include "../Game/CameraRig.h"
#include "../Sys/Assets.h"
#include "../Game/Enemy.h"
#include "TitleScene.h"
#include "../Sys/EffectManager.h"
#include "../Sys/GlobalEffects.h"
#include "../Sys/DebugPrint.h"
#include "../Game/WeaponPickup.h"
#include "../Game/WeaponTypes.h"
#include "../Game/TimescaleManager.h"

#include "../Sys/Input.h"
#include "../Game/UI3D2D.h"
#include "../Sys/Lighting.h"
#include <cmath>
#include <algorithm>

static void DrawGroundGrid(const VECTOR& planePoint, const VECTOR& planeNormal, float size = 60.0f, float step = 1.0f)
{
    unsigned int col = GetColor(60, 60, 60);
    unsigned int centerCol = GetColor(120, 120, 160);

    VECTOR n = planeNormal;
    float nlen = sqrtf(n.x*n.x + n.y*n.y + n.z*n.z);
    if (nlen < 1e-6f) n = VGet(0.0f, 1.0f, 0.0f);
    else n = VGet(n.x / nlen, n.y / nlen, n.z / nlen);

    VECTOR arbitrary = (fabsf(n.x) < 0.9f) ? VGet(1.0f, 0.0f, 0.0f) : VGet(0.0f, 1.0f, 0.0f);
    VECTOR u = VCross(arbitrary, n);
    float ulen = sqrtf(u.x*u.x + u.y*u.y + u.z*u.z);
    if (ulen < 1e-6f) u = VGet(1.0f, 0.0f, 0.0f);
    else u = VGet(u.x / ulen, u.y / ulen, u.z / ulen);
    VECTOR v = VCross(n, u);
    float vlen = sqrtf(v.x*v.x + v.y*v.y + v.z*v.z);
    if (vlen < 1e-6f) v = VGet(0.0f, 0.0f, 1.0f);
    else v = VGet(v.x / vlen, v.y / vlen, v.z / vlen);

    for (float du = -size; du <= size; du += step) {
        VECTOR offset = VAdd(VScale(u, du), planePoint);
        VECTOR a = VAdd(offset, VScale(v, -size));
        VECTOR b = VAdd(offset, VScale(v, size));
        unsigned int c = (fabsf(du) < 1e-6f) ? centerCol : col;
        DrawLine3D(a, b, c);
    }
    for (float dv = -size; dv <= size; dv += step) {
        VECTOR offset = VAdd(VScale(v, dv), planePoint);
        VECTOR a = VAdd(offset, VScale(u, -size));
        VECTOR b = VAdd(offset, VScale(u, size));
        unsigned int c = (fabsf(dv) < 1e-6f) ? centerCol : col;
        DrawLine3D(a, b, c);
    }
}

void SceneMgr::Init()
{
    assets_ = new AssetsMgr();
    assets_->Init();

    Lighting::InitDefault();

    player_ = new Player(assets_);
    camera_ = new CameraRig();
    player_->SetCamera(camera_);

    navMesh_.Initialize(100, 100, 1.0f, VGet(-50.0f, 0.0f, -50.0f));
    for (int z = 20; z < 30; ++z) {
        for (int x = 40; x < 50; ++x) {
            navMesh_.SetBlocked(x, z, true);
        }
    }

    EffectManager* existing = GetGlobalEffectManager();
    if (existing == nullptr) {
        effects_ = new EffectManager();
        SetGlobalEffectManager(effects_);
    } else {
        effects_ = nullptr;
    }

    prevTimeMs_ = GetNowCount();

    titleScene_ = new TitleScene();
    titleScene_->Init(player_, camera_, assets_);

    groundPoint_ = VGet(0.0f, 0.0f, 0.0f);
    groundNormal_ = VGet(0.0f, 1.0f, 0.0f);
    camera_->SetGroundPlane(groundPoint_, groundNormal_);

    ResetBattle();
}

void SceneMgr::ResetBattle()
{
    for (auto e : enemies_) delete e;
    enemies_.clear();
    weaponPickups_.clear();
    lastNearestPickupIdx_ = -1;
    if (player_) player_->ResetForBattle();
    enemies_.push_back(new Enemy(VGet(6.0f, 0.0f, 10.0f)));
    enemies_.push_back(new Enemy(VGet(-8.0f, 0.0f, 18.0f)));
    enemies_.push_back(new Enemy(VGet(2.0f, 0.0f, 26.0f)));
    for (auto e : enemies_) e->SetNavMesh(&navMesh_);
    timescaleManager_.SetTimescaleImmediate(1.0f);
    lockTarget_ = nullptr;
    prevLockButton_ = false;
    if (camera_) camera_->ResetForBattle();
    defeatedCount_ = 0;
    battleTime_ = 0.0f;
    resultClear_ = false;
    battleReady_ = true;
    prevTimeMs_ = GetNowCount();
}

void SceneMgr::DrawBattleHud() const
{
    if (!player_) return;
    const float hpRate = player_->GetMaxHP() > 0.0f ? player_->GetHP() / player_->GetMaxHP() : 0.0f;
    DrawBox(10, 10, 270, 28, GetColor(35, 35, 35), TRUE);
    DrawBox(10, 10, 10 + (int)(260.0f * hpRate), 28, GetColor(80, 220, 120), TRUE);
    DrawFormatString(10, 34, GetColor(255,255,255), "HP %.0f / %.0f    Enemies %d    Time %.1f",
                     player_->GetHP(), player_->GetMaxHP(), (int)enemies_.size(), battleTime_);
    if (player_->GetCombo() > 1) {
        DrawFormatString(10, 56, GetColor(255,220,90), "%d COMBO", player_->GetCombo());
    }
    int screenW = 1280, screenH = 720;
    GetDrawScreenSize(&screenW, &screenH);
    const int cx = screenW / 2;
    const int cy = screenH / 2;
    // Crosshair: cyan in the just window, yellow when a reflect target is
    // lined up, faint otherwise.
    const unsigned int cross = player_->IsJustWindow() ? GetColor(0,255,255)
                               : (player_->HasReflectCandidate() ? GetColor(255,220,90)
                                                                 : GetColor(200,210,220));
    DrawLine(cx - 14, cy, cx - 4, cy, cross);
    DrawLine(cx + 4, cy, cx + 14, cy, cross);
    DrawLine(cx, cy - 14, cx, cy - 4, cross);
    DrawLine(cx, cy + 4, cx, cy + 14, cross);
    DrawCircle(cx, cy, 3, cross, FALSE);
    if (lockTarget_ != nullptr) {
        DrawFormatString(cx - 34, cy + 64, GetColor(255,160,90), "LOCK ON");
    }
    if (player_->IsJustWindow()) {
        DrawFormatString(cx - 110, cy - 64, GetColor(0,255,255), "JUST WINDOW - RELEASE!");
    } else if (player_->GetJustFeedbackTimer() > 0.0f) {
        DrawFormatString(cx - 26, cy - 64, GetColor(0,255,255), "JUST!");
    }
    DrawFormatString(10, screenH - 28, GetColor(190,200,210),
                     "WASD:Move  Mouse:Camera  Hold/Release LMB:Coin  RMB/Q/PadY:Lock  X:Dodge  Space:Jump");
}

void SceneMgr::DrawResult() const
{
    DrawBox(0, 0, 1920, 1080, GetColor(5, 8, 14), TRUE);
    DrawFormatString(540, 240, resultClear_ ? GetColor(120,255,180) : GetColor(255,110,110),
                     resultClear_ ? "MISSION CLEAR" : "GAME OVER");
    if (player_) {
        DrawFormatString(540, 290, GetColor(255,255,255),
                         "Defeated %d / 3    Just %d    Max Combo %d    Time %.1f",
                         defeatedCount_, player_->GetJustCount(), player_->GetMaxCombo(), battleTime_);
    }
    DrawFormatString(540, 340, GetColor(220,230,240), "Press Enter to return to Title");
}

SceneMgr::~SceneMgr()
{
    if (titleScene_) { delete titleScene_; titleScene_ = nullptr; }
    for (auto e : enemies_) { delete e; }
    enemies_.clear();
    if (camera_) { delete camera_; camera_ = nullptr; }
    if (player_) { delete player_; player_ = nullptr; }
    if (assets_) { delete assets_; assets_ = nullptr; }
    effects_ = nullptr;
}

void SceneMgr::Update()
{
    InputState in = PollInput();
    PadState pad = PollPad();
    const bool lockButton = IsButtonDown(pad, PAD_INPUT_4) || CheckHitKey(KEY_INPUT_Q) || in.mouseRight;
    const bool lockPressed = lockButton && !prevLockButton_;
    prevLockButton_ = lockButton;
    const bool enterDown = CheckHitKey(KEY_INPUT_RETURN) != 0;
    const bool enterPressed = enterDown && !prevEnterDown_;
    prevEnterDown_ = enterDown;

    unsigned int now = GetNowCount();
    float dt = (now - prevTimeMs_) / 1000.0f;
    prevTimeMs_ = now;
    if (dt < 0.0f) dt = 0.0f;
    if (dt > 0.05f) dt = 0.05f;

    const bool charging = currentScene_ == Scene::Base && player_ && player_->IsThrowCharging();
    timescaleManager_.SetTargetTimescale(charging ? 0.25f : 1.0f);
    timescaleManager_.Update(dt);
    const float effectiveDt = dt * timescaleManager_.GetCurrentTimescale();

    if (currentScene_ == Scene::Title) {
        const bool start = titleScene_->Update();
        titleScene_->Draw();
        if (start && enterPressed) {
            if (!battleReady_) ResetBattle();
            battleReady_ = false;
            prevTimeMs_ = GetNowCount();
            ChangeScene(Scene::Base);
        }
        return;
    }

    if (currentScene_ == Scene::Result) {
        DrawResult();
        if (enterPressed) {
            ResetBattle();
            if (titleScene_) titleScene_->ResetStartRequest();
            ChangeScene(Scene::Title);
        }
        return;
    }

    // Battle (Base). Mission is retained as a legacy enum value only.
    battleTime_ += dt;
    if (lockTarget_ != nullptr) {
        VECTOR toLock = VSub(lockTarget_->GetPosition(), player_->GetPosition());
        toLock.y = 0.0f;
        if (lockTarget_->IsDead() || VSize(toLock) > 32.0f) lockTarget_ = nullptr;
    }
    player_->UpdateLogic(effectiveDt, in);
    player_->UpdateCoinThrow(dt, in, enemies_, lockTarget_); // raw dt: coin scales itself once

    auto pruneDeadEnemies = [&]() {
        for (auto it = enemies_.begin(); it != enemies_.end();) {
            if ((*it)->IsDead()) {
                if (lockTarget_ == *it) lockTarget_ = nullptr;
                delete *it;
                it = enemies_.erase(it);
                ++defeatedCount_;
            } else {
                ++it;
            }
        }
    };
    pruneDeadEnemies();
    if (enemies_.empty()) {
        resultClear_ = true;
        ChangeScene(Scene::Result);
        DrawResult();
        return;
    }

    VECTOR ppos = player_->GetPosition();
    EffectManager* gem = GetGlobalEffectManager();
    if (gem) {
        VECTOR forward = camera_ ? camera_->GetForwardXZ() : VGet(0.0f, 0.0f, 1.0f);
        float fl = sqrtf(forward.x*forward.x + forward.y*forward.y + forward.z*forward.z);
        if (fl > 1e-6f) forward = VGet(forward.x/fl, forward.y/fl, forward.z/fl);
        else forward = VGet(0.0f, 0.0f, 1.0f);
        gem->Update(ppos, forward);
    }

    DrawGroundGrid(groundPoint_, groundNormal_, 60.0f, 1.0f);

    // Lock-on candidate: alive enemy nearest the camera-forward direction.
    Enemy* best = nullptr;
    float bestScore = 1e9f;
    VECTOR camForward = camera_ ? camera_->GetForwardXZ() : VGet(0.0f, 0.0f, 1.0f);
    for (auto e : enemies_) {
        if (e->IsDead()) continue;
        VECTOR toEnemy = VSub(e->GetPosition(), ppos);
        toEnemy.y = 0.0f;
        const float dist = VSize(toEnemy);
        if (dist < 0.001f || dist > 30.0f) continue;
        const float dot = clamp((camForward.x * toEnemy.x + camForward.z * toEnemy.z) / dist, -1.0f, 1.0f);
        const float angle = acosf(dot);
        if (angle > 35.0f * 3.14159f / 180.0f) continue;
        const float score = angle * 2.0f + dist * 0.05f;
        if (score < bestScore) { bestScore = score; best = e; }
    }
    if (lockPressed) {
        lockTarget_ = (lockTarget_ != nullptr) ? nullptr : best;
    }
    const bool locked = lockTarget_ != nullptr;

    if (player_->IsThrowCharging() || player_->HasCoinInAir()) {
        // Shoulder-aim framing: look between the coin and its reflect
        // candidate so both stay near the crosshair, clear of the model.
        VECTOR aimLook = player_->GetCoinPosition();
        if (player_->HasReflectCandidate()) {
            VECTOR candidate = player_->GetReflectCandidatePosition();
            aimLook = VAdd(VScale(aimLook, 0.45f), VScale(candidate, 0.55f));
        }
        camera_->Update(ppos, aimLook, true, dt, true);
    } else if (locked) {
        camera_->Update(ppos, VAdd(lockTarget_->GetPosition(), VGet(0.0f, 1.2f, 0.0f)), true, dt);
    } else {
        camera_->Update(ppos, VGet(0,0,0), false, dt);
    }

    ppos = player_->GetPosition();
    for (auto e : enemies_) {
        e->SetTarget(ppos);
        e->Update(effectiveDt, enemies_, ppos);
        if (e->ConsumeAttackHit()) {
            VECTOR diff = VSub(ppos, e->GetPosition());
            const float distXZ = sqrtf(diff.x * diff.x + diff.z * diff.z);
            if (distXZ <= 2.7f && fabsf(diff.y) < 2.0f) player_->TakeDamage(12.0f);
        }
    }
    pruneDeadEnemies();

    struct EnemyDepth { Enemy* e; float z; bool uiVisible; float screenX; float screenY; };
    std::vector<EnemyDepth> edepths;
    VECTOR camPos = camera_->GetCameraPosition();
    VECTOR fwd = camera_->GetForward();
    float fl = sqrtf(fwd.x*fwd.x + fwd.y*fwd.y + fwd.z*fwd.z);
    if (fl < 1e-6f) fwd = VGet(0.0f, 0.0f, 1.0f);
    else fwd = VGet(fwd.x/fl, fwd.y/fl, fwd.z/fl);

    for (auto e : enemies_) {
        VECTOR epos = e->GetPosition();
        VECTOR camTo = VSub(epos, camPos);
        const float zcam = fwd.x * camTo.x + fwd.y * camTo.y + fwd.z * camTo.z;
        VECTOR head = VAdd(epos, VGet(0.0f, 2.0f, 0.0f));
        VECTOR camToHead = VSub(head, camPos);
        const float zcamHead = fwd.x * camToHead.x + fwd.y * camToHead.y + fwd.z * camToHead.z;
        bool uiVis = false;
        float sX = 0.0f, sY = 0.0f;
        if (zcamHead > 0.001f) {
            VECTOR scr = ConvWorldPosToScreenPos(head);
            sX = scr.x; sY = scr.y;
            uiVis = scr.z > 0.01f && std::fabs(scr.x) < 10000.0f && std::fabs(scr.y) < 10000.0f;
        }
        edepths.push_back({e, zcam, uiVis, sX, sY});
    }

    for (const auto& ed : edepths) {
        if (!ed.uiVisible) continue;
        DrawCircle((int)ed.screenX, (int)ed.screenY, 18, GetColor(0,255,255), FALSE, 2);
        DrawEnemyUI(*ed.e, locked && ed.e == lockTarget_);
        if (ed.e->IsAttacking()) {
            DrawFormatString((int)ed.screenX - 10, (int)ed.screenY - 78, GetColor(255,80,80), "!");
        }
    }

    VECTOR camToPlayer = VSub(ppos, camPos);
    const float playerZ = fwd.x * camToPlayer.x + fwd.y * camToPlayer.y + fwd.z * camToPlayer.z;
    std::sort(edepths.begin(), edepths.end(),
              [](const EnemyDepth& a, const EnemyDepth& b) { return a.z > b.z; });
    for (const auto& ed : edepths) if (ed.z > playerZ) ed.e->Draw();
    player_->Draw();
    player_->DrawCoinThrowEffect();
    player_->DrawReflectTrajectory();
    for (const auto& ed : edepths) if (ed.z <= playerZ) ed.e->Draw();
    if (gem) gem->Draw();
    DrawBattleHud();

    if (enemies_.empty()) {
        resultClear_ = true;
        ChangeScene(Scene::Result);
    } else if (player_->IsDead()) {
        resultClear_ = false;
        ChangeScene(Scene::Result);
    }
}

void SceneMgr::ChangeScene(Scene s)
{
    currentScene_ = s;
}

SceneMgr::Scene SceneMgr::GetCurrentScene() const
{
    return currentScene_;
}

int SceneMgr::FindNearestPickupIndex(const VECTOR& ppos) const
{
    int nearestIdx = -1;
    float nearestDist2 = 1e9f;
    for (size_t i = 0; i < weaponPickups_.size(); ++i) {
        const auto &wp = weaponPickups_[i];
        if (wp.IsPicked()) continue;
        float dx = wp.GetPosition().x - ppos.x;
        float dz = wp.GetPosition().z - ppos.z;
        float d2 = dx*dx + dz*dz;
        if (d2 < nearestDist2) { nearestDist2 = d2; nearestIdx = (int)i; }
    }
    return nearestIdx;
}

void SceneMgr::UpdateWeaponPickups(const InputState& in, const VECTOR& ppos)
{
    lastNearestPickupIdx_ = -1;
    lastNearestPickupDist2_ = 1e9f;
    for (size_t i = 0; i < weaponPickups_.size(); ++i) {
        const auto &wp = weaponPickups_[i];
        if (wp.IsPicked()) continue;
        float dx = wp.GetPosition().x - ppos.x;
        float dz = wp.GetPosition().z - ppos.z;
        float d2 = dx*dx + dz*dz;
        if (d2 < lastNearestPickupDist2_) { lastNearestPickupDist2_ = d2; lastNearestPickupIdx_ = (int)i; }
    }

    if (lastNearestPickupIdx_ != -1) {
        const auto &wp = weaponPickups_[lastNearestPickupIdx_];
        float range2 = pickupRange_ * pickupRange_;
        if (lastNearestPickupDist2_ <= range2) {
            if (in.interactPressed) {
                Game::WeaponType newW = wp.GetType();
                Game::WeaponType old = player_->EquipWeapon(newW);
                weaponPickups_[lastNearestPickupIdx_].MarkPicked();
                if (old != Game::WeaponType::None) {
                    VECTOR dropPos = wp.GetPosition();
                    weaponPickups_.push_back(Game::WeaponPickup(old, dropPos));
                }
            }
        }
    }
}

void SceneMgr::DrawWeaponPickups()
{
    if (lastNearestPickupIdx_ != -1) {
        const auto &wp = weaponPickups_[lastNearestPickupIdx_];
        float range2 = pickupRange_ * pickupRange_;
        if (lastNearestPickupDist2_ <= range2) {
            DrawFormatString(10, 30, GetColor(255,255,0), "E / 取得: %s", Game::GetWeaponName(wp.GetType()));
        }
    }

    weaponPickups_.erase(std::remove_if(weaponPickups_.begin(), weaponPickups_.end(), [](const Game::WeaponPickup &w){ return w.IsPicked(); }), weaponPickups_.end());

    for (auto &wp : weaponPickups_) {
        wp.Draw();
    }
}
