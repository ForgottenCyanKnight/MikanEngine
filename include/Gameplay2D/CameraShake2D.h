#pragma once

#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

namespace Gameplay2D {

struct CameraShakePreset2D {
    glm::vec2 strength{0};
    float duration = 0;
    int vibrato = 10;
    float randomness = .1f;
    float initialAngleDegrees = 0;
    float rotationDegrees = 0;
    float smoothness = .1f;
};

struct CameraShakeWaypoint2D {
    glm::vec2 offset{0};
    float rotationRadians = 0;
    float duration = 0;
};

// The source uses Random.Range(int,int) for angular perturbations. Supplying a
// presentation RNG keeps those draws separate from gameplay simulation state.
inline std::vector<CameraShakeWaypoint2D> BuildCameraShakePath2D(
    const CameraShakePreset2D& preset, std::mt19937& random) {
    if (!std::isfinite(preset.duration) || preset.duration <= 0 ||
        !std::isfinite(preset.strength.x) || !std::isfinite(preset.strength.y) ||
        !std::isfinite(preset.rotationDegrees) || !std::isfinite(preset.randomness) ||
        !std::isfinite(preset.initialAngleDegrees)) return {};
    constexpr float radians = 3.14159265358979323846f / 180.f;
    // Source inspector range is [1,100]; Shake increments it before generation.
    const int count = std::clamp(preset.vibrato, 1, 100) + 1;
    auto strength = glm::max(preset.strength, glm::vec2(0));
    float amplitude = glm::length(strength);
    const float decrement = amplitude / float(count);
    float angle = preset.initialAngleDegrees;
    const float randomness = std::clamp(preset.randomness, 0.f, 1.f);
    const auto clampMagnitude = [](glm::vec2 value, float maximum) {
        const float length = glm::length(value);
        return length > maximum && length > 0 ? value * (maximum / length) : value;
    };
    std::uniform_int_distribution<int> perturbation(-90, 89);
    std::vector<CameraShakeWaypoint2D> path(size_t(count), CameraShakeWaypoint2D{});
    for (int i = 0; i < count; ++i) {
        auto& point = path[size_t(i)];
        point.duration = preset.duration * float(2 * (i + 1)) / float(count * (count + 1));
        if (i == count - 1) continue; // The final waypoint returns to rest.
        if (i > 0) angle = angle - 180.f + float(perturbation(random)) * randomness;
        const float yaw = float(perturbation(random)) * randomness * radians;
        glm::vec2 offset(amplitude * std::cos(angle * radians) * std::cos(yaw),
                         amplitude * std::sin(angle * radians));
        // Preserve source's sequential per-axis ClampMagnitude assignments.
        offset.x = clampMagnitude(offset, strength.x).x;
        offset.y = clampMagnitude(offset, strength.y).y;
        point.offset = offset;
        amplitude -= decrement;
        strength = clampMagnitude(strength, amplitude);

        // Quaternion.Lerp(Euler(z), identity,t), normalized, then alternating
        // inverse. It is close to, but not exactly, a linear angle reduction.
        const float t = float(i) / float(count - 1);
        const float half = preset.rotationDegrees * radians * .5f;
        const float z = (1 - t) * std::sin(half);
        const float w = (1 - t) * std::cos(half) + t;
        point.rotationRadians = 2 * std::atan2(z, w) * (i % 2 ? -1.f : 1.f);
    }
    return path;
}

class CameraShake2D {
public:
    bool Start(const CameraShakePreset2D& preset, std::mt19937& random) {
        auto path = BuildCameraShakePath2D(preset, random);
        if (path.empty() || !std::isfinite(preset.smoothness)) return false;
        // The first running source ShakeRoutine owns the common smoothing.
        if (!m_running) m_smoothness = std::max(.0001f, preset.smoothness);
        m_tracks.push_back({std::move(path)});
        m_running = true;
        return true;
    }

    void Step(float dt) {
        if (!m_running || !std::isfinite(dt) || dt <= 0) return;
        m_target = {0, 0};
        m_rotationTarget = 0;
        for (auto& track : m_tracks) {
            if (track.started && track.remaining <= 0) {
                ++track.index;
                track.started = false;
            }
            if (track.index >= track.path.size()) continue;
            const auto& point = track.path[track.index];
            if (!track.started) {
                track.started = true;
                track.remaining = point.duration;
                m_rotationTime = m_rotationVelocity = 0;
            }
            m_target += point.offset;
            // Source coroutine order sums positions but the latest rotation wins.
            m_rotationTarget = point.rotationRadians;
            // Do not carry an overshooting tick into the next source segment:
            // each ApplyShakeTimedRoutine yields at least once per waypoint.
            track.remaining -= dt;
        }
        std::erase_if(m_tracks, [](const Track& track) { return track.index >= track.path.size(); });
        m_position = SmoothDamp(m_position, m_target, m_velocity, m_smoothness, dt);
        m_rotationTime = SmoothDamp(m_rotationTime, 1.f, m_rotationVelocity, m_smoothness, dt);
        constexpr float tau = 6.28318530717958647692f;
        const float delta = std::remainder(m_rotationTarget - m_rotation, tau);
        m_rotation += delta * std::clamp(m_rotationTime, 0.f, 1.f);
        // Unity Vector3 equality uses a 1e-5 distance tolerance; quaternion
        // equality uses abs(dot)>0.999999. Set exact rest once both agree.
        if (m_tracks.empty() && glm::dot(m_position, m_position) < 1e-10f &&
            std::abs(std::cos(m_rotation * .5f)) > .999999f) Clear();
    }

    void Clear() {
        m_tracks.clear(); m_position = m_velocity = m_target = {0, 0};
        m_rotation = m_rotationTarget = m_rotationTime = m_rotationVelocity = 0;
        m_running = false;
    }
    bool Active() const { return m_running; }
    glm::vec2 Offset() const { return m_position; }
    float RotationRadians() const { return m_rotation; }
    glm::vec2 TargetOffset() const { return m_target; }
    float TargetRotationRadians() const { return m_rotationTarget; }
    size_t SourceCount() const { return m_tracks.size(); }

private:
    struct Track {
        std::vector<CameraShakeWaypoint2D> path;
        size_t index = 0;
        float remaining = 0;
        bool started = false;
    };
    static glm::vec2 SmoothDamp(glm::vec2 current, glm::vec2 target,
                                glm::vec2& velocity, float smoothness, float dt) {
        const float omega = 2.f / std::max(.0001f, smoothness);
        const float x = omega * dt;
        const float decay = 1.f / (1.f + x + .48f * x * x + .235f * x * x * x);
        const auto change = current - target;
        const auto temporary = (velocity + omega * change) * dt;
        velocity = (velocity - omega * temporary) * decay;
        auto output = target + (change + temporary) * decay;
        if (glm::dot(target - current, output - target) > 0) {
            output = target; velocity = {0, 0};
        }
        return output;
    }
    static float SmoothDamp(float current, float target, float& velocity,
                             float smoothness, float dt) {
        glm::vec2 v(velocity, 0);
        const auto result = SmoothDamp({current, 0}, {target, 0}, v, smoothness, dt);
        velocity = v.x;
        return result.x;
    }
    std::vector<Track> m_tracks;
    glm::vec2 m_position{0}, m_velocity{0}, m_target{0};
    float m_smoothness = .1f;
    float m_rotation = 0, m_rotationTarget = 0, m_rotationTime = 0, m_rotationVelocity = 0;
    bool m_running = false;
};

} // namespace Gameplay2D
