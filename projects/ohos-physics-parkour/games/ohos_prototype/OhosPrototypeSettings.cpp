#include "OhosPrototypeSettings.h"

#include "Core/RenderGlobals.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <string>

namespace ohos_prototype {

void ApplySettings(const std::array<int, 9>& settings)
{
    static constexpr std::array<float, 4> kScale = {1.0f, 0.75f, 0.5f, 0.25f};
    static constexpr std::array<int, 4> kShadowSize = {0, 1024, 2048, 4096};
    GameGraphicsOverrides graphics;
    graphics.bloom = settings[2] != 0;
    graphics.renderScale = kScale[std::clamp(settings[3], 0, 3)];
    graphics.directionalShadowSize = kShadowSize[std::clamp(settings[5], 0, 3)];
    graphics.fxaa = settings[7] != 0;
    graphics.wireframe = settings[8] != 0;
    SetGameGraphicsOverrides(graphics);
}

void RestoreSettings()
{
    SetGameGraphicsOverrides({});
}

bool OpenMinigames(const std::filesystem::path& root)
{
    std::error_code error;
    const auto index = std::filesystem::absolute(root / "html" / "index.html", error);
    if (error || !std::filesystem::is_regular_file(index, error) || error) return false;

    const auto path = index.lexically_normal().generic_u8string();
    std::string url;
    if (path.starts_with(u8"//")) {
        url = "file:";
    } else {
        url = path.starts_with(u8'/') ? "file://" : "file:///";
    }
    static constexpr char kHex[] = "0123456789ABCDEF";
    for (unsigned char byte : path) {
        const bool unreserved =
            (byte >= 'A' && byte <= 'Z') || (byte >= 'a' && byte <= 'z') ||
            (byte >= '0' && byte <= '9') || byte == '-' || byte == '_' ||
            byte == '.' || byte == '~';
        if (unreserved || byte == '/' || byte == ':') {
            url += static_cast<char>(byte);
        } else {
            url += '%';
            url += kHex[byte >> 4];
            url += kHex[byte & 15];
        }
    }
    return SDL_OpenURL(url.c_str());
}

} // namespace ohos_prototype
