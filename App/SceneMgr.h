#pragma once
#include "DxLib.h"
#include <vector>
#include "../Sys/Input.h"
#include "../Game/TimescaleManager.h"

class Player;
class CameraRig;
class AssetsMgr;
class Enemy;
class TitleScene;
class EffectManager;

#include "../Game/WeaponPickup.h"
#include "../Game/NavMesh.h"

class SceneMgr
{
public:
    ~SceneMgr();
    enum class Scene
    {
        Title,
        Base,
        Mission,
        Result
    };

    void Init();
    void Update();
    void ChangeScene(Scene s);
    Scene GetCurrentScene() const; // getter for main to observe transitions

private:
    Scene currentScene_ = Scene::Title;
    Game::TimescaleManager timescaleManager_;
    Player* player_ = nullptr;
    CameraRig* camera_ = nullptr;
    // navigation mesh for AI pathfinding
    NavMesh navMesh_;
    AssetsMgr* assets_ = nullptr;
    std::vector<Enemy*> enemies_;
    VECTOR target_ = VGet(0,0,1);

    // ground represented as a plane (point + normal)
    VECTOR groundPoint_ = VGet(0.0f, 0.0f, 0.0f);
    VECTOR groundNormal_ = VGet(0.0f, 1.0f, 0.0f);

    // Title screen camera rotation
    float titleAngle_ = 0.0f; // radians
    unsigned int prevTimeMs_ = 0;

    // Title scene
    TitleScene* titleScene_ = nullptr;
    // owned effect manager (registered as global)
    EffectManager* effects_ = nullptr;
    // --- ・ｽ・ｽ・ｽ・ｽ・ｽs・ｽb・ｽN・ｽA・ｽb・ｽv・ｽﾇ暦ｿｽ ---
    std::vector<Game::WeaponPickup> weaponPickups_;
    float pickupRange_ = 2.0f;
  
    int lastNearestPickupIdx_ = -1;
    float lastNearestPickupDist2_ = 1e9f;


    // Legacy weapon-pickup code is kept compiled but unreachable in THROALL`IN.
    void ResetBattle();
    void DrawBattleHud() const;
    void DrawResult() const;
    bool resultClear_ = false;
    bool battleReady_ = false;
    bool prevEnterDown_ = false;
    int defeatedCount_ = 0;
    float battleTime_ = 0.0f;
    Enemy* lockTarget_ = nullptr;
    bool prevLockButton_ = false;
    void UpdateWeaponPickups(const InputState& in, const VECTOR& ppos);
    void DrawWeaponPickups();
    int FindNearestPickupIndex(const VECTOR& ppos) const;
};
