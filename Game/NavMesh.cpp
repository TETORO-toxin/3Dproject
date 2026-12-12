/// @file NavMesh.cpp
/// @brief 高さ付き格子マップとA*経路探索の実装。

#include "NavMesh.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>
#include <utility>

namespace {
/// @brief 隣セルへ移れる高さ差の上限（m）。スロープは通り、崖は通れない。
constexpr float kMaxStepHeight = 0.7f;
/// @brief 塞がれた開始・目標セルから探す範囲（セル）。
constexpr int kNearestSearchRadius = 8;
} // namespace

void NavMesh::Initialize(int width, int height, float cellSize,
                         const VECTOR& origin)
{
    width_ = width;
    height_ = height;
    cellSize_ = cellSize;
    origin_ = origin;
    isWalkableCells_.assign(static_cast<size_t>(width_ * height_), 1);
    groundHeights_.assign(static_cast<size_t>(width_ * height_), 0.0f);
}

void NavMesh::SetBlocked(int cellX, int cellZ, bool isBlocked)
{
    if (IsInRange(cellX, cellZ)) {
        isWalkableCells_[ToIndex(cellX, cellZ)] = isBlocked ? 0 : 1;
    }
}

void NavMesh::SetGroundHeight(int cellX, int cellZ, float groundHeight)
{
    if (IsInRange(cellX, cellZ)) {
        groundHeights_[ToIndex(cellX, cellZ)] = groundHeight;
    }
}

bool NavMesh::IsWalkable(int cellX, int cellZ) const
{
    return IsInRange(cellX, cellZ) &&
           isWalkableCells_[ToIndex(cellX, cellZ)] != 0;
}

float NavMesh::CellHeight(int cellX, int cellZ) const
{
    return IsInRange(cellX, cellZ) ? groundHeights_[ToIndex(cellX, cellZ)]
                                   : 0.0f;
}

bool NavMesh::WorldToCell(const VECTOR& position, int& cellX, int& cellZ) const
{
    const int x =
        static_cast<int>(std::floor((position.x - origin_.x) / cellSize_));
    const int z =
        static_cast<int>(std::floor((position.z - origin_.z) / cellSize_));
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
                CellHeight(cellX, cellZ),
                origin_.z + (static_cast<float>(cellZ) + 0.5f) * cellSize_);
}

bool NavMesh::FindNearestWalkable(const VECTOR& position, int& cellX,
                                  int& cellZ) const
{
    int centerX = 0;
    int centerZ = 0;
    if (!WorldToCell(position, centerX, centerZ)) {
        // 格子の外なら端へ寄せてから探す。
        centerX = std::clamp(
            static_cast<int>(std::floor((position.x - origin_.x) / cellSize_)),
            0, std::max(width_ - 1, 0));
        centerZ = std::clamp(
            static_cast<int>(std::floor((position.z - origin_.z) / cellSize_)),
            0, std::max(height_ - 1, 0));
    }
    float bestScore = std::numeric_limits<float>::infinity();
    bool found = false;
    for (int offsetZ = -kNearestSearchRadius; offsetZ <= kNearestSearchRadius;
         ++offsetZ) {
        for (int offsetX = -kNearestSearchRadius;
             offsetX <= kNearestSearchRadius; ++offsetX) {
            const int x = centerX + offsetX;
            const int z = centerZ + offsetZ;
            if (!IsWalkable(x, z)) {
                continue;
            }
            const VECTOR center = CellToWorld(x, z);
            const float dx = center.x - position.x;
            const float dz = center.z - position.z;
            // 高さの違うセル（台の上など）へ寄せすぎないよう重みを付ける。
            const float score = dx * dx + dz * dz +
                                std::abs(center.y - position.y) * 4.0f;
            if (score < bestScore) {
                bestScore = score;
                cellX = x;
                cellZ = z;
                found = true;
            }
        }
    }
    return found;
}

std::vector<VECTOR> NavMesh::FindPath(const VECTOR& start,
                                      const VECTOR& goal) const
{
    int startX = 0;
    int startZ = 0;
    int goalX = 0;
    int goalZ = 0;
    if (!FindNearestWalkable(start, startX, startZ) ||
        !FindNearestWalkable(goal, goalX, goalZ)) {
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

    using QueueEntry = std::pair<float, int>;
    std::priority_queue<QueueEntry, std::vector<QueueEntry>,
                        std::greater<QueueEntry>>
        openQueue;
    const auto heuristic = [goalX, goalZ](int cellX, int cellZ) {
        const float dx = static_cast<float>(std::abs(cellX - goalX));
        const float dz = static_cast<float>(std::abs(cellZ - goalZ));
        return std::max(dx, dz) + 0.4142f * std::min(dx, dz);
    };
    openQueue.emplace(heuristic(startX, startZ), startIndex);

    // 斜め移動も許すが、角を挟む2セルが塞がれていたら角抜けさせない。
    constexpr int kDirections[8][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1},
                                        {1, 1}, {1, -1}, {-1, 1}, {-1, -1}};
    int bestIndex = startIndex;
    float bestHeuristic = heuristic(startX, startZ);
    while (!openQueue.empty()) {
        const int current = openQueue.top().second;
        openQueue.pop();
        if (isClosed_[current] != 0) {
            continue;
        }
        isClosed_[current] = 1;
        const int currentX = current % width_;
        const int currentZ = current / width_;
        const float currentHeuristic = heuristic(currentX, currentZ);
        if (currentHeuristic < bestHeuristic) {
            bestHeuristic = currentHeuristic;
            bestIndex = current;
        }
        if (current == goalIndex) {
            break;
        }
        const float currentHeight = CellHeight(currentX, currentZ);
        for (const auto& direction : kDirections) {
            const int nextX = currentX + direction[0];
            const int nextZ = currentZ + direction[1];
            if (!IsWalkable(nextX, nextZ)) {
                continue;
            }
            if (direction[0] != 0 && direction[1] != 0 &&
                (!IsWalkable(currentX + direction[0], currentZ) ||
                 !IsWalkable(currentX, currentZ + direction[1]))) {
                continue;
            }
            const float heightDifference =
                std::abs(CellHeight(nextX, nextZ) - currentHeight);
            if (heightDifference > kMaxStepHeight) {
                continue; // 崖。スロープ経由の経路を探す。
            }
            const int next = ToIndex(nextX, nextZ);
            const float stepCost =
                ((direction[0] != 0 && direction[1] != 0) ? 1.4142f : 1.0f) +
                heightDifference * 0.5f;
            const float tentativeCost = costFromStart_[current] + stepCost;
            if (tentativeCost < costFromStart_[next]) {
                costFromStart_[next] = tentativeCost;
                parentCell_[next] = current;
                openQueue.emplace(tentativeCost + heuristic(nextX, nextZ),
                                  next);
            }
        }
    }

    // 届かない場合は最も近づけたセルまでを経路にして、敵を止めない。
    const int targetIndex =
        (isClosed_[goalIndex] != 0) ? goalIndex : bestIndex;
    if (targetIndex == startIndex) {
        return {};
    }

    std::vector<int> orderedCells;
    for (int cell = targetIndex; cell != -1; cell = parentCell_[cell]) {
        orderedCells.push_back(cell);
        if (cell == startIndex) {
            break;
        }
    }
    if (orderedCells.empty() || orderedCells.back() != startIndex) {
        return {};
    }
    std::reverse(orderedCells.begin(), orderedCells.end());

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
                (current % width_ - previous % width_ !=
                 next % width_ - current % width_) ||
                (current / width_ - previous / width_ !=
                 next / width_ - current / width_);
        }
        if (isEndpoint || isTurnPoint) {
            const int cell = orderedCells[i];
            waypoints.push_back(CellToWorld(cell % width_, cell / width_));
        }
    }
    if (targetIndex == goalIndex && !waypoints.empty()) {
        // 最後はセル中心ではなく実際の目標位置へ向かわせる。
        waypoints.back() = VGet(goal.x, CellHeight(goalX, goalZ), goal.z);
    }
    return waypoints;
}
