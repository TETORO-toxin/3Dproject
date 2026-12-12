/// @file NavMesh.h
/// @brief 敵の経路探索に使う、高さ付き格子状の通行可否マップ。

#pragma once

#include <vector>

#include "DxLib.h"

/// @brief XZ平面の格子で通行可否と地面高さを保持し、A*で経路を求める。
/// @details 隣り合うセルの高さ差が大きい場所は崖として通れないため、
///          高台へはスロープを通る経路が選ばれる。開始・目標セルが
///          塞がっている場合は近くの通行可能セルへ寄せ、目標へ届かない
///          場合も最も近づける地点までの経路を返して敵が止まらないようにする。
///          探索用の一時バッファを保持して再利用するため、経路探索のたびに
///          格子全体分のメモリ確保を行わない。単一スレッド前提。
class NavMesh {
public:
    /// @brief 格子を初期化し、全セルを通行可能・高さ0にする。
    void Initialize(int width, int height, float cellSize, const VECTOR& origin);

    /// @brief セルの通行可否を設定する。
    void SetBlocked(int cellX, int cellZ, bool isBlocked);

    /// @brief セルの地面高さを設定する。段差判定とウェイポイントの高さに使う。
    void SetGroundHeight(int cellX, int cellZ, float groundHeight);

    /// @brief 崖やスロープ側面に接する高い側のセルを通行不可にする。
    /// @details 敵の半径分だけ側面から離れた経路にし、経路点へ向かう途中で
    ///          側面衝突に押し戻されて詰まることを防ぐ。
    void ErodeCliffEdges();

    /// @brief セルが通行可能か。範囲外は通行不可として扱う。
    bool IsWalkable(int cellX, int cellZ) const;

    /// @brief ワールド座標をセル座標へ変換する。
    bool WorldToCell(const VECTOR& position, int& cellX, int& cellZ) const;

    /// @brief セル中心のワールド座標（地面高さ付き）を返す。
    VECTOR CellToWorld(int cellX, int cellZ) const;

    /// @brief 開始位置から目標位置までの経路を返す。
    /// @return セル中心を順に辿るウェイポイント列。
    ///         目標へ届かない場合は最も近づける地点までの経路。
    ///         開始位置の近くに通行可能セルが無い場合だけ空。
    std::vector<VECTOR> FindPath(const VECTOR& start, const VECTOR& goal) const;

private:
    int ToIndex(int cellX, int cellZ) const { return cellZ * width_ + cellX; }
    bool IsInRange(int cellX, int cellZ) const
    {
        return cellX >= 0 && cellZ >= 0 && cellX < width_ && cellZ < height_;
    }
    float CellHeight(int cellX, int cellZ) const;
    bool FindNearestWalkable(const VECTOR& position, int& cellX,
                             int& cellZ) const;

    int width_ = 0;
    int height_ = 0;
    float cellSize_ = 1.0f;
    VECTOR origin_ = VGet(0.0f, 0.0f, 0.0f);
    std::vector<char> isWalkableCells_;
    std::vector<float> groundHeights_;

    mutable std::vector<float> costFromStart_;
    mutable std::vector<int> parentCell_;
    mutable std::vector<char> isClosed_;
};
