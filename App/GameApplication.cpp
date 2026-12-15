/// @file GameApplication.cpp
/// @brief メインループの実装。

#include "GameApplication.h"

#include "DxLib.h"

void GameApplication::Run(bool isTuningPreview, bool isAnimationPreview)
{
    sceneManager_.Initialize(isTuningPreview, isAnimationPreview);

    // ESCでは終了しない。終了はタイトルの「終了」から行う。
    while (ProcessMessage() == 0 && !sceneManager_.IsExitRequested()) {
        frameLimiter_.BeginFrame();
        ClearDrawScreen();
        sceneManager_.Update();
        ScreenFlip();
        frameLimiter_.WaitForNextFrame();
    }
    // DxLib終了より前に、ループ中のBGMと再生中のSEを止める。
    sceneManager_.Shutdown();
}
