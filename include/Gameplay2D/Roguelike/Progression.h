#pragma once
#include "Random.h"
#include <algorithm>
#include <vector>
namespace Gameplay2D::Roguelike {
enum class TransitionKind { Blocked, Advance, Choose, Finished };
struct ProgressionRules {
    int lastStage = 1, choiceLimit = 5, offerCount = 3;
    std::vector<int> choiceStages, choicePool;
};
struct StageTransition {
    TransitionKind kind = TransitionKind::Blocked;
    int from = 0, to = 0;
    uint32_t nextSeed = 0;
    std::vector<int> offers;
};
inline StageTransition PlanStageTransition(const ProgressionRules &rules, int stage, uint32_t seed,
                                           const std::vector<int> &owned, bool exitUnlocked) {
    if (rules.lastStage < 1 || stage < 1 || stage > rules.lastStage || rules.choiceLimit < 0 ||
        rules.offerCount < 1)
        throw std::invalid_argument("Invalid progression rules");
    StageTransition result;
    result.from = stage;
    result.to = stage;
    result.nextSeed = seed;
    if (!exitUnlocked)
        return result;
    if (stage == rules.lastStage) {
        result.kind = TransitionKind::Finished;
        return result;
    }
    result.to = stage + 1;
    result.nextSeed = NextStageSeed(seed);
    result.kind = TransitionKind::Advance;
    auto uniqueOwned = owned;
    std::sort(uniqueOwned.begin(), uniqueOwned.end());
    uniqueOwned.erase(std::unique(uniqueOwned.begin(), uniqueOwned.end()), uniqueOwned.end());
    if (uniqueOwned.size() >= size_t(rules.choiceLimit) ||
        std::find(rules.choiceStages.begin(), rules.choiceStages.end(), result.to) ==
            rules.choiceStages.end())
        return result;
    auto pool = rules.choicePool;
    std::sort(pool.begin(), pool.end());
    pool.erase(std::unique(pool.begin(), pool.end()), pool.end());
    pool.erase(std::remove_if(pool.begin(), pool.end(),
                              [&](int id) {
                                  return std::find(owned.begin(), owned.end(), id) != owned.end();
                              }),
               pool.end());
    RandomStream random(MixSeed(seed ^ uint32_t(result.to) ^ 0x74616c65u));
    while (!pool.empty() && result.offers.size() < size_t(rules.offerCount)) {
        const auto n = random.Bounded(uint32_t(pool.size()));
        result.offers.push_back(pool[n]);
        pool.erase(pool.begin() + n);
    }
    if (!result.offers.empty())
        result.kind = TransitionKind::Choose;
    return result;
}
inline bool IsOffered(const StageTransition &transition, int choice) {
    return transition.kind == TransitionKind::Choose &&
           std::find(transition.offers.begin(), transition.offers.end(), choice) !=
               transition.offers.end();
}
} // namespace Gameplay2D::Roguelike
