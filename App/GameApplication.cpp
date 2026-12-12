/// @file GameApplication.cpp
/// @brief メインループの実装。

#include "GameApplication.h"

#include "DxLib.h"

void GameApplication::Run(bool isTuningPreview, bool isAnimationPreview)
{
    sceneManager_.Initialize(isTuningPreview, isAnimationPreview);

    while (ProcessMessage() == 0 && CheckHitKey(KEY_INPUT_ESCAPE) == 0) {
        frameLimiter_.BeginFrame();
        ClearDrawScreen();
        sceneManager_.Update();
        ScreenFlip();
        frameLimiter_.WaitForNextFrame();
    }
    // DxLib終了より前に、ループ中のBGMと再生中のSEを止める。
    sceneManager_.Shutdown();
}
