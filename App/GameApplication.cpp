/// @file GameApplication.cpp
/// @brief メインループの実装。

#include "GameApplication.h"

#include "DxLib.h"

void GameApplication::Run()
{
    sceneManager_.Initialize();

    while (ProcessMessage() == 0 && CheckHitKey(KEY_INPUT_ESCAPE) == 0) {
        frameLimiter_.BeginFrame();
        ClearDrawScreen();
        sceneManager_.Update();
        ScreenFlip();
        frameLimiter_.WaitForNextFrame();
    }
}
