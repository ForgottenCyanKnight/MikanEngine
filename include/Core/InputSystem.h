#pragma once
// InputSystem.h - 引擎标准输入接口(动作映射 Action Map)
// 游戏通过语义化动作名查询输入, 不直接读 SDL 键码:
//   Input::InputSystem::GetInstance().IsPressed("Confirm");
// 动作可绑定多个按键/鼠标按钮(主键+备键), 支持运行时重绑定。
// 状态语义: Pressed=本帧刚按下(边沿), Down=按住(电平), Released=本帧释放。
// 坐标: 鼠标位置为画布坐标(左下原点, y 向下, 与 Canvas2D 一致)。
#include "Platform/Export.h"
#include <SDL3/SDL.h>
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <vector>
#include <unordered_map>

namespace Input {

struct PointerId {
    bool touch = false;
    std::uint64_t device = 0;
    std::uint64_t contact = 0;
    bool operator==(const PointerId& other) const {
        return touch == other.touch && device == other.device && contact == other.contact;
    }
};

enum class PointerPhase { Down, Move, Up, Cancel };

struct PointerState {
    PointerId id;
    // Game viewport UV, top-left (0,0), Y down. Unclamped while dragging.
    glm::vec2 uv;
};

struct PointerEvent {
    PointerId id;
    glm::vec2 uv;
    PointerPhase phase;
};

class MIKAN_API InputSystem {
public:
    static InputSystem& GetInstance();

    // 每帧调用(主循环, 事件处理后): 快照键盘/鼠标状态并计算 pressed/released
    void Update();
    // Retain key edges even when a complete tap occurs between keyboard snapshots.
    void HandleKeyboardEvent(const SDL_KeyboardEvent& event);

    // The runtime routes the same physical contacts as Canvas2D here. A drag
    // starts inside the game viewport. Touch identity includes device/contact;
    // the default ID represents the logical mouse's left button.
    void HandlePointerEvent(PointerId id, glm::vec2 uv, PointerPhase phase);
    void CancelPointers();
    // Ordered edges/moves published by Update(), valid until the next Update().
    // A complete same-frame tap retains Down and Up with their own coordinates.
    // Consume this batch once per engine frame, not once per physics substep.
    const std::vector<PointerEvent>& GetPointerEvents() const { return m_pointerEvents; }
    const std::vector<PointerState>& GetActivePointers() const { return m_activePointers; }
    // Scroll steps accumulated for the game viewport in this frame. Positive Y
    // means scrolling up, after applying the device's natural-scroll direction.
    void HandleScrollEvent(glm::vec2 steps);
    glm::vec2 GetScrollDelta() const { return m_scrollDelta; }

    // ===== 动作查询(布尔)=====
    bool IsDown(const char* action) const;     // 按住
    bool IsPressed(const char* action) const;  // 本帧刚按下(边沿, 只触发一次)
    bool IsReleased(const char* action) const; // 本帧释放
    // 任意键/鼠标刚按下(菜单"按任意键启动"等)
    bool AnyKeyPressed() const;

    // 轴查询: negAction 按住 → -1, posAction 按住 → +1, 都无 → 0(如 MoveLeft/MoveRight)
    float GetAxis(const char* negAction, const char* posAction) const;

    // ===== 鼠标(画布坐标, y 向下)=====
    glm::vec2 GetMousePosition() const;
    bool IsMouseDown(int button) const;     // button: 1=左 2=右 3=中
    bool IsMousePressed(int button) const;
    bool IsMouseReleased(int button) const;

    // ===== 绑定 =====
    void BindKey(const char* action, SDL_Keycode key);   // 追加一个按键
    void BindMouseButton(const char* action, int button); // 追加一个鼠标按钮
    void UnbindAction(const char* action);               // 清空动作的全部绑定
    bool HasAction(const char* action) const;
    // 动作当前绑定的键(调试/重绑定 UI 用)
    const std::vector<SDL_Keycode>& GetKeys(const char* action) const;

    // 引擎内置默认动作集(游戏可覆盖):
    //   Confirm(Enter/空格) Cancel(Esc) Restart(R) Pause(P)
    //   MoveLeft(A/←) MoveRight(D/→) MoveUp(W/↑) MoveDown(S/↓)
    void LoadDefaultBindings();

    // Renderer-independent gameplay tests can drive the same action map as the
    // desktop/mobile prototype without manufacturing a second movement path.
    void SetSyntheticState(const glm::vec2& move, bool jump);
    void ClearSyntheticState();

private:
    InputSystem();
    ~InputSystem() = default;
    InputSystem(const InputSystem&) = delete;
    InputSystem& operator=(const InputSystem&) = delete;

    bool KeyDown(SDL_Keycode key) const;     // 该键当前是否按住(scancode)
    bool KeyPressed(SDL_Keycode key) const;
    bool KeyReleased(SDL_Keycode key) const;
    bool IsSyntheticActionDown(const char* action) const;

    struct ActionBinding {
        std::vector<SDL_Keycode> keys;
        std::vector<int> mouseButtons; // 1..5
    };

    std::unordered_map<std::string, ActionBinding> m_actions;
    std::vector<SDL_Keycode> m_emptyKeys;

    // 键盘 scancode 状态(按 scancode 索引)
    static constexpr int kMaxScancodes = 512;
    bool m_keyDown[kMaxScancodes] = {};
    bool m_keyPrev[kMaxScancodes] = {};
    bool m_keyPressed[kMaxScancodes] = {};
    bool m_keyReleased[kMaxScancodes] = {};
    bool m_pendingKeyPressed[kMaxScancodes] = {};
    bool m_pendingKeyReleased[kMaxScancodes] = {};
    // 鼠标按钮状态(1..5)
    bool m_mouseDown[6] = {};
    bool m_mousePrev[6] = {};

    std::vector<PointerState> m_activePointers;
    std::vector<PointerEvent> m_pendingPointerEvents;
    std::vector<PointerEvent> m_pointerEvents;
    glm::vec2 m_pendingScrollDelta{0.0f};
    glm::vec2 m_scrollDelta{0.0f};

    bool m_syntheticEnabled = false;
    glm::vec2 m_syntheticMove = glm::vec2(0.0f);
    bool m_syntheticJump = false;
    bool m_syntheticJumpPrevious = false;
};

} // namespace Input
