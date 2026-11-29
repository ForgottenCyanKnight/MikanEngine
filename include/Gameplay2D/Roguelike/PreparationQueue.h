#pragma once
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <stdexcept>
#include <utility>
namespace Gameplay2D::Roguelike {
// Main-thread preparation only. Jobs submitted while pumping run in a later pump.
// The host owns ECS handles, telegraph timing and activation/collision validation.
template <class Request> class PreparationQueue {
    struct Job {
        uint64_t generation;
        Request request;
    };
    std::deque<Job> jobs;
    uint64_t generation = 1;
    bool pumping = false;

  public:
    uint64_t Generation() const { return generation; }
    void Reset() {
        if (generation == std::numeric_limits<uint64_t>::max())
            throw std::overflow_error("Preparation generation exhausted");
        ++generation;
        jobs.clear();
    }
    bool Submit(uint64_t token, Request request) {
        if (token != generation)
            return false;
        jobs.push_back({token, std::move(request)});
        return true;
    }
    size_t Pending() const { return jobs.size(); }
    template <class Prepare> size_t Pump(size_t budget, Prepare prepare) {
        if (pumping)
            throw std::logic_error("Recursive preparation pump");
        pumping = true;
        struct Guard {
            bool &flag;
            ~Guard() { flag = false; }
        } guard{pumping};
        size_t done = 0;
        const auto token = generation;
        const size_t count = jobs.size();
        while (done < budget && done < count && !jobs.empty() && generation == token) {
            auto job = std::move(jobs.front());
            jobs.pop_front();
            if (job.generation == token) {
                prepare(job.request);
                ++done;
            }
        }
        return done;
    }
};
} // namespace Gameplay2D::Roguelike
