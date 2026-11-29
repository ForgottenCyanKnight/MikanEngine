#include "Core/RunMode.h"
#include "Core/InputSystem.h"
#include <cassert>
#include <cmath>
#include <limits>

// The input service only reads these two host-owned globals.
RunMode g_RunMode = RunMode::Game;
bool g_EditorPlayViewActive = false;

int main() {
    assert(SDL_Init(SDL_INIT_EVENTS));
    auto& input = Input::InputSystem::GetInstance();
    const Input::PointerId first{true, 2, 7}, second{true, 3, 7};
    input.HandlePointerEvent(first, {-0.1f, 0.5f}, Input::PointerPhase::Down);
    input.Update();
    assert(input.GetPointerEvents().empty());
    input.HandlePointerEvent(first, {0.2f, 0.3f}, Input::PointerPhase::Down);
    input.HandlePointerEvent(first, {1.2f, 0.4f}, Input::PointerPhase::Move);
    input.HandlePointerEvent(first, {1.3f, 0.5f}, Input::PointerPhase::Up);
    input.Update();
    const auto& tap = input.GetPointerEvents();
    assert(tap.size() == 3 && input.GetActivePointers().empty());
    assert(tap[0].phase == Input::PointerPhase::Down && tap[0].uv.x == 0.2f);
    assert(tap[1].phase == Input::PointerPhase::Move && tap[1].uv.x == 1.2f);
    assert(tap[2].phase == Input::PointerPhase::Up && tap[2].uv.x == 1.3f);
    input.HandlePointerEvent(first, {0.25f, 0.3f}, Input::PointerPhase::Down);
    input.HandlePointerEvent(second, {0.75f, 0.3f}, Input::PointerPhase::Down);
    assert(input.GetActivePointers().size() == 2);
    input.HandlePointerEvent(first, {std::numeric_limits<float>::quiet_NaN(), 0}, Input::PointerPhase::Move);
    input.CancelPointers();
    input.Update();
    const auto& canceled = input.GetPointerEvents();
    assert(canceled.size() == 4 && input.GetActivePointers().empty());
    assert(canceled[2].id == first && canceled[2].phase == Input::PointerPhase::Cancel && canceled[2].uv.x == 0.25f);
    assert(canceled[3].id == second && canceled[3].phase == Input::PointerPhase::Cancel && canceled[3].uv.x == 0.75f);
    input.HandleScrollEvent({0.5f, 1.25f});
    input.HandleScrollEvent({0.25f, -0.5f});
    input.HandleScrollEvent({std::numeric_limits<float>::infinity(), 0});
    input.Update();
    assert(input.GetScrollDelta() == glm::vec2(0.75f, 0.75f));
    input.Update();
    assert(input.GetPointerEvents().empty() && input.GetScrollDelta() == glm::vec2(0));
    input.HandleScrollEvent({0, 1});
    input.CancelPointers();
    input.Update();
    assert(input.GetScrollDelta() == glm::vec2(0));
    input.HandlePointerEvent({}, {.4f,.6f}, Input::PointerPhase::Move);
    input.HandlePointerEvent(first, {.4f,.6f}, Input::PointerPhase::Move);
    input.Update();
    assert(input.GetPointerEvents().size()==1 && input.GetActivePointers().empty());
    assert(input.GetPointerEvents()[0].phase==Input::PointerPhase::Move);
    input.HandlePointerEvent({}, {}, Input::PointerPhase::Cancel);
    input.Update();
    assert(input.GetPointerEvents().size()==1 && input.GetPointerEvents()[0].uv==glm::vec2(-1));
    assert(input.GetActivePointers().empty());
    SDL_Quit();
}
