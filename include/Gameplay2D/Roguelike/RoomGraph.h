#pragma once
#include "Random.h"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <queue>
#include <string>
#include <vector>
namespace Gameplay2D::Roguelike {
inline constexpr std::array<std::array<int, 2>, 4> CardinalDirections{
    {{{1, 0}}, {{0, -1}}, {{-1, 0}}, {{0, 1}}}};
enum class RoomRole { Start, Combat, Exit, Reward, Side };
struct RoomNode {
    int id = 0, x = 0, y = 0, rank = 0;
    RoomRole role = RoomRole::Combat;
    std::array<int, 4> neighbors{{-1, -1, -1, -1}};
    std::string tag;
    RoomNode() = default;
    RoomNode(int vId, int vX, int vY, int vRank, RoomRole vRole)
        : id(vId), x(vX), y(vY), rank(vRank), role(vRole) {}
};
struct GraphOptions {
    uint32_t seed = 0;
    int width = 7, height = 7, mainPathSteps = 4;
    bool rewardRoom = true;
    std::vector<int> sideRoomChances{50, 25};
    unsigned retryLimit = 64;
};
struct RoomGraph {
    uint32_t seed = 0;
    int width = 0, height = 0, start = 0, exit = -1, reward = -1;
    unsigned attempts = 0;
    std::vector<RoomNode> rooms;
    std::vector<std::array<int, 2>> edges;
};
inline bool ValidateGraph(const RoomGraph &g) {
    if (g.width < 1 || g.height < 1 || g.width > 256 || g.height > 256 || g.rooms.empty() ||
        g.start < 0 || g.exit < 0 || g.start >= int(g.rooms.size()) ||
        g.exit >= int(g.rooms.size()) || g.rooms[g.start].role != RoomRole::Start ||
        g.rooms[g.exit].role != RoomRole::Exit)
        return false;
    std::vector<int> occupied(size_t(g.width) * g.height, -1);
    size_t edgeCount = 0;
    for (size_t n = 0; n < g.rooms.size(); ++n) {
        const auto &r = g.rooms[n];
        if (r.id != int(n) || r.x < 0 || r.y < 0 || r.x >= g.width || r.y >= g.height)
            return false;
        auto &cell = occupied[size_t(r.y) * g.width + r.x];
        if (cell != -1)
            return false;
        cell = r.id;
        for (int d = 0; d < 4; ++d) {
            const int v = r.neighbors[d];
            if (v == -1)
                continue;
            if (v < 0 || v >= int(g.rooms.size()))
                return false;
            const auto &other = g.rooms[v];
            if (other.x != r.x + CardinalDirections[d][0] ||
                other.y != r.y + CardinalDirections[d][1] || other.neighbors[(d + 2) % 4] != r.id)
                return false;
            edgeCount += r.id < v;
        }
    }
    if (edgeCount != g.edges.size())
        return false;
    std::vector<std::array<int, 2>> edges = g.edges;
    std::sort(edges.begin(), edges.end());
    if (std::adjacent_find(edges.begin(), edges.end()) != edges.end())
        return false;
    for (const auto &e : edges) {
        if (e[0] < 0 || e[1] <= e[0] || e[1] >= int(g.rooms.size()))
            return false;
        const auto &neighbors = g.rooms[e[0]].neighbors;
        if (std::find(neighbors.begin(), neighbors.end(), e[1]) == neighbors.end())
            return false;
    }
    size_t starts = 0, exits = 0, rewards = 0;
    for (const auto &r : g.rooms) {
        starts += r.role == RoomRole::Start;
        exits += r.role == RoomRole::Exit;
        rewards += r.role == RoomRole::Reward;
    }
    if (starts != 1 || exits != 1 || rewards != size_t(g.reward >= 0))
        return false;
    if (g.reward >= 0 &&
        (g.reward >= int(g.rooms.size()) || g.rooms[g.reward].role != RoomRole::Reward))
        return false;
    std::vector<bool> seen(g.rooms.size());
    std::queue<int> q;
    q.push(g.start);
    seen[g.start] = true;
    size_t visited = 0;
    while (!q.empty()) {
        const auto n = q.front();
        q.pop();
        ++visited;
        for (auto v : g.rooms[n].neighbors)
            if (v >= 0 && !seen[v]) {
                seen[v] = true;
                q.push(v);
            }
    }
    return visited == g.rooms.size();
}
inline RoomGraph GenerateRoomGraph(const GraphOptions &o) {
    if (o.width < 1 || o.height < 1 || o.width > 256 || o.height > 256 || o.mainPathSteps < 1 ||
        int64_t(o.mainPathSteps) + 1 + int(o.rewardRoom) > o.width * o.height || o.retryLimit < 1 ||
        o.retryLimit > 4096 || o.sideRoomChances.size() > size_t(o.width * o.height) ||
        size_t(o.mainPathSteps) + o.sideRoomChances.size() + 2 > 4096)
        throw std::invalid_argument("Invalid room graph limits");
    if (o.rewardRoom && o.mainPathSteps < 2)
        throw std::invalid_argument("Reward branch needs an interior path room");
    for (int p : o.sideRoomChances)
        if (p < 0 || p > 100)
            throw std::invalid_argument("Invalid branch probability");
    using Cell = std::array<int, 2>;
    const int count = o.width * o.height;
    for (unsigned attempt = 0; attempt < o.retryLimit; ++attempt) {
        RandomStream random(attempt ? MixSeed(o.seed + attempt * 0x9e3779b9u) : o.seed);
        std::vector<int> rank(count);
        auto index = [&](Cell p) { return p[1] * o.width + p[0]; };
        auto inside = [&](Cell p) {
            return p[0] >= 0 && p[1] >= 0 && p[0] < o.width && p[1] < o.height;
        };
        std::vector<Cell> path{{o.width / 2, o.height / 2}};
        rank[index(path[0])] = 1;
        unsigned work = 0;
        const unsigned limit = std::min(uint64_t(1000000), uint64_t(count) * uint64_t(count) * 8u);
        while (path.size() < size_t(o.mainPathSteps + 1) && ++work <= limit) {
            std::vector<Cell> free;
            for (auto d : CardinalDirections) {
                Cell p{path.back()[0] + d[0], path.back()[1] + d[1]};
                if (inside(p) && rank[index(p)] == 0)
                    free.push_back(p);
            }
            if (free.empty()) {
                if (path.size() == 1)
                    break;
                rank[index(path.back())] = 0;
                path.pop_back();
            } else {
                auto p = free[random.Bounded(uint32_t(free.size()))];
                path.push_back(p);
                rank[index(p)] = int(path.size());
            }
        }
        if (path.size() != size_t(o.mainPathSteps + 1))
            continue;
        struct Branch {
            Cell cell;
            int rank;
        };
        std::vector<Branch> candidates;
        for (size_t n = 1; n + 1 < path.size(); ++n)
            for (auto d : CardinalDirections) {
                Cell p{path[n][0] + d[0], path[n][1] + d[1]};
                if (inside(p) && rank[index(p)] == 0 &&
                    std::none_of(candidates.begin(), candidates.end(),
                                 [&](const auto &b) { return b.cell == p; }))
                    candidates.push_back({p, int(n) + 1});
            }
        if (o.rewardRoom && candidates.empty())
            continue;
        RoomGraph g;
        g.seed = o.seed;
        g.width = o.width;
        g.height = o.height;
        g.attempts = attempt + 1;
        g.exit = o.mainPathSteps;
        for (size_t n = 0; n < path.size(); ++n)
            g.rooms.push_back({int(n), path[n][0], path[n][1], int(n) + 1,
                               n == 0                 ? RoomRole::Start
                               : n == path.size() - 1 ? RoomRole::Exit
                                                      : RoomRole::Combat});
        auto add = [&](RoomRole role) {
            const auto n = random.Bounded(uint32_t(candidates.size()));
            auto b = candidates[n];
            candidates.erase(candidates.begin() + n);
            const int id = int(g.rooms.size());
            g.rooms.push_back({id, b.cell[0], b.cell[1], b.rank, role});
            if (role == RoomRole::Reward)
                g.reward = id;
        };
        if (o.rewardRoom)
            add(RoomRole::Reward);
        for (int chance : o.sideRoomChances) {
            if (candidates.empty())
                break;
            if (int(random.Bounded(100)) < chance)
                add(RoomRole::Side);
        }
        for (auto &r : g.rooms)
            for (int d = 0; d < 4; ++d)
                for (const auto &other : g.rooms)
                    if (other.x == r.x + CardinalDirections[d][0] &&
                        other.y == r.y + CardinalDirections[d][1] &&
                        std::abs(other.rank - r.rank) <= 1) {
                        r.neighbors[d] = other.id;
                        if (r.id < other.id)
                            g.edges.push_back({r.id, other.id});
                    }
        if (ValidateGraph(g))
            return g;
    }
    throw std::runtime_error("Room graph retry limit reached");
}
} // namespace Gameplay2D::Roguelike
