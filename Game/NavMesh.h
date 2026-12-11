/// @file NavMesh.h
/// @brief 敵の経路探索に使う格子状の通行可否マップ。

#pragma once

#include <vector>

#include "DxLib.h"

/// @brief XZ平面の格子で通行可否を保持し、A*で経路を求める。
/// @details 探索用の一時バッファを保持して再利用するため、経路探索のたびに
///          格子全体分のメモリ確保を行わない。単一スレッド前提。
class NavMesh {
public:
    /// @brief 格子を初期化し、全セルを通行可能にする。
    /// @param width X方向のセル数。
    /// @param height Z方向のセル数。
    /// @param cellSize 1セルの一辺の長さ（m）。
    /// @param origin 格子の最小コーナーのワールド座標。
    void Initialize(int width, int height, float cellSize, const VECTOR& origin);

    /// @brief セルの通行可否を設定する。
    void SetBlocked(int cellX, int cellZ, bool isBlocked);

    /// @brief セルが通行可能か。範囲外は通行不可として扱う。
    bool IsWalkable(int cellX, int cellZ) const;

    /// @brief ワールド座標をセル座標へ変換する。
    /// @return 格子の範囲内ならtrue。
    bool WorldToCell(const VECTOR& position, int& cellX, int& cellZ) const;

    /// @brief セル中心のワールド座標を返す。
    VECTOR CellToWorld(int cellX, int cellZ) const;

    /// @brief 開始位置から目標位置までの経路を、方向が変わる点だけに間引いて返す。
    /// @return 経路のウェイポイント列。到達できない場合は空。
    std::vector<VECTOR> FindPath(const VECTOR& start, const VECTOR& goal) const;

private:
    int ToIndex(int cellX, int cellZ) const { return cellZ * width_ + cellX; }
    bool IsInRange(int cellX, int cellZ) const
    {
        return cellX >= 0 && cellZ >= 0 && cellX < width_ && cellZ < height_;
    }

    int width_ = 0;
    int height_ = 0;
    float cellSize_ = 1.0f;
    VECTOR origin_ = VGet(0.0f, 0.0f, 0.0f);
    std::vector<char> isWalkableCells_;

    // A*探索の一時バッファ。FindPathのたびに確保し直さないよう保持する。
    mutable std::vector<float> costFromStart_;
    mutable std::vector<int> parentCell_;
    mutable std::vector<char> isClosed_;
};
