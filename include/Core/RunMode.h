#pragma once
#include "Platform/Export.h"

enum class RunMode {
    Editor,
    Game
};

// Viewport routing does not depend on the 3D camera/input-controller types.
extern MIKAN_API RunMode g_RunMode;
extern MIKAN_API bool g_EditorPlayViewActive;
