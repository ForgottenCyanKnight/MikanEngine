#pragma once
#include "Random.h"
#include <algorithm>
#include <limits>
#include <string>
#include <vector>
namespace Gameplay2D::Roguelike {
struct EnemyChoice {
    std::string key;
    int cost = 1, slots = 1, weight = 1;
};
struct Spawn {
    std::string key;
    int cost = 1, slots = 1;
    uint32_t variation = 0;
};
struct Wave {
    bool authored = false;
    int cost = 0, slots = 0;
    std::vector<Spawn> spawns;
};
struct Encounter {
    uint32_t seed = 0;
    int budget = 0;
    std::vector<Wave> waves;
};
struct EncounterOptions {
    uint32_t seed = 0;
    // Budget applies to generated waves. An optional authored initial wave is additional.
    int budgetMin = 8, budgetMaxExclusive = 16, waveSlots = 12, maxAlive = 12, initialCount = 0;
    bool softBudget = false, softWaveSlots = false;
    size_t maxTotalSpawns = 100000;
    Reduction reduction = Reduction::Unbiased;
    std::vector<EnemyChoice> enemies;
};
inline Encounter PlanEncounter(const EncounterOptions &o) {
    if (o.enemies.empty() || o.budgetMin < 0 || o.budgetMaxExclusive <= o.budgetMin ||
        o.waveSlots < 1 || o.maxAlive < 1 || o.maxAlive > 4096 || o.initialCount < 0 ||
        o.initialCount > o.maxAlive || o.maxTotalSpawns < 1)
        throw std::invalid_argument("Invalid encounter limits");
    uint64_t weight = 0;
    for (const auto &e : o.enemies) {
        if (e.key.empty() || e.cost < 1 || e.slots < 1 || e.weight < 1)
            throw std::invalid_argument("Invalid enemy pool");
        weight += uint32_t(e.weight);
        if (weight > UINT32_MAX)
            throw std::invalid_argument("Enemy weights overflow");
        if (!o.softWaveSlots && e.slots > o.waveSlots)
            throw std::invalid_argument("Enemy exceeds hard wave capacity");
    }
    RandomStream random(o.seed, o.reduction);
    Encounter result;
    result.seed = o.seed;
    result.budget = o.budgetMin + int(random.Bounded(uint32_t(o.budgetMaxExclusive - o.budgetMin)));
    size_t total = 0;
    auto emit = [&](Wave &w, int remaining, bool initial) {
        uint32_t sum = 0;
        for (const auto &e : o.enemies)
            if ((initial || o.softBudget || e.cost <= remaining) &&
                (o.softWaveSlots || e.slots <= o.waveSlots - w.slots))
                sum += uint32_t(e.weight);
        if (!sum)
            return false;
        auto ticket = random.Bounded(sum);
        for (const auto &e : o.enemies) {
            if (!(initial || o.softBudget || e.cost <= remaining) ||
                (!o.softWaveSlots && e.slots > o.waveSlots - w.slots))
                continue;
            if (ticket >= uint32_t(e.weight)) {
                ticket -= uint32_t(e.weight);
                continue;
            }
            if (++total > o.maxTotalSpawns)
                throw std::length_error("Encounter spawn limit reached");
            if (e.cost > INT32_MAX - w.cost || e.slots > INT32_MAX - w.slots)
                throw std::overflow_error("Wave totals overflow");
            w.spawns.push_back({e.key, e.cost, e.slots, random.Next()});
            w.cost += e.cost;
            w.slots += e.slots;
            return true;
        }
        return false;
    };
    if (o.initialCount) {
        Wave w;
        w.authored = true;
        for (int n = 0; n < o.initialCount; ++n)
            if (!emit(w, 0, true))
                throw std::invalid_argument("Initial wave exceeds hard capacity");
        result.waves.push_back(std::move(w));
    }
    int remaining = result.budget;
    while (remaining > 0) {
        Wave w;
        do {
            const auto before = w.cost;
            if (!emit(w, remaining, false))
                break;
            remaining -= w.cost - before;
        } while (remaining > 0 && w.slots < o.waveSlots && int(w.spawns.size()) < o.maxAlive);
        if (w.spawns.empty())
            break;
        result.waves.push_back(std::move(w));
    }
    return result;
}
// Keeps room-completion and boss requirements explicit. A pending spawn is not a kill.
struct EncounterProgress {
    bool entered = false;
    size_t released = 0, pending = 0, alive = 0;
    bool bossRequired = false, bossSpawned = false, bossDefeated = false;
};
inline bool CanCompleteEncounter(const EncounterProgress &p) {
    return p.entered && p.pending == 0 && p.alive == 0 &&
           (!p.bossRequired || (p.bossSpawned && p.bossDefeated));
}
enum class WaveAction { Wait, Start, Next, Complete };
struct WaveStep {
    WaveAction action = WaveAction::Wait;
    int index = -1;
};
inline WaveStep PlanWaveStep(int current, int waveCount, const EncounterProgress &progress) {
    if (waveCount < 0 || current < -1 || (current >= waveCount && current != -1))
        throw std::invalid_argument("Invalid wave cursor");
    if (!progress.entered)
        return {};
    if (current < 0) {
        if (waveCount > 0)
            return {WaveAction::Start, 0};
        return CanCompleteEncounter(progress) ? WaveStep{WaveAction::Complete, -1} : WaveStep{};
    }
    // Boss requirements gate the room exit, not an earlier reinforcement wave.
    if (progress.pending || progress.alive)
        return {};
    if (current + 1 < waveCount)
        return {WaveAction::Next, current + 1};
    return CanCompleteEncounter(progress) ? WaveStep{WaveAction::Complete, current} : WaveStep{};
}

} // namespace Gameplay2D::Roguelike
