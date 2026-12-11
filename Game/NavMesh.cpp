/// @file NavMesh.cpp
/// @brief 格子マップとA*経路探索の実装。

#include "NavMesh.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <utility>

void NavMesh::Initialize(int width, int height, float cellSize, const VECTOR& origin)
{
    width_ = width;
    height_ = height;
    cellSize_ = cellSize;
    origin_ = origin;
    isWalkableCells_.assign(static_cast<size_t>(width_ * height_), 1);
}

void NavMesh::SetBlocked(int cellX, int cellZ, bool isBlocked)
{
    if (IsInRange(cellX, cellZ)) {
        isWalkableCells_[ToIndex(cellX, cellZ)] = isBlocked ? 0 : 1;
    }
}

bool NavMesh::IsWalkable(int cellX, int cellZ) const
{
    return IsInRange(cellX, cellZ) && isWalkableCells_[ToIndex(cellX, cellZ)] != 0;
}

bool NavMesh::WorldToCell(const VECTOR& position, int& cellX, int& cellZ) const
{
    const int x = static_cast<int>(std::floor((position.x - origin_.x) / cellSize_));
    const int z = static_cast<int>(std::floor((position.z - origin_.z) / cellSize_));
    if (!IsInRange(x, z)) {
        return false;
    }
    cellX = x;
    cellZ = z;
    return true;
}

VECTOR NavMesh::CellToWorld(int cellX, int cellZ) const
{
    return VGet(origin_.x + (static_cast<float>(cellX) + 0.5f) * cellSize_,
                origin_.y,
                origin_.z + (static_cast<float>(cellZ) + 0.5f) * cellSize_);
}

std::vector<VECTOR> NavMesh::FindPath(const VECTOR& start, const VECTOR& goal) const
{
    int startX = 0;
    int startZ = 0;
    int goalX = 0;
    int goalZ = 0;
    if (!WorldToCell(start, startX, startZ) || !WorldToCell(goal, goalX, goalZ) ||
        !IsWalkable(startX, startZ) || !IsWalkable(goalX, goalZ)) {
        return {};
    }

    const int cellCount = width_ * height_;
    const float kInfinity = std::numeric_limits<float>::infinity();
    costFromStart_.assign(cellCount, kInfinity);
    parentCell_.assign(cellCount, -1);
    isClosed_.assign(cellCount, 0);

    const int startIndex = ToIndex(startX, startZ);
    const int goalIndex = ToIndex(goalX, goalZ);
    costFromStart_[startIndex] = 0.0f;

    // 推定総コストの小さい順に取り出す。線形探索より格子が大きくても安定する。
    using QueueEntry = std::pair<float, int>; // (推定総コスト, セル番号)
    std::priority_queue<QueueEntry, std::vector<QueueEntry>, std::greater<QueueEntry>> openQueue;
    const auto heuristic = [goalX, goalZ](int cellX, int cellZ) {
        return static_cast<float>(std::abs(cellX - goalX) + std::abs(cellZ - goalZ));
    };
    openQueue.emplace(heuristic(startX, startZ), startIndex);

    constexpr int kDirections[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    while (!openQueue.empty()) {
        const int current = openQueue.top().second;
        openQueue.pop();
        if (isClosed_[current] != 0) {
            continue;
        }
        isClosed_[current] = 1;
        if (current == goalIndex) {
            break;
        }

        const int currentX = current % width_;
        const int currentZ = current / width_;
        for (const auto& direction : kDirections) {
            const int nextX = currentX + direction[0];
            const int nextZ = currentZ + direction[1];
            if (!IsWalkable(nextX, nextZ)) {
                continue;
            }
            const int next = ToIndex(nextX, nextZ);
            const float tentativeCost = costFromStart_[current] + 1.0f;
            if (tentativeCost < costFromStart_[next]) {
                costFromStart_[next] = tentativeCost;
                parentCell_[next] = current;
                openQueue.emplace(tentativeCost + heuristic(nextX, nextZ), next);
            }
        }
    }

    if (parentCell_[goalIndex] == -1 && startIndex != goalIndex) {
        return {};
    }

    // ゴールから親を辿り、開始→ゴールの順へ反転する。
    std::vector<int> orderedCells;
    for (int cell = goalIndex; cell != -1; cell = parentCell_[cell]) {
        orderedCells.push_back(cell);
        if (cell == startIndex) {
            break;
        }
    }
    std::reverse(orderedCells.begin(), orderedCells.end());

    // 直進区間の中間点は不要なので、方向が変わる点だけを残す。
    std::vector<VECTOR> waypoints;
    waypoints.reserve(orderedCells.size());
    for (size_t i = 0; i < orderedCells.size(); ++i) {
        const bool isEndpoint = i == 0 || i + 1 == orderedCells.size();
        bool isTurnPoint = false;
        if (!isEndpoint) {
            const int previous = orderedCells[i - 1];
            const int current = orderedCells[i];
            const int next = orderedCells[i + 1];
            isTurnPoint =
                (current % width_ - previous % width_ != next % width_ - current % width_) ||
                (current / width_ - previous / width_ != next / width_ - current / width_);
        }
        if (isEndpoint || isTurnPoint) {
            const int cell = orderedCells[i];
            waypoints.push_back(CellToWorld(cell % width_, cell / width_));
        }
    }
    return waypoints;
}
