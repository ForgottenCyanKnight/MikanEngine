#pragma once

#include <array>
#include <filesystem>

namespace ohos_prototype {

void ApplySettings(const std::array<int, 9>& settings);
void RestoreSettings();
bool OpenMinigames(const std::filesystem::path& root);

} // namespace ohos_prototype
