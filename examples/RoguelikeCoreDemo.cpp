#include "Gameplay2D/Roguelike.h"
#include <iostream>
using namespace Gameplay2D::Roguelike;
int main() {
    GraphOptions config;
    config.seed = 42;
    config.width = 9;
    config.height = 7;
    config.mainPathSteps = 5;
    const auto map = GenerateRoomGraph(config);
    std::cout << "rooms=" << map.rooms.size() << " exit=" << map.exit << '\n';
    EncounterOptions encounter;
    encounter.seed = MixSeed(config.seed ^ uint32_t(map.exit));
    encounter.enemies = {{"scout", 1, 1, 4}, {"guard", 3, 2, 1}};
    const auto plan = PlanEncounter(encounter);
    PreparationQueue<std::string> preparation;
    for (const auto &spawn : plan.waves.front().spawns)
        preparation.Submit(preparation.Generation(), spawn.key);
    while (preparation.Pending())
        preparation.Pump(
            1, [](const auto &key) { std::cout << "prepare prototype: " << key << '\n'; });
    ProgressionRules progression;
    progression.lastStage = 8;
    progression.choiceStages = {2, 4, 6};
    progression.choicePool = {10, 20, 30, 40};
    const auto transition = PlanStageTransition(progression, 1, config.seed, {}, true);
    std::cout << "next=" << transition.to << " offers=";
    for (auto id : transition.offers)
        std::cout << id << ' ';
    std::cout << '\n';
}
