#pragma once
#include <glm/glm.hpp>
#include <algorithm>
#include <vector>

// Submission-time transforms: applies equally to sprites, text, nine-slices,
// lines and meshes. Opacity composes through nested groups. Hit testing can
// use the same matrix/inverse rather than guessing animated rectangles.
enum class BlendMode2D { Inherit, Alpha, Additive };
class DrawState2D {
public:
    struct State { glm::mat3 transform{1}; float opacity = 1; BlendMode2D blend = BlendMode2D::Alpha; };
    void Reset() { m_stack.assign(1, State{}); }
    void Push(const glm::mat3& local, float opacity = 1, BlendMode2D blend = BlendMode2D::Inherit) {
        const auto& parent = Current();
        m_stack.push_back({parent.transform*local, parent.opacity*std::clamp(opacity, 0.0f, 1.0f), blend==BlendMode2D::Inherit?parent.blend:blend});
    }
    void Pop() { if (m_stack.size() > 1) m_stack.pop_back(); }
    size_t Depth() const {return m_stack.size();}
    void RestoreDepth(size_t depth){while(m_stack.size()>std::max(size_t(1),depth))Pop();}
    const State& Current() const { return m_stack.back(); }
    glm::vec2 Point(glm::vec2 p) const { return glm::vec2(Current().transform*glm::vec3(p,1)); }
    glm::vec4 Color(glm::vec4 c) const { c.a *= Current().opacity; return c; }
private:
    std::vector<State> m_stack{State{}};
};
