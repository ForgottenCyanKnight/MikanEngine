#include "Gameplay2D/Roguelike.h"
#include <iostream>
#include <set>
#include <stdexcept>
using namespace Gameplay2D::Roguelike;
void require(bool ok) {
    if (!ok)
        throw std::runtime_error("Roguelike contract failed");
}
template <class F> void rejects(F f) {
    bool bad = false;
    try {
        f();
    } catch (const std::exception &) {
        bad = true;
    }
    require(bad);
}
int main() {
    // Rectangular and non-default grids, reproducibility, connectivity and bounded failure.
    for (auto dims : {std::array<int, 2>{5, 5}, {9, 6}, {3, 4}})
        for (uint32_t seed = 0; seed < 128; ++seed) {
            GraphOptions o;
            o.width = dims[0];
            o.height = dims[1];
            o.mainPathSteps = 3;
            o.seed = seed;
            o.sideRoomChances = {100, 100, 100};
            auto a = GenerateRoomGraph(o), b = GenerateRoomGraph(o);
            require(ValidateGraph(a) && a.rooms.size() == b.rooms.size() && a.edges == b.edges);
            for (size_t n = 0; n < a.rooms.size(); ++n)
                require(a.rooms[n].x == b.rooms[n].x && a.rooms[n].y == b.rooms[n].y);
            auto bad = a;
            bad.rooms[1].x = bad.rooms[0].x;
            bad.rooms[1].y = bad.rooms[0].y;
            require(!ValidateGraph(bad));
        }
    GraphOptions invalid;
    invalid.width = 1;
    invalid.height = 1;
    rejects([&] { GenerateRoomGraph(invalid); });
    invalid.width = invalid.height = 5;
    invalid.mainPathSteps = INT32_MAX;
    rejects([&] { GenerateRoomGraph(invalid); });
    GraphOptions small;
    small.width = 2;
    small.height = 1;
    small.mainPathSteps = 1;
    small.rewardRoom = false;
    small.sideRoomChances.clear();
    require(GenerateRoomGraph(small).rooms.size() == 2);
    EncounterOptions e;
    e.seed = 719;
    e.budgetMin = 37;
    e.budgetMaxExclusive = 38;
    e.waveSlots = 5;
    e.maxAlive = 3;
    e.enemies = {{"scout", 2, 1, 3}, {"guard", 5, 3, 1}};
    auto plan = PlanEncounter(e);
    int spent = 0;
    for (const auto &w : plan.waves) {
        require(w.slots <= 5 && w.spawns.size() <= 3);
        spent += w.cost;
    }
    require(spent <= 37 && 37 - spent < 2);
    e.softBudget = e.softWaveSlots = true;
    plan = PlanEncounter(e);
    spent = 0;
    for (const auto &w : plan.waves)
        spent += w.cost;
    require(spent >= 37);
    e.enemies[0].weight = 0;
    rejects([&] { PlanEncounter(e); });
    e.enemies[0].weight = 3;
    e.maxTotalSpawns = 1;
    rejects([&] { PlanEncounter(e); });
    require(!CanCompleteEncounter({true, 0, 0, 0, true, false, false}));
    require(!CanCompleteEncounter({true, 1, 1, 0, false, false, false}));
    require(CanCompleteEncounter({true, 1, 0, 0, true, true, true}));
    require(PlanWaveStep(-1, 2, {true}).action == WaveAction::Start);
    require(PlanWaveStep(0, 2, {true, 0, 1, 0}).action == WaveAction::Wait);
    require(PlanWaveStep(0, 2, {true, 3, 0, 0}).action == WaveAction::Next);
    require(PlanWaveStep(0, 2, {true, 3, 0, 0, true, false, false}).action == WaveAction::Next);
    require(PlanWaveStep(1, 2, {true, 3, 0, 0, true, true, false}).action == WaveAction::Wait);
    require(PlanWaveStep(1, 2, {true, 3, 0, 0, true, true, true}).action == WaveAction::Complete);
    ProgressionRules rules;
    rules.lastStage = 4;
    rules.choiceStages = {2};
    rules.choicePool = {0, 1, 1, 2, 3, 4};
    auto t = PlanStageTransition(rules, 1, 73, {1}, true);
    require(t.kind == TransitionKind::Choose && t.offers.size() == 3 &&
            std::set<int>(t.offers.begin(), t.offers.end()).size() == 3 && !IsOffered(t, 1));
    require(PlanStageTransition(rules, 1, 73, {}, false).kind == TransitionKind::Blocked);
    require(PlanStageTransition(rules, 4, 73, {}, true).kind == TransitionKind::Finished);
    rules.choicePool = {1};
    require(PlanStageTransition(rules, 1, 73, {1}, true).kind == TransitionKind::Advance);
    require(!WantsResidency({13, 0, 14, 1}, {0, 0, 10, 10}, false));
    require(WantsResidency({13, 0, 14, 1}, {0, 0, 10, 10}, true));
    rejects([&] { WantsResidency({}, {}, false, 5, 2); });
    PreparationQueue<int> queue;
    auto old = queue.Generation();
    queue.Submit(old, 1);
    queue.Submit(old, 2);
    int total = 0;
    require(queue.Pump(1, [&](int n) { total += n; }) == 1 && total == 1 && queue.Pending() == 1);
    queue.Reset();
    require(!queue.Submit(old, 99));
    queue.Submit(queue.Generation(), 3);
    queue.Submit(queue.Generation(), 4);
    queue.Pump(8, [&](int n) {
        total += n;
        queue.Reset();
        queue.Submit(queue.Generation(), 9);
    });
    require(total == 4 && queue.Pending() == 1);
    queue.Pump(8, [&](int n) { total += n; });
    require(total == 13);
    queue.Submit(queue.Generation(), 1);
    require(queue.Pump(9, [&](int) { queue.Submit(queue.Generation(), 7); }) == 1);
    require(queue.Pending() == 1); // newly submitted work waits until next frame
    rejects([&] { queue.Pump(1, [&](int) { queue.Pump(1, [](int) {}); }); });
    queue.Submit(queue.Generation(), 2);
    require(queue.Pump(1, [](int) {}) == 1); // exception did not leave pump locked
    std::cout << "Roguelike contracts passed: graphs, budgets, progression, boss gate, residency, "
                 "preparation cancellation\n";
}
