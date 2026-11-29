#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace UI {

// Value animation, independent of ECS, rendering and wall-clock time. A timeline
// owns no target pointers/callbacks: destroying a scene also destroys its work.
enum class Ease { Linear, QuadIn, QuadOut, QuadInOut, CubicOut, SineOut, SineInOut, BackOut, ElasticOut };
inline double EaseValue(Ease ease, double t, double parameter = 1.70158) {
    t = std::clamp(t, 0.0, 1.0);
    constexpr double pi = 3.14159265358979323846;
    switch (ease) {
    case Ease::QuadIn: return t*t;
    case Ease::QuadOut: return t*(2-t);
    case Ease::QuadInOut: return t < .5 ? 2*t*t : 1-std::pow(-2*t+2, 2)/2;
    case Ease::CubicOut: return 1-std::pow(1-t, 3);
    case Ease::SineOut: return std::sin(t*pi/2);
    case Ease::SineInOut: return (1-std::cos(pi*t))/2;
    case Ease::BackOut: return 1+(parameter+1)*std::pow(t-1,3)+parameter*std::pow(t-1,2);
    case Ease::ElasticOut:
        if (t == 0 || t == 1) return t;
        { const double period=parameter>0 && parameter<1?parameter:.45;
          return std::pow(2,-10*t)*std::sin((t-period/4)*2*pi/period)+1; }
    default: return t;
    }
}

class AnimationTimeline {
public:
    struct Track {
        std::string channel;
        double start = 0, duration = 0, from = 0, to = 1;
        Ease ease = Ease::Linear;
        double parameter = 1.70158;
        int repeat = 0; // additional cycles; -1 = forever
        bool yoyo = false;
    };
    void Clear() { m_tracks.clear(); m_markers.clear(); m_time = 0; m_running = true; }
    void Add(Track track) {
        if (!std::isfinite(track.start) || !std::isfinite(track.duration) || track.start < 0 || track.duration < 0 ||
            track.repeat < -1 || (track.duration == 0 && track.repeat != 0))
            throw std::invalid_argument("Invalid animation timing");
        m_tracks.push_back(std::move(track));
    }
    void Mark(std::string name, double time) {
        if (!std::isfinite(time) || time < 0) throw std::invalid_argument("Invalid animation marker");
        m_markers.push_back({std::move(name), time});
        std::stable_sort(m_markers.begin(), m_markers.end(), [](const auto& a, const auto& b) { return a.time < b.time; });
    }
    // Events crossed by this update, in time order, including zero on first
    // advance. No skipped completion when a slow frame crosses several clips.
    std::vector<std::string> Advance(double dt) {
        if (!std::isfinite(dt) || dt < 0) throw std::invalid_argument("Invalid animation delta");
        std::vector<std::string> events;
        if (!m_running) return events;
        const double end = m_time + dt;
        for (auto& marker : m_markers) if (!marker.fired && marker.time <= end) {
            marker.fired = true; events.push_back(marker.name);
        }
        m_time = end;
        return events;
    }
    // Seeking samples without dispatching side effects. Markers after the seek
    // position are armed; markers at/before it are considered already consumed.
    void Seek(double time) {
        if (!std::isfinite(time) || time < 0) throw std::invalid_argument("Invalid animation seek");
        m_time = time;
        for (auto& marker : m_markers) marker.fired = marker.time <= time;
    }
    void Cancel() { m_running = false; }
    double Time() const { return m_time; }
    double Value(const std::string& channel, double fallback = 0) const { return Sample(channel, m_time, fallback); }
    double Sample(const std::string& channel, double time, double fallback = 0) const {
        const Track* selected = nullptr;
        const Track* first = nullptr;
        for (const auto& track : m_tracks) if (track.channel == channel) {
            if (!first || track.start < first->start) first = &track;
            if (track.start <= time && (!selected || track.start >= selected->start)) selected = &track;
        }
        if (!selected) return first ? first->from : fallback;
        const auto& t = *selected;
        if (t.duration == 0) return t.to;
        double elapsed = std::max(0.0, time-t.start);
        const double cycle = t.duration*(t.yoyo ? 2 : 1);
        if (t.repeat >= 0 && elapsed >= cycle*(t.repeat+1)) return t.yoyo ? t.from : t.to;
        elapsed = std::fmod(elapsed, cycle);
        double progress = elapsed/t.duration;
        if (t.yoyo && progress > 1) progress = 2-progress;
        return t.from+(t.to-t.from)*EaseValue(t.ease, progress, t.parameter);
    }
private:
    struct Marker { std::string name; double time; bool fired = false; };
    std::vector<Track> m_tracks;
    std::vector<Marker> m_markers;
    double m_time = 0;
    bool m_running = true;
};
} // namespace UI
