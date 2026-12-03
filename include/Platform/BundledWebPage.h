#pragma once
#include "Platform/Export.h"
#include <string>

namespace Platform {
// Opens a project-relative HTML entry. Android uses an offline native WebView
// whose requests read through AssetIO (including authenticated resource packs).
// Only the entry's directory is exposed, read-only; external navigation is denied.
// Desktop opens the resolved loose file in the user's browser. Returns whether
// opening was accepted; failures also set SDL_GetError(). Call on the frame thread.
MIKAN_API bool OpenBundledWebPage(const std::string& assetDirectoryEntry);
}
