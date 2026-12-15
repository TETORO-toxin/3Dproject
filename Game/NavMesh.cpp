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
// 1mセルで最も急な東通路スロープでも隣セル差は約0.34m。
// これより大きい段差を崖にし、スロープ側面や台の側面から
// 経路が入り込まないようにする。
constexpr float kMaxStepHeight = 0.36f;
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

void NavMesh::ErodeCliffEdges()
{
    std::vector<char> eroded = isWalkableCells_;
    constexpr int kDirections[4][2] = {{1, 0}, {-1, 0}, {0, 1}, {0, -1}};
    for (int cellZ = 0; cellZ < height_; ++cellZ) {
        for (int cellX = 0; cellX < width_; ++cellX) {
            if (!IsWalkable(cellX, cellZ)) {
                continue;
            }
            const float height = CellHeight(cellX, cellZ);
            if (height <= 0.35f) {
                continue;
            }
            for (const auto& direction : kDirections) {
                const int nextX = cellX + direction[0];
                const int nextZ = cellZ + direction[1];
                if (!IsInRange(nextX, nextZ) ||
                    CellHeight(nextX, nextZ) < height - kMaxStepHeight) {
                    eroded[ToIndex(cellX, cellZ)] = 0;
                    break;
                }
            }
        }
    }
    isWalkableCells_ = eroded;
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
                 !IsWalkable(currentX, currentZ + direction[1]) ||
                 std::abs(CellHeight(currentX + direction[0], currentZ) -
                          currentHeight) > kMaxStepHeight ||
                 std::abs(CellHeight(currentX, currentZ + direction[1]) -
                          currentHeight) > kMaxStepHeight)) {
                continue;
            }
            const float heightDifference =
                std::abs(CellHeight(nextX, nextZ) - currentHeight);
            if (heightDifference > kMaxStepHeight) {
                continue; // 崖。スロープ経由の経路を探す。
            }
            const int next = ToIndex(nextX, nextZ);
            // 崖際とスロープ側面の端のセルは避け、入口の中央を通る
            // 経路を選ぶ。端のセルは衝突半径の分だけ中心へ届かず、
            // 入口の角で押し戻され続ける原因になる。
            float edgePenalty = 0.0f;
            const float nextHeight = CellHeight(nextX, nextZ);
            constexpr int kSideDirections[4][2] = {
                {1, 0}, {-1, 0}, {0, 1}, {0, -1}};
            for (const auto& side : kSideDirections) {
                const int sideX = nextX + side[0];
                const int sideZ = nextZ + side[1];
                if (!IsWalkable(sideX, sideZ) ||
                    std::abs(CellHeight(sideX, sideZ) - nextHeight) >
                        kMaxStepHeight) {
                    edgePenalty = std::max(edgePenalty, 0.35f);
                } else if (nextHeight > 0.18f &&
                           CellHeight(sideX, sideZ) < 0.05f &&
                           nextHeight - CellHeight(sideX, sideZ) > 0.18f) {
                    // スロープ側面の端。外側は地面だが高さが跳ぶ。
                    edgePenalty = std::max(edgePenalty, 0.45f);
                }
            }
            const float stepCost =
                ((direction[0] != 0 && direction[1] != 0) ? 1.4142f : 1.0f) +
                heightDifference * 0.5f + edgePenalty;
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

    // 経路点を間引くと、スロープ入口の角を切って側面へ突っ込む。
    // セル中心をすべて返し、実際に歩ける高さの連続した経路を辿らせる。
    std::vector<VECTOR> waypoints;
    waypoints.reserve(orderedCells.size());
    for (const int cell : orderedCells) {
        waypoints.push_back(CellToWorld(cell % width_, cell / width_));
    }
    if (targetIndex == goalIndex && !waypoints.empty()) {
        // 目標が目標セル内にある場合だけ、セル中心ではなく実際の位置へ
        // 向かわせる。寄せたセルから目標へ直進して崖を切らないため。
        const VECTOR goalCellCenter = CellToWorld(goalX, goalZ);
        int originalGoalX = 0;
        int originalGoalZ = 0;
        const bool isOriginalGoalCell =
            WorldToCell(goal, originalGoalX, originalGoalZ) &&
            originalGoalX == goalX && originalGoalZ == goalZ;
        const float offsetX = goal.x - goalCellCenter.x;
        const float offsetZ = goal.z - goalCellCenter.z;
        bool isExactGoalWalkable = isOriginalGoalCell &&
            offsetX * offsetX + offsetZ * offsetZ <=
                cellSize_ * cellSize_ * 0.5625f &&
            std::abs(goal.y - goalCellCenter.y) <= kMaxStepHeight;
        if (isExactGoalWalkable && waypoints.size() >= 2) {
            // 最後の直線が塞がれたセルの角を切らないか確認する。
            const VECTOR previous = waypoints[waypoints.size() - 2];
            for (int i = 1; i < 8; ++i) {
                const float ratio = static_cast<float>(i) / 8.0f;
                const VECTOR sample = VGet(
                    previous.x + (goal.x - previous.x) * ratio, goal.y,
                    previous.z + (goal.z - previous.z) * ratio);
                int sampleX = 0;
                int sampleZ = 0;
                if (!WorldToCell(sample, sampleX, sampleZ) ||
                    !IsWalkable(sampleX, sampleZ) ||
                    std::abs(CellHeight(sampleX, sampleZ) -
                             goalCellCenter.y) > kMaxStepHeight) {
                    isExactGoalWalkable = false;
                    break;
                }
            }
        }
        if (isExactGoalWalkable) {
            waypoints.back() = VGet(goal.x, goalCellCenter.y, goal.z);
        }
    }
    return waypoints;
}
