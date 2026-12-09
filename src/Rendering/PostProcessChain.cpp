#include "Core/AssetIO.h"
#include "Rendering/PostProcessChain.h"
#include "Core/ViewportResolution.h"
#include "World/WorldGlobals.h"
#include <json.hpp>
#include <cmath>
#include "Core/EngineGlobal.h"
#include "Core/EngineConfig.h"
#include "Core/ProjectManager.h"
#include "Core/VulkanContext.h"
#include "Core/Log.h"
#include "Core/VulkanManager.h"
#include "Core/VulkanGpuProfiler.h"
#include "Rendering/TexturePool.h"
#include "Rendering/CloudNoise3D.h"
#include "Core/RenderGlobals.h"   // g_TexturePool
#include <SDL3/SDL_iostream.h>

#include <fstream>
#include <iostream>
#include <algorithm>
#include <sstream>
#include <set>
#include <unordered_map>
#include <optional>

// 内存类型查找（与 RenderTarget.cpp 同款，文件内 static）
static uint32_t FindMemoryType(uint32_t typeFilter, VkMemoryPropertyFlags properties)
{
    VkPhysicalDeviceMemoryProperties memProperties;
    vkGetPhysicalDeviceMemoryProperties(g_PhysicalDevice, &memProperties);
    for (uint32_t i = 0; i < memProperties.memoryTypeCount; i++) {
        if ((typeFilter & (1 << i)) && (memProperties.memoryTypes[i].propertyFlags & properties) == properties) {
            return i;
        }
    }
    LOGE("Failed to find suitable memory type!");
    return 0;
}

// SkyboxRenderer 若已加载则直接复用；可选资源缺失时返回 NULL，shader 侧退化处理）
static VkImageView s_BluenoiseView = VK_NULL_HANDLE;
static VkSampler s_BluenoiseSampler = VK_NULL_HANDLE;
// 不能使用 GetCurrentFrameIndex() 作为时域序列：它是 3 帧 in-flight 的槽位，
// 会按 0/1/2 循环。云的 STBN 相位需要真正单调递增的 frame sequence。
static uint32_t s_PostProcessTemporalFrame = 0;

static void EnsureBluenoise()
{
    if (s_BluenoiseView || !g_TexturePool) return;
    if (!g_TexturePool->GetTexture("bluenoise")) {
        if (!g_TexturePool->LoadTexture2D("bluenoise",
                                          EngineConfig::GetEngineTexturePath("bluenoise.png"),
                                          SamplerType::NearestRepeat))
            return;
    }
    s_BluenoiseView = g_TexturePool->GetImageView("bluenoise");
    s_BluenoiseSampler = g_TexturePool->GetSampler("bluenoise");
}

static VkImageView BluenoiseView()
{
    EnsureBluenoise();
    return s_BluenoiseView;
}

static VkSampler BluenoiseSampler()
{
    EnsureBluenoise();
    return s_BluenoiseSampler;
}

// Nubis/Meteoros 三张预计算纹理和高层 2D 云纹理只在第一次启用 cloud_view 时加载。
// 资源上传在 CloudNoise3D::Initialize 中通过一次性 command buffer 完成，
// 后续 cloud_view 只读取 SHADER_READ_ONLY_OPTIMAL 的 3D/2D image。
static void EnsureCloudNoise()
{
    CloudNoise3D& noise = GetCloudNoise3D();
    if (!noise.IsInitialized() &&
        !noise.Initialize(g_Device, g_PhysicalDevice, g_Allocator)) {
        return;
    }
}

static VkImageView CloudNoiseView()
{
    return GetCloudNoise3D().GetImageView();
}

static VkSampler CloudNoiseSampler()
{
    return GetCloudNoise3D().GetSampler();
}

static VkImageView CloudDetailNoiseView()
{
    return GetCloudNoise3D().GetDetailImageView();
}

static VkSampler CloudDetailNoiseSampler()
{
    return GetCloudNoise3D().GetDetailSampler();
}

static VkImageView CloudMotionNoiseView()
{
    return GetCloudNoise3D().GetCurlImageView();
}

static VkSampler CloudMotionNoiseSampler()
{
    return GetCloudNoise3D().GetCurlSampler();
}

static VkImageView CloudHighNoiseView()
{
    return GetCloudNoise3D().GetHighImageView();
}

static VkSampler CloudHighNoiseSampler()
{
    return GetCloudNoise3D().GetSampler();
}

static VkImageView CloudHighMapView()
{
    return GetCloudNoise3D().GetHighMapImageView();
}

static VkSampler CloudHighMapSampler()
{
    return GetCloudNoise3D().GetSampler();
}

// 懒加载（TexturePool 缓存）；areaTex 必须 Linear+Clamp、searchTex 必须 Nearest+Clamp（SMAA 要求）
static VkImageView s_SmaaAreaView = VK_NULL_HANDLE;
static VkSampler s_SmaaAreaSampler = VK_NULL_HANDLE;
static VkImageView s_SmaaSearchView = VK_NULL_HANDLE;
static VkSampler s_SmaaSearchSampler = VK_NULL_HANDLE;

static void EnsureSmaaTextures()
{
    if (s_SmaaAreaView || !g_TexturePool) return;
    if (!g_TexturePool->GetTexture("smaa_area")) {
        if (!g_TexturePool->LoadTexture2D("smaa_area",
                                          EngineConfig::GetEngineTexturePath("smaa_area.png"),
                                          SamplerType::LinearClamp))
            return;
    }
    s_SmaaAreaView = g_TexturePool->GetImageView("smaa_area");
    s_SmaaAreaSampler = g_TexturePool->GetSampler("smaa_area");
    if (!g_TexturePool->GetTexture("smaa_search")) {
        if (!g_TexturePool->LoadTexture2D("smaa_search",
                                          EngineConfig::GetEngineTexturePath("smaa_search.png"),
                                          SamplerType::NearestClamp))
            return;
    }
    s_SmaaSearchView = g_TexturePool->GetImageView("smaa_search");
    s_SmaaSearchSampler = g_TexturePool->GetSampler("smaa_search");
}

// ===== 轻量 JSON 提取（配置结构固定，无需完整 JSON 解析器）=====
namespace {

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n\"");
    size_t b = s.find_last_not_of(" \t\r\n\"");
    return (a == std::string::npos || b == std::string::npos) ? std::string() : s.substr(a, b - a + 1);
}

// 在 text 中定位 "key" 后的值起始位置（返回值第一个字符位置，找不到返回 npos）
size_t FindKeyValue(const std::string& text, const std::string& key, size_t from = 0) {
    size_t pos = text.find('"' + key + '"', from);
    if (pos == std::string::npos) return std::string::npos;
    size_t colon = text.find(':', pos + key.size() + 2);
    if (colon == std::string::npos) return std::string::npos;
    size_t v = text.find_first_not_of(" \t\r\n", colon + 1);
    return (v == std::string::npos) ? std::string::npos : v;
}

// 提取字符串值："key": "value"
std::string ExtractString(const std::string& text, const std::string& key, const std::string& def = "", size_t from = 0) {
    size_t v = FindKeyValue(text, key, from);
    if (v == std::string::npos || text[v] != '"') return def;
    size_t end = text.find('"', v + 1);
    if (end == std::string::npos) return def;
    return text.substr(v + 1, end - v - 1);
}

// 提取整数值："key": 123
bool ExtractInt(const std::string& text, const std::string& key, int& out, size_t from = 0) {
    size_t v = FindKeyValue(text, key, from);
    if (v == std::string::npos) return false;
    size_t end = text.find_first_of(",} \t\r\n", v);
    std::string num = text.substr(v, end == std::string::npos ? std::string::npos : end - v);
    try {
        out = std::stoi(num);
        return true;
    } catch (...) {
        return false;
    }
}

bool ExtractFloat(const std::string& text, const std::string& key, float& out, size_t from = 0) {
    size_t v = FindKeyValue(text, key, from);
    if (v == std::string::npos) return false;
    size_t end = text.find_first_of(",} \t\r\n", v);
    std::string num = text.substr(v, end == std::string::npos ? std::string::npos : end - v);
    try {
        out = std::stof(num);
        return true;
    } catch (...) {
        return false;
    }
}

// 在 text 中切出 balanced {} 或 [] 的子串（以 open 位置开始），返回 {content, 结束位置}
bool ExtractBalanced(const std::string& text, size_t open, std::string& content, size_t& endPos) {
    if (open >= text.size() || (text[open] != '{' && text[open] != '[')) return false;
    char close = (text[open] == '{') ? '}' : ']';
    int depth = 0;
    bool inStr = false;
    for (size_t i = open; i < text.size(); i++) {
        char c = text[i];
        if (c == '"' && (i == 0 || text[i - 1] != '\\')) inStr = !inStr;
        if (inStr) continue;
        if (c == text[open]) depth++;
        else if (c == close) {
            depth--;
            if (depth == 0) {
                content = text.substr(open, i - open + 1);
                endPos = i;
                return true;
            }
        }
    }
    return false;
}

} // namespace

// 配置驱动的后处理链实现（参考 FMDS Shadercfg.json pipline_sets：跨 pass 自由引用）

namespace {

VkFilter ParseFilter(const std::string& s) {
    if (s == "Nearest" || s == "Point") return VK_FILTER_NEAREST;
    return VK_FILTER_LINEAR;
}
VkSamplerAddressMode ParseWrap(const std::string& s) {
    if (s == "Repeat") return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    if (s == "Mirrored") return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
    return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
}

// 中间附件输出格式——per-pass 精度控制：HDR 效果用 rgba16f/r11g11b10，LDR 效果（SSAO 等）用 r8 省带宽
VkFormat ParseFormat(const std::string& s) {
    if (s == "rgba8" || s == "r8g8b8a8") return VK_FORMAT_R8G8B8A8_UNORM;
    if (s == "rg8" || s == "r8g8") return VK_FORMAT_R8G8_UNORM;
    if (s == "r11g11b10") return VK_FORMAT_B10G11R11_UFLOAT_PACK32;
    if (s == "r8") return VK_FORMAT_R8_UNORM;
    if (s == "r16") return VK_FORMAT_R16_UNORM;
    if (s == "rg16f") return VK_FORMAT_R16G16_SFLOAT;
    // 默认 rgba16f（线性 HDR，链精度基准）
    return VK_FORMAT_R16G16B16A16_SFLOAT;
}

} // namespace

PostProcessChain::~PostProcessChain() { Cleanup(); }

VkImage PostProcessChain::GetPassOutputImage(const std::string& passName) const
{
    for (const auto& rt : m_Runtime) {
        if (rt.passIndex < m_Passes.size() && m_Passes[rt.passIndex].name == passName) return rt.image;
    }
    return VK_NULL_HANDLE;
}

VkImageView PostProcessChain::GetPassOutputView(const std::string& passName) const
{
    for (const auto& rt : m_Runtime) {
        if (rt.passIndex < m_Passes.size() && m_Passes[rt.passIndex].name == passName) return rt.ReadView();
    }
    return VK_NULL_HANDLE;
}

bool PostProcessChain::IsPassEnabled(const std::string& name) const
{
    for (const auto& def : m_Passes) {
        if (def.name == name) return IsPassActive(def);
    }
    return false;
}

bool PostProcessChain::SetPassEnabled(const std::string& name, bool enabled)
{
    for (auto& def : m_Passes) {
        if (def.name != name) continue;
        if (def.enabled == enabled) return false;
        def.enabled = enabled;
        LOGI("[PostProcessChain] runtime pass '%s' -> %s",
             name.c_str(), enabled ? "enabled" : "disabled");
        return true;
    }
    return false;
}

bool PostProcessChain::SetGroupEnabled(const std::string& group, bool enabled)
{
    bool changed = false;
    for (auto& def : m_Passes) {
        if (def.group != group) continue;
        if (def.enabled == enabled) continue;
        def.enabled = enabled;
        changed = true;
        LOGI("[PostProcessChain] runtime pass '%s' (group %s) -> %s",
             def.name.c_str(), group.c_str(), enabled ? "enabled" : "disabled");
    }
    return changed;
}

bool PostProcessChain::IsGroupEnabled(const std::string& group) const
{
    // 组内任一 pass 启用即视为组开启（bloom 这类同开同关的组不会出现半开状态）
    for (const auto& def : m_Passes) {
        if (def.group == group && IsPassActive(def)) return true;
    }
    return false;
}

std::vector<std::string> PostProcessChain::GetGroups() const
{
    std::vector<std::string> groups;
    for (const auto& def : m_Passes) {
        if (def.group.empty()) continue;
        if (std::find(groups.begin(), groups.end(), def.group) == groups.end())
            groups.push_back(def.group);
    }
    return groups;
}

bool PostProcessChain::SetAaProfile(const std::string& profileName)
{
    if (m_AaProfiles.empty()) return false;
    // 选中的 profile 启用；所有出现在任何 AA profile 里的 pass 中，不属于选中
    // profile 的一律禁用（互斥槽）。不在任何 profile 里的 pass 不受影响。
    std::vector<std::string> selectedPasses;
    for (const auto& profile : m_AaProfiles) {
        if (profile.first != profileName) continue;
        selectedPasses = profile.second;
        break;
    }
    if (selectedPasses.empty()) {
        LOGW("[PostProcessChain] AA profile '%s' 不存在", profileName.c_str());
        return false;
    }
    bool changed = false;
    for (const auto& profile : m_AaProfiles) {
        const bool enabledGroup = (profile.first == profileName);
        for (const std::string& passName : profile.second) {
            for (auto& def : m_Passes) {
                if (def.name != passName) continue;
                if (def.enabled != enabledGroup) {
                    def.enabled = enabledGroup;
                    changed = true;
                    LOGI("[PostProcessChain] AA '%s' pass '%s' -> %s",
                         profileName.c_str(), def.name.c_str(), enabledGroup ? "enabled" : "disabled");
                }
                break;
            }
        }
    }
    if (m_AaProfile != profileName) {
        m_AaProfile = profileName;
        changed = true;
    }
    return changed;
}

int PostProcessChain::GetEnabledPassCount() const
{
    int count = 0;
    for (const auto& def : m_Passes) {
        if (IsPassActive(def)) ++count;
    }
    return count;
}

bool PostProcessChain::LoadFromJson(const std::string& path, bool preserveRuntimeStates)
{
    // 交换链重建会重新读取同一份配置；保留本次运行中由游戏设置页修改的
    // enable 状态，避免用户切换 VSync/旋转屏幕后画质恢复成 JSON 默认值。
    std::unordered_map<std::string, bool> previousStates;
    if (preserveRuntimeStates) {
        for (const auto& pass : m_Passes) previousStates[pass.name] = pass.enabled;
    }
    m_Passes.clear();
    m_DirectRayTracingLighting = false;
    m_NativeLighting = true;
    m_UseRenderResolution = false;
    LOGD("[PostProcessChain] loading config: %s", path.c_str());

    std::string text;
    // SDL opens both Android APK assets and HarmonyOS HAP rawfiles.
    {
        SDL_IOStream* io = Core::AssetIO::OpenFile(path.c_str(), "rb");
        if (io == nullptr) {
            LOGE("[PostProcessChain] Cannot open config: %s", path.c_str());
            return false;
        }
        Sint64 sz = SDL_GetIOSize(io);
        if (sz <= 0) { LOGE("[PostProcessChain] Empty config: %s", path.c_str()); SDL_CloseIO(io); return false; }
        text.resize((size_t)sz);
        if (SDL_ReadIO(io, text.data(), (size_t)sz) != (size_t)sz) { SDL_CloseIO(io); return false; }
        SDL_CloseIO(io);
    }
    LOGD("[PostProcessChain] config %zu bytes", text.size());

    // 定位 "passes": [...]
    size_t passesVal = FindKeyValue(text, "passes");
    if (passesVal == std::string::npos || text[passesVal] != '[') {
        LOGE("[PostProcessChain] config missing 'passes' array");
        return false;
    }
    std::string arr;
    size_t arrEnd = 0;
    if (!ExtractBalanced(text, passesVal, arr, arrEnd)) {
        LOGE("[PostProcessChain] cannot parse 'passes' array");
        return false;
    }
    m_DirectRayTracingLighting = ExtractString(text, "hardwareRayTracingLighting") == "direct_sky";
    const size_t nativeLighting = FindKeyValue(text, "nativeLighting");
    m_NativeLighting = nativeLighting == std::string::npos || text.compare(nativeLighting, 5, "false") != 0;
    m_UseRenderResolution = ExtractString(text, "workingResolution") == "render";

    // 顶层可选 "aaProfiles": { "名字": ["pass", ...], ... } —— AA 互斥槽位表。
    // 解析后仅存表；默认不应用（保持 JSON enable 状态），由设置层/运行时切换。
    m_AaProfiles.clear();
    m_AaProfile.clear();
    {
        size_t profilesVal = FindKeyValue(text, "aaProfiles");
        if (profilesVal != std::string::npos && text[profilesVal] == '{') {
            std::string profilesObj;
            size_t profEnd = 0;
            if (ExtractBalanced(text, profilesVal, profilesObj, profEnd)) {
                size_t p = 0;
                while (true) {
                    size_t keyStart = profilesObj.find('"', p);
                    if (keyStart == std::string::npos) break;
                    size_t keyEnd = profilesObj.find('"', keyStart + 1);
                    if (keyEnd == std::string::npos) break;
                    std::string profileName = profilesObj.substr(keyStart + 1, keyEnd - keyStart - 1);
                    size_t arrOpen = profilesObj.find('[', keyEnd);
                    size_t nextKey = profilesObj.find('"', keyEnd + 1);
                    if (arrOpen == std::string::npos ||
                        (nextKey != std::string::npos && nextKey < arrOpen)) {
                        p = keyEnd + 1;
                        continue;
                    }
                    std::string passArr;
                    size_t passArrEnd = 0;
                    if (ExtractBalanced(profilesObj, arrOpen, passArr, passArrEnd)) {
                        std::vector<std::string> passNames;
                        size_t pp = 0;
                        while (true) {
                            size_t qs = passArr.find('"', pp);
                            if (qs == std::string::npos) break;
                            size_t qe = passArr.find('"', qs + 1);
                            if (qe == std::string::npos) break;
                            passNames.push_back(passArr.substr(qs + 1, qe - qs - 1));
                            pp = qe + 1;
                        }
                        if (!passNames.empty() &&
                            std::find_if(m_AaProfiles.begin(), m_AaProfiles.end(),
                                         [&](const auto& pr) { return pr.first == profileName; }) == m_AaProfiles.end()) {
                            m_AaProfiles.emplace_back(profileName, std::move(passNames));
                        }
                    }
                    p = passArrEnd + 1;
                }
                LOGD("[PostProcessChain] aaProfiles: %zu 组（%s）", m_AaProfiles.size(),
                     [this] { std::string s; for (const auto& pr : m_AaProfiles) { if (!s.empty()) s += ","; s += pr.first; } return s; }().c_str());
            }
        }
    }

    // 逐个切 pass 对象 { ... }
    size_t pos = 0;
    int idx = 0;
    while (true) {
        size_t open = arr.find('{', pos);
        if (open == std::string::npos) break;
        std::string obj;
        size_t objEnd = 0;
        if (!ExtractBalanced(arr, open, obj, objEnd)) break;

        PassDef def;
        def.name = ExtractString(obj, "name");
        if (def.name.empty()) def.name = "pass_" + std::to_string(idx);
        def.shader = ExtractString(obj, "shader", "filter.frag.spv");
        def.outputFormat = ParseFormat(ExtractString(obj, "format", "rgba16f"));
        // ⚠️ 布尔值无引号，不能用 ExtractString（只认 "..." 字符串）——FindKeyValue 直接读
        {
            size_t ev = FindKeyValue(obj, "enable");
            if (ev != std::string::npos && obj.compare(ev, 5, "false") == 0) def.enabled = false;
        }
        if (auto previous = previousStates.find(def.name); previous != previousStates.end()) {
            def.enabled = previous->second;
        }
        def.before = ExtractString(obj, "before");
        def.group = ExtractString(obj, "group");
        if (const size_t value = FindKeyValue(obj, "parameters"); value != std::string::npos) {
            std::string array; size_t end = 0;
            if (!ExtractBalanced(obj, value, array, end)) return false;
            try {
                const auto rows = nlohmann::json::parse(array);
                if (!rows.is_array() || rows.size() > 11) return false;
                def.parameterCount=rows.size();
                for (size_t row=0;row<rows.size();++row) {
                    if (!rows[row].is_array() || rows[row].size()!=4) return false;
                    for (size_t col=0;col<4;++col) {
                        const float parameter=rows[row][col].get<float>();
                        if (!std::isfinite(parameter)) return false;
                        def.parameters[row][col]=parameter;
                    }
                }
            } catch (const std::exception& error) {
                LOGE("[PostProcessChain] invalid parameters for '%s': %s",def.name.c_str(),error.what());
                return false;
            }
        }
        {
            float s = 1.0f;
            if (ExtractFloat(obj, "scale", s)) {
                if (s > 0.0f && s <= 4.0f) def.scale = s;
                else LOGW("[PostProcessChain] pass '%s' scale %.3f 非法，回退 1.0", def.name.c_str(), s);
            }
        }

        // inputs: [ {slot,source,filter,wrap}, ... ]
        size_t inpVal = FindKeyValue(obj, "inputs");
        if (inpVal != std::string::npos && obj[inpVal] == '[') {
            std::string inpArr;
            size_t inpEnd = 0;
            if (ExtractBalanced(obj, inpVal, inpArr, inpEnd)) {
                size_t p2 = 0;
                while (true) {
                    size_t o2 = inpArr.find('{', p2);
                    if (o2 == std::string::npos) break;
                    std::string o2s;
                    size_t e2 = 0;
                    if (!ExtractBalanced(inpArr, o2, o2s, e2)) break;
                    PassInput pi;
                    int slot = 0;
                    if (ExtractInt(o2s, "slot", slot)) pi.slot = slot;
                    pi.source = ExtractString(o2s, "source", "composite");
                    pi.filter = ExtractString(o2s, "filter", "Linear");
                    pi.wrap = ExtractString(o2s, "wrap", "Clamp");
                    def.inputs.push_back(pi);
                    p2 = e2 + 1;
                }
            }
        }

        if (!def.before.empty() && def.inputs.empty()) {
            PassInput pi;
            pi.slot = 0;
            pi.source = "pass:" + def.before;
            pi.filter = "Linear";
            pi.wrap = "Clamp";
            def.inputs.push_back(pi);
        }

        m_Passes.push_back(def);
        LOGD("[PostProcessChain]   pass[%d] '%s' shader=%s inputs=%zu%s",
            idx, def.name.c_str(), def.shader.c_str(), def.inputs.size(),
            def.enabled ? "" : " DISABLED"); fflush(stdout);
        idx++;
        pos = objEnd + 1;
    }

    if (m_Passes.size() > 1) {
        std::vector<PassDef> sorted;
        std::vector<bool> placed(m_Passes.size(), false);
        bool allPlaced = false;
        while (!allPlaced) {
            allPlaced = true;
            bool progress = false;
            for (size_t i = 0; i < m_Passes.size(); i++) {
                if (placed[i]) continue;
                bool ok = true;
                if (!m_Passes[i].before.empty()) {
                    auto it = std::find_if(sorted.begin(), sorted.end(),
                        [&](const PassDef& p) { return p.name == m_Passes[i].before; });
                    if (it == sorted.end()) ok = false;
                }
                if (ok) {
                    sorted.push_back(m_Passes[i]);
                    placed[i] = true;
                    progress = true;
                    allPlaced = false;
                }
            }
            if (!progress) {   // 环或悬空 before：剩余追加末尾
                for (size_t i = 0; i < m_Passes.size(); i++) {
                    if (!placed[i]) {
                        if (!m_Passes[i].before.empty())
                            LOGW("[PostProcessChain] pass '%s' before='%s' 目标缺失/循环，追加末尾",
                                 m_Passes[i].name.c_str(), m_Passes[i].before.c_str());
                        sorted.push_back(m_Passes[i]);
                        placed[i] = true;
                    }
                }
                break;
            }
        }
        m_Passes = std::move(sorted);
    }

    LOGD("[PostProcessChain] loaded %zu passes from %s", m_Passes.size(), path.c_str());
    return !m_Passes.empty();
}

void PostProcessChain::ConfigureUpscaler(bool fsr2, bool nss, VkExtent2D renderSize, VkExtent2D outputSize)
{
    m_Fsr2Requested = fsr2;
    m_NssRequested = nss;
    m_UpscalerRenderSize = renderSize;
    m_UpscalerOutputSize = outputSize;
}

glm::vec2 PostProcessChain::UpscalerJitter(uint32_t index) const
{
    if (m_Nss) return m_Nss->Jitter(index);
    return m_Fsr2 ? m_Fsr2->Jitter(index) : glm::vec2(0.0f);
}

void PostProcessChain::ResetUpscalerHistory()
{
    if (m_Nss) m_Nss->ResetHistory();
    if (m_Fsr2) m_Fsr2->ResetHistory();
}

bool PostProcessChain::Build(uint32_t workingWidth, uint32_t workingHeight, VkRenderPass finalRenderPass)
{
    LOGD("[PostProcessChain] Build begin");
    Cleanup();
    if (m_Passes.empty() || GetEnabledPassCount() == 0) return false;
    auto temporalPass = m_Passes.end();
    auto temporalOutputSize = m_UpscalerOutputSize;
    const auto findUpscaler = [&](std::string_view shader) {
        const auto pass = std::find_if(m_Passes.begin(), m_Passes.end(), [&](const PassDef& def) {
            return def.enabled && def.shader == shader;
        });
        if (pass == m_Passes.begin() || pass == m_Passes.end()) return m_Passes.end();
        const bool hasOutput = std::any_of(pass + 1, m_Passes.end(), [](const PassDef& def) {
            return def.enabled && def.shader != "builtin:fsr2" && def.shader != "builtin:nss";
        });
        return hasOutput ? pass : m_Passes.end();
    };
    if (m_NssRequested) {
        temporalPass = findUpscaler("builtin:nss");
        if (temporalPass != m_Passes.end()) {
            // The SDK's dynamic 3x path can show a grid on some devices. Keep NSS at
            // at most 2x and let the final pass scale the remaining distance to the target.
            const float scale = std::max(0.5f, ViewportResolution::NssInputScale(GetGameGraphicsOverrides().renderScale));
            const VkExtent2D output{uint32_t(std::lround(m_UpscalerRenderSize.width / scale)),
                                    uint32_t(std::lround(m_UpscalerRenderSize.height / scale))};
            auto upscaler = std::make_unique<Rendering::NssRaster>();
            if (upscaler->Init(m_UpscalerRenderSize, output)) {
                m_Nss = std::move(upscaler);
                temporalOutputSize = output;
            }
        }
    }
    if (m_Fsr2Requested && !m_Nss) {
        temporalPass = findUpscaler("builtin:fsr2");
        if (temporalPass != m_Passes.end()) {
            auto upscaler = std::make_unique<Rendering::Fsr2Raster>();
            if (upscaler->Init(m_UpscalerRenderSize, m_UpscalerOutputSize)) m_Fsr2 = std::move(upscaler);
        }
    }
    if (IsTemporalUpscalerActive()) {
        workingWidth = m_UpscalerRenderSize.width;
        workingHeight = m_UpscalerRenderSize.height;
    }
    // Explicit file inputs are loaded before command recording consumes them.
    // Cache by resolved path so projects with equal asset names do not collide.
    for (const auto& pass : m_Passes) if (IsPassActive(pass)) for (const auto& input : pass.inputs) {
        if (input.source.rfind("texture:", 0) != 0) continue;
        const auto path=ProjectManager::GetInstance().ResolveAssetPath(input.source.substr(8));
        const auto name="postprocess:"+path;
        if (!g_TexturePool || (!g_TexturePool->GetTexture(name) &&
            !g_TexturePool->LoadTexture2D(name,path,SamplerType::LinearClamp))) {
            LOGE("[PostProcessChain] Cannot load texture input: %s",path.c_str());
            return false;
        }
    }
    m_FinalRenderPass = finalRenderPass;
    m_Width = workingWidth;
    m_Height = workingHeight;

    const size_t n = m_Passes.size();
    m_Runtime.resize(n);

    for (size_t i = 0; i < n; i++) {
        PassRuntime& rt = m_Runtime[i];
        rt.passIndex = i;   // 不复制 PassDef（本环境 string/vector 拷贝入 PassRuntime 崩溃，已定位）
        const PassDef& def = m_Passes[i];

        if (!IsPassActive(def)) continue;
        if (def.shader == "builtin:fsr2" || def.shader == "builtin:nss") continue;

        // 末 pass 判定：最后一个启用的 pass 用 finalRenderPass（显示附件）——enable=false 的尾部 pass 不影响
        if (def.parameterCount>3) rt.quad.SetStaticParameters(def.parameters+3,def.parameterCount-3);
        bool isLast = true;
        for (size_t j = i + 1; j < n; j++) {
            if (IsPassActive(m_Passes[j])) { isLast = false; break; }
        }

        if (!isLast) {
            // 中间附件（per-pass format：默认 R16G16B16A16_SFLOAT 线性 HDR；LDR 效果 pass 可在 JSON 声明 r8 等省带宽）
            const VkFormat outFmt = def.outputFormat;
            rt.usesFinalTarget = false;
            const bool afterUpscaler = IsTemporalUpscalerActive() && m_Passes.begin() + i > temporalPass;
            const uint32_t width = afterUpscaler ? temporalOutputSize.width : workingWidth;
            const uint32_t height = afterUpscaler ? temporalOutputSize.height : workingHeight;
            rt.width = (uint32_t)glm::max(1, (int)(width * def.scale));
            rt.height = (uint32_t)glm::max(1, (int)(height * def.scale));
            const uint32_t pw = rt.width;
            const uint32_t ph = rt.height;
            VkImageCreateInfo imageInfo = {};
            imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
            imageInfo.imageType = VK_IMAGE_TYPE_2D;
            imageInfo.extent.width = pw;
            imageInfo.extent.height = ph;
            imageInfo.extent.depth = 1;
            imageInfo.mipLevels = 1;
            imageInfo.arrayLayers = 1;
            imageInfo.format = outFmt;
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            // 链内的中间附件会被 TAA/GTAO/SSGI/Cloud 等历史机制在 pass 后
            // 拷贝到常驻纹理；显式声明 TRANSFER_SRC，避免在未开启验证层时
            // 看似可用、换驱动后却因 usage 不匹配而读到未定义结果。
            imageInfo.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT |
                              VK_IMAGE_USAGE_SAMPLED_BIT |
                              VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
            imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
            imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            check_vk_result(vkCreateImage(g_Device, &imageInfo, g_Allocator, &rt.image));

            VkMemoryRequirements memReq;
            vkGetImageMemoryRequirements(g_Device, rt.image, &memReq);
            VkMemoryAllocateInfo allocInfo = {};
            allocInfo.sType = VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO;
            allocInfo.allocationSize = memReq.size;
            allocInfo.memoryTypeIndex = FindMemoryType(memReq.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            check_vk_result(vkAllocateMemory(g_Device, &allocInfo, g_Allocator, &rt.memory));
            vkBindImageMemory(g_Device, rt.image, rt.memory, 0);

            VkImageViewCreateInfo viewInfo = {};
            viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
            viewInfo.image = rt.image;
            viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
            viewInfo.format = outFmt;
            viewInfo.subresourceRange.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            viewInfo.subresourceRange.levelCount = 1;
            viewInfo.subresourceRange.layerCount = 1;
            check_vk_result(vkCreateImageView(g_Device, &viewInfo, g_Allocator, &rt.view));

            // 中间 pass render pass：输出中间附件
            VkAttachmentDescription att = {};
            att.format = outFmt;
            att.samples = VK_SAMPLE_COUNT_1_BIT;
            // AMD 等分块架构可能暴露未定义 tile 内容；后续 pass 会采样整个附件，必须先确定性清零。
            att.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
            att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
            att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
            att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
            att.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            att.finalLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkAttachmentReference colorRef = { 0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL };
            VkSubpassDescription subpass = {};
            subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
            subpass.colorAttachmentCount = 1;
            subpass.pColorAttachments = &colorRef;
            VkSubpassDependency dep = {};
            dep.srcSubpass = VK_SUBPASS_EXTERNAL;
            dep.dstSubpass = 0;
            dep.srcStageMask = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT;
            dep.srcAccessMask = VK_ACCESS_SHADER_READ_BIT;
            dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
            dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            VkRenderPassCreateInfo rpInfo = {};
            rpInfo.sType = VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO;
            rpInfo.attachmentCount = 1;
            rpInfo.pAttachments = &att;
            rpInfo.subpassCount = 1;
            rpInfo.pSubpasses = &subpass;
            rpInfo.dependencyCount = 1;
            rpInfo.pDependencies = &dep;
            check_vk_result(vkCreateRenderPass(g_Device, &rpInfo, g_Allocator, &rt.renderPass));

            VkFramebufferCreateInfo fbInfo = {};
            fbInfo.sType = VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO;
            fbInfo.renderPass = rt.renderPass;
            fbInfo.attachmentCount = 1;
            fbInfo.pAttachments = &rt.view;
            fbInfo.width = pw;
            fbInfo.height = ph;
            fbInfo.layers = 1;
            check_vk_result(vkCreateFramebuffer(g_Device, &fbInfo, g_Allocator, &rt.framebuffer));

            uint32_t maxInputs = 8;
            for (const PassInput& input : def.inputs) {
                if (input.slot >= 0) {
                    maxInputs = std::max(maxInputs, static_cast<uint32_t>(input.slot) + 1u);
                }
            }
            rt.quad.Init(rt.renderPass, 0, def.shader.c_str(), maxInputs);
        } else {
            // 末 pass：输出到 final render pass（Execute 每帧传 framebuffer）。
            // 不把工作尺寸写入 runtime；末 pass 可能落到不同尺寸的 swapchain，
            // 因此它的 render area 和 viewport 必须使用 Execute 的输出尺寸。
            rt.usesFinalTarget = true;
            rt.width = 0;
            rt.height = 0;
            uint32_t maxInputs = 8;
            for (const PassInput& input : def.inputs) {
                if (input.slot >= 0) {
                    maxInputs = std::max(maxInputs, static_cast<uint32_t>(input.slot) + 1u);
                }
            }
            rt.quad.Init(m_FinalRenderPass, 0, def.shader.c_str(), maxInputs);
        }
        if (rt.quad.GetPipeline() == VK_NULL_HANDLE) {
            LOGE("[PostProcessChain] Cannot build pass '%s' (%s)", def.name.c_str(), def.shader.c_str());
            Cleanup();
            return false;
        }
    }

    m_Built = true;
    LOGD("[PostProcessChain] built %zu passes (working %ux%u)", n, workingWidth, workingHeight);
    return true;
}

void PostProcessChain::Cleanup()
{
    m_TriangleDebugDisplay.Cleanup();
    if (g_Device == VK_NULL_HANDLE) return;
    for (PassRuntime& rt : m_Runtime) {
        rt.quad.Cleanup();
        if (rt.framebuffer) vkDestroyFramebuffer(g_Device, rt.framebuffer, g_Allocator);
        if (rt.renderPass) vkDestroyRenderPass(g_Device, rt.renderPass, g_Allocator);
        if (rt.view) vkDestroyImageView(g_Device, rt.view, g_Allocator);
        if (rt.image) vkDestroyImage(g_Device, rt.image, g_Allocator);
        if (rt.memory) vkFreeMemory(g_Device, rt.memory, g_Allocator);
        rt = PassRuntime{};
    }
    m_Runtime.clear();
    m_Fsr2.reset();
    m_Nss.reset();
    m_UpscalerScenePath.clear();
    m_FinalRenderPass = VK_NULL_HANDLE;
    m_Built = false;
}

void PostProcessChain::Resize(uint32_t w, uint32_t h)
{
    if (!m_Built || (w == m_Width && h == m_Height)) return;
    // render pass 与尺寸无关；重建中间附件 + framebuffer；quad pipeline 用动态 viewport 无需重建
    VkRenderPass finalRP = m_FinalRenderPass;
    for (PassRuntime& rt : m_Runtime) {
        rt.quad.Cleanup();
        if (rt.framebuffer) vkDestroyFramebuffer(g_Device, rt.framebuffer, g_Allocator);
        if (rt.renderPass) vkDestroyRenderPass(g_Device, rt.renderPass, g_Allocator);
        if (rt.view) vkDestroyImageView(g_Device, rt.view, g_Allocator);
        if (rt.image) vkDestroyImage(g_Device, rt.image, g_Allocator);
        if (rt.memory) vkFreeMemory(g_Device, rt.memory, g_Allocator);
        rt = PassRuntime{};
    }
    m_Built = false;
    Build(w, h, finalRP);
}

VkSampler PostProcessChain::SamplerFor(const PassInput& in)
{
    // 用第一个已初始化 pass 的 quad 的采样器缓存（m_Runtime 现在还保留
    // enable=false 的定义，它们没有初始化 quad，不能再固定取槽 0）。
    for (PassRuntime& rt : m_Runtime) {
        if (rt.quad.GetPipeline() != VK_NULL_HANDLE) {
            return rt.quad.GetOrCreateSampler(ParseFilter(in.filter), ParseWrap(in.wrap));
        }
    }
    return VK_NULL_HANDLE;
}

bool PostProcessChain::ResolveSource(const PassInput& in, const ExternalInputs& ext, PostProcessQuad::InputBinding& out,
                                     size_t currentPassIndex)
{
    out.slot = (uint32_t)in.slot;
    const std::string& s = in.source;
    if (s == "pass:before") {
        // 运行时关闭中间 pass 后，向前寻找最近的有效输出；不能把已禁用
        // pass 的旧/空附件当作输入，否则切换后会出现一帧黑图或残留内容。
        for (size_t p = currentPassIndex; p > 0; --p) {
            const PassRuntime& prev = m_Runtime[p - 1];
            if (prev.passIndex >= m_Passes.size() || !IsPassActive(m_Passes[prev.passIndex])) continue;
            if (prev.ReadView() != VK_NULL_HANDLE) {
                out.view = prev.ReadView();
                out.sampler = SamplerFor(in);
                return true;
            }
        }
        // 首个启用 pass 在前置 pass 被临时禁用时合法回退到 composite；只提示一次，避免每帧刷屏。
        static bool s_loggedBeforeFallback = false;
        if (!s_loggedBeforeFallback) {
            s_loggedBeforeFallback = true;
            LOGW("[PostProcessChain] 'pass:before' 无前序 pass（index=%zu），回退 composite", currentPassIndex);
        }
        out.view = ext.compositeView;
        out.sampler = SamplerFor(in);
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "hardware_rt") {
        out.view = ext.hardwareRayTracingView;
        out.sampler = SamplerFor(in);
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "composite") {
        out.view = ext.compositeView;
        out.sampler = m_Runtime.empty() ? VK_NULL_HANDLE : SamplerFor(in);
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "gbuffer0" || s == "gbuffer") {
        out.view = ext.gbufferView;
        out.sampler = SamplerFor(in);
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "gbuffer1") {
        out.view = ext.gbuffer1View;
        out.sampler = SamplerFor(in);
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "gbuffer2") {
        out.view = ext.gbuffer2View;
        out.sampler = SamplerFor(in);
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "emissive") {
        out.view = ext.gbuffer2View;
        out.sampler = SamplerFor(in);
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "depth") {
        out.view = ext.depthView;
        out.sampler = SamplerFor(in);
        // 几何 render pass 的 depth attachment finalLayout 与 descriptor 必须一致。
        // 不能沿用颜色/普通纹理默认的 SHADER_READ_ONLY_OPTIMAL；否则 GTAO、cloud_view、TAA
        // 采样同一张 D24/D32 深度图时会读到未定义结果，而合成 subpass 仍可能正常。
        out.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "csm") {   // 2026-：CSM 阴影 2D array（gtao 半分辨率体积光）——自定义 shadow sampler
        out.view = ext.csmShadowView;
        out.sampler = ext.csmShadowSampler;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "ssgi_history") {
        out.view = ext.ssgiHistoryView;
        out.sampler = ext.ssgiHistorySampler;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cloud_history") {
        out.view = ext.cloudHistoryView;
        out.sampler = ext.cloudHistorySampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE && out.sampler != VK_NULL_HANDLE;
    }
    if (s == "history") {
        out.view = ext.historyView;
        out.sampler = ext.historySampler;
        return out.view != VK_NULL_HANDLE && out.sampler != VK_NULL_HANDLE;
    }
    if (s == "bluenoise") {
        out.view = BluenoiseView();
        out.sampler = BluenoiseSampler();
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cloud_noise" || s == "cloud_base_shape") {
        // 兼容旧 source 名称；Nubis base shape 的 128³ RGBA 纹理。
        out.view = CloudNoiseView();
        out.sampler = CloudNoiseSampler();
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cloud_details") {
        out.view = CloudDetailNoiseView();
        out.sampler = CloudDetailNoiseSampler();
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cloud_motion") {
        out.view = CloudMotionNoiseView();
        out.sampler = CloudMotionNoiseSampler();
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cloud_high") {
        out.view = CloudHighNoiseView();
        out.sampler = CloudHighNoiseSampler();
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cloud_high_map") {
        out.view = CloudHighMapView();
        out.sampler = CloudHighMapSampler();
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "atmo_transmittance") {
        out.view = ext.atmoTransmittanceView;
        out.sampler = ext.atmoTransmittanceSampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE && out.sampler != VK_NULL_HANDLE;
    }
    if (s == "atmo_scattering") {
        out.view = ext.atmoScatteringView;
        out.sampler = ext.atmoScatteringSampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE && out.sampler != VK_NULL_HANDLE;
    }
    if (s == "skyrt") {
        out.view = ext.skyView;
        out.sampler = ext.skySampler;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "irradiance") {
        const auto* irradiance=g_TexturePool?g_TexturePool->GetEnvironmentIrradiance():nullptr;
        out.view=irradiance?irradiance->imageView:VK_NULL_HANDLE;
        out.sampler=g_TexturePool?g_TexturePool->GetEnvironmentSampler():VK_NULL_HANDLE;
        out.layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view!=VK_NULL_HANDLE&&out.sampler!=VK_NULL_HANDLE;
    }
    if (s == "skybox") {
        out.view=ext.skyboxView;out.sampler=ext.skyboxSampler;
        if((!out.view||!out.sampler)&&g_TexturePool){
            const auto* reflection=g_TexturePool->GetEnvironmentReflectionMap();
            if(reflection){out.view=reflection->imageView;out.sampler=g_TexturePool->GetEnvironmentSampler();}
        }
        out.layout=VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view!=VK_NULL_HANDLE&&out.sampler!=VK_NULL_HANDLE;
    }
    if (s == "ibl") {
        out.view = ext.skyCubeView;
        out.sampler = ext.skyCubeSampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE && out.sampler != VK_NULL_HANDLE;
    }
    if (s == "cloudrt") {
        out.view = ext.cloudView;
        out.sampler = ext.cloudSampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE && out.sampler != VK_NULL_HANDLE;
    }
    if (s == "black" || s == "watertarget") {
        // WaterTargetRT supplies mask, NDC depth and octahedral normal.
        // An absent water target uses the same zero input as optional effects.
        out.view = s == "watertarget" ? ext.waterTargetView : VK_NULL_HANDLE;
        out.sampler = SamplerFor(in);
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        if (!out.view && g_TexturePool) {
            const auto* black = g_TexturePool->GetTexture("black");
            if (!black && g_TexturePool->LoadTexture2D("black", EngineConfig::GetEngineTexturePath("black.png"))) {
                black = g_TexturePool->GetTexture("black");
            }
            if (black) out.view = black->imageView;
        }
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "scene_probe") {
        // 场景反射探针（cubemap，帧尾捕获 → 本帧读到上一帧结果）。
        // 覆盖掩码在颜色 alpha 里（清屏 alpha=0，几何写 1），因此不需要深度附件：
        // 采样端 mix(天空 IBL, 探针, alpha) 即可，省掉一整套深度比对。
        out.view = ext.sceneProbeView;
        out.sampler = ext.sceneProbeSampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE && out.sampler != VK_NULL_HANDLE;
    }
    if (s == "area_tex") {
        EnsureSmaaTextures();
        out.view = s_SmaaAreaView;
        out.sampler = s_SmaaAreaSampler;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "search_tex") {
        EnsureSmaaTextures();
        out.view = s_SmaaSearchView;
        out.sampler = s_SmaaSearchSampler;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cmaa_weight") {
        out.view = ext.cmaaWeightView;
        out.sampler = ext.cmaaWeightSampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "emission" || s == "gbuffer_motion") {
        if((s=="emission")!=IsRgbEmissionBufferActive())return false;
        out.view = ext.gbufferMotionView;
        out.sampler = SamplerFor(in);
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "taa_history") {
        out.view = ext.taaHistoryView;
        out.sampler = ext.taaHistorySampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE;
    }
    if (s == "cmaa_result") {
        out.view = ext.cmaaWeightView;
        out.sampler = ext.cmaaWeightSampler;
        out.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return out.view != VK_NULL_HANDLE;
    }
    if (s.rfind("texture:", 0) == 0) {
        const auto path=ProjectManager::GetInstance().ResolveAssetPath(s.substr(8));
        const auto* texture=g_TexturePool?g_TexturePool->GetTexture("postprocess:"+path):nullptr;
        if (!texture) return false;
        out.view=texture->imageView;out.sampler=SamplerFor(in);
        return out.view!=VK_NULL_HANDLE;
    }
    if (s.rfind("pass:", 0) == 0) {
        std::string target = s.substr(5);
        // 找到具名 pass 在 runtime 中的位置；若其被禁用，则与 pass:before 同语义——
        // 向前回溯最近的启用前驱（直通替换），而不是退回 composite（会跳过中间
        // pass 的合成结果，例如禁用 TAA 后 tonemap 读不到 gtao_apply 的水面合成）。
        size_t anchor = SIZE_MAX;
        for (size_t i = 0; i < m_Runtime.size(); ++i) {
            const PassRuntime& rt = m_Runtime[i];
            if (rt.passIndex < m_Passes.size() && m_Passes[rt.passIndex].name == target) {
                anchor = i;
                break;
            }
        }
        if (anchor != SIZE_MAX) {
            for (size_t p = anchor + 1; p > 0; --p) {
                const PassRuntime& prev = m_Runtime[p - 1];
                if (prev.passIndex >= m_Passes.size() || !IsPassActive(m_Passes[prev.passIndex])) continue;
                if (prev.ReadView() != VK_NULL_HANDLE) {
                    out.view = prev.ReadView();
                    out.sampler = SamplerFor(in);
                    return true;
                }
            }
        }
        LOGW("[PostProcessChain] pass reference '%s' 未找到（被禁用/删除？）→ 回退 composite", s.c_str());
        out.view = ext.compositeView;
        out.sampler = SamplerFor(in);
        return out.view != VK_NULL_HANDLE;
    }
    LOGE("[PostProcessChain] unknown source '%s'", s.c_str());
    return false;
}

void PostProcessChain::Execute(VkCommandBuffer cmd, int outputWidth, int outputHeight,
                               ExternalInputs& ext, VkFramebuffer finalFB)
{
    if (!m_Built) return;
    if (g_ShowTriangleDebug && !UsesHardwareRayTracing() && ext.compositeImage && ext.compositeView && finalFB) {
        if (m_TriangleDebugDisplay.GetPipeline() == VK_NULL_HANDLE) {
            m_TriangleDebugDisplay.Init(m_FinalRenderPass, 0,
                "postprocess/tonemap.frag.spv.triangle_debug_display.spv", 2);
        }
        if (m_TriangleDebugDisplay.GetPipeline() != VK_NULL_HANDLE) {
        // A dedicated display pass avoids every temporal/AA profile and never
        // samples stale intermediate outputs while the normal chain is bypassed.
        PassInput nearest; nearest.filter = "Nearest";
        PostProcessQuad::InputBinding source{0, ext.compositeView, SamplerFor(nearest), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        auto bloom = source; bloom.slot = 1;
        m_TriangleDebugDisplay.SetInputs({source, bloom});
        m_TriangleDebugDisplay.UpdateCameraUBO(ext.cameraUBO);
        VkClearValue clear{}; clear.color.float32[3] = 1.0f;
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = m_FinalRenderPass; begin.framebuffer = finalFB;
        begin.renderArea.extent = {uint32_t(std::max(outputWidth, 1)), uint32_t(std::max(outputHeight, 1))};
        begin.clearValueCount = 1; begin.pClearValues = &clear;
        vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        m_TriangleDebugDisplay.Render(cmd, outputWidth, outputHeight, &ext.pushData);
        vkCmdEndRenderPass(cmd);
        return;
        }
    }
    const float temporalFrame = static_cast<float>(s_PostProcessTemporalFrame++ % 65536u);

    bool usesCloudNoise = false;
    for (const PassDef& pass : m_Passes) {
        if (!IsPassActive(pass)) continue;
        for (const PassInput& input : pass.inputs) {
            if (input.source == "cloud_noise" ||
                input.source == "cloud_base_shape" ||
                input.source == "cloud_details" ||
                input.source == "cloud_motion" ||
                input.source == "cloud_high" ||
                input.source == "cloud_high_map") {
                usesCloudNoise = true;
                break;
            }
        }
        if (usesCloudNoise) break;
    }
    if (usesCloudNoise) EnsureCloudNoise();

    Rendering::Fsr2Raster::Image litFrame;
    VkExtent2D litFrameSize{};
    for (size_t i = 0; i < m_Runtime.size(); i++) {
        PassRuntime& rt = m_Runtime[i];
        const PassDef& def = m_Passes[rt.passIndex];

        if (!IsPassActive(def)) continue;
        if (def.shader == "builtin:fsr2" || def.shader == "builtin:nss") {
            rt.sampledView = VK_NULL_HANDLE;
            if (litFrameSize.width == m_UpscalerRenderSize.width &&
                litFrameSize.height == m_UpscalerRenderSize.height && ext.gbufferMotionImage) {
                const bool nss = def.shader == "builtin:nss";
                Core::VulkanGpuScope timing(cmd, nss ? "pp.nss" : "pp.fsr2");
                const auto scenePath = ProjectManager::GetInstance().GetActiveScenePath();
                const Rendering::Fsr2Raster::Frame frame{litFrame, ext.depthView,
                    {ext.gbufferMotionImage, ext.gbufferMotionView, VK_FORMAT_R16G16_SFLOAT},
                    ext.cameraUBO.view, ext.cameraUBO.proj, ext.rasterJitter,
                    scenePath != m_UpscalerScenePath, GetGameGraphicsOverrides().fsr2Sharpening};
                // The HDR input already contains the scene radiance scaling.
                const auto result = nss ? m_Nss->Record(cmd, frame, 1.0f)
                                        : m_Fsr2->Record(cmd, frame);
                rt.sampledView = result.view;
                m_UpscalerScenePath = scenePath;
            }
            continue;
        }

        // 1) 输入 barrier：本 pass 的所有输入（外部源 + 前方 pass 输出）从写入转片元采样可见
        //    已知输入 image 的来源：
        //      - "composite" → ext.compositeView（合成 pass 已 barrier，但重复 barrier 无害）
        //      - "pass:<name>" → 前方 pass 的 rt.image
        //      - "gbuffer0"/"depth" → ext.gbufferView/ext.depthView（几何 pass 已 barrier）
        //      - "skyrt"/"ibl"/"cloudrt" → 外部天空、skyCube IBL、独立云 RT
        std::vector<VkImage> barrierImages;
        for (const PassInput& in : def.inputs) {
            if (in.source == "composite") {
                // 外部 composite：由调用方在合成 pass 后 barrier（此处跳过）
            } else if (in.source.rfind("pass:", 0) == 0) {
                std::string target = in.source.substr(5);
                for (PassRuntime& prev : m_Runtime) {
                    if (prev.passIndex < m_Passes.size() &&
                        IsPassActive(m_Passes[prev.passIndex]) &&
                        m_Passes[prev.passIndex].name == target &&
                        prev.image != VK_NULL_HANDLE) {
                        barrierImages.push_back(prev.image);
                        break;
                    }
                }
            }
        }
        if (!barrierImages.empty()) {
            std::vector<VkImageMemoryBarrier> barriers;
            for (VkImage img : barrierImages) {
                VkImageMemoryBarrier b = {};
                b.sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER;
                b.oldLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                b.newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
                b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
                b.image = img;
                b.subresourceRange = { VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1 };
                b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
                b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
                barriers.push_back(b);
            }
            vkCmdPipelineBarrier(cmd,
                VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT,
                0, 0, nullptr, 0, nullptr, (uint32_t)barriers.size(), barriers.data());
        }

        // 2) 解析输入 → descriptor
        std::vector<PostProcessQuad::InputBinding> inputs;
        for (const PassInput& in : def.inputs) {
            PostProcessQuad::InputBinding b;
            if (ResolveSource(in, ext, b, i) && b.view != VK_NULL_HANDLE) {
                if (b.sampler == VK_NULL_HANDLE) b.sampler = SamplerFor(in);
                inputs.push_back(b);
            } else {
                static std::set<std::string> s_reportedUnresolved;
                std::string key = std::string(def.name) + "|" + std::to_string(in.slot) + "|" + in.source;
                if (s_reportedUnresolved.insert(key).second) {
                    LOGE("[PostProcessChain] pass '%s' input slot %d source '%s' unresolved",
                        def.name.c_str(), in.slot, in.source.c_str());
                }
            }
        }


        // 3) render pass + 绘制
        VkRenderPass rp = rt.renderPass ? rt.renderPass : m_FinalRenderPass;
        VkFramebuffer fb = rt.framebuffer ? rt.framebuffer : finalFB;
        if (rp == VK_NULL_HANDLE || fb == VK_NULL_HANDLE) {
            LOGW("[PostProcessChain] pass '%s' SKIPPED (rp=%p fb=%p)", def.name.c_str(), (void*)rp, (void*)fb);
            continue;
        }

        // Label only a pass that actually records GPU work. Avoid constructing
        // dynamic labels while diagnostics are disabled.
        std::optional<Core::VulkanGpuScope> gpuTiming;
        if (Core::g_VulkanGpuProfiler.IsRecordingFrame())
            gpuTiming.emplace(cmd, std::string("pp.") + def.name);

        VkRenderPassBeginInfo rpBegin = {};
        rpBegin.sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO;
        rpBegin.renderPass = rp;
        rpBegin.framebuffer = fb;
        const uint32_t pw = rt.usesFinalTarget
            ? static_cast<uint32_t>(std::max(outputWidth, 1))
            : rt.width;
        const uint32_t ph = rt.usesFinalTarget
            ? static_cast<uint32_t>(std::max(outputHeight, 1))
            : rt.height;
        rpBegin.renderArea.offset = { 0, 0 };
        rpBegin.renderArea.extent = { pw, ph };
        rpBegin.clearValueCount = 1;
        VkClearValue clear = {};
        clear.color = { 0.0f, 0.0f, 0.0f, 1.0f };
        rpBegin.pClearValues = &clear;
        vkCmdBeginRenderPass(cmd, &rpBegin, VK_SUBPASS_CONTENTS_INLINE);

        rt.quad.SetInputs(inputs);
        // 写 Camera UBO（每帧每 pass 更新一次）
        rt.quad.UpdateCameraUBO(ext.cameraUBO);
        // Each pass gets the shared temporal index. The world-space caustics
        // bake also needs its own output extent to keep world texel size and
        // camera-origin snapping identical in the later water composite.
        PostProcessQuad::PushData passPush = ext.pushData;
        for (size_t parameter=0;parameter<3;++parameter) passPush.parameters[parameter]=def.parameters[parameter];
        if (def.name == "waterline_lens") {
            passPush.frameInfo = ext.waterlinePlane;
        } else {
            passPush.frameInfo.x = temporalFrame;
        }
        if (def.name == "water_caustics") {
            passPush.frameInfo.y = static_cast<float>(pw);
            passPush.frameInfo.z = static_cast<float>(ph);
        }
        if (def.name == "taa" && passPush.parameters[0].x > 0.5f) {
            passPush.parameters[0].y = 0.5f * ext.rasterJitter.x;
            passPush.parameters[0].z = 0.5f * ext.rasterJitter.y;
        }
        const bool waterComposite = def.shader == "water_composite.frag.spv";
        if (waterComposite || def.shader == "voxel_fog_volume.frag.spv" ||
            def.shader == "voxel_fog_composite.frag.spv") {
            const bool voxelTaa = g_World && IsPassEnabled("taa");
            const glm::vec2 jitter = IsTemporalUpscalerActive() || voxelTaa ? ext.rasterJitter : glm::vec2(0.0f);
            passPush.frameInfo.y = jitter.x;
            passPush.frameInfo.z = jitter.y;
        }
        if (waterComposite) {
            passPush.frameInfo.x = ext.pushData.frameInfo.x;
            const bool gameOutput = this == &g_SwapChain || this == &g_GameChain;
            passPush.frameInfo.w = gameOutput && g_World && IsSimpleVoxelWaterEnabled() ? 1.0f : 0.0f;
        }
        rt.quad.Render(cmd, (int)pw, (int)ph, &passPush);
        vkCmdEndRenderPass(cmd);

        if(m_OverlayHook&&def.name==m_OverlayAfterPass&&rt.image&&rt.view)m_OverlayHook(cmd,rt.view,rt.image,pw,ph,ext);

        //   edges 先在 SHADER_READ_ONLY（render pass finalLayout）采样 → 转 GENERAL（process/apply）→ 转回 READ_ONLY
        if (m_PassHook && def.name == m_HookAfterPass && rt.image != VK_NULL_HANDLE && rt.view != VK_NULL_HANDLE) {
            m_PassHook(cmd, rt.view, rt.image);
        }
        if (IsTemporalUpscalerActive()) {
            litFrame = {rt.image, rt.view, def.outputFormat};
            litFrameSize = {pw, ph};
        }
    }
}

bool PostProcessChain::UsesInput(std::string_view source) const
{
    for (const auto& pass : m_Passes) if (IsPassActive(pass))
        for (const auto& input : pass.inputs) if (input.source == source) return true;
    return false;
}

bool PostProcessChain::UsesHardwareRayTracing() const
{
    return UsesInput("hardware_rt");
}

bool PostProcessChain::SetPassParameter(const std::string& name, size_t index, const glm::vec4& value) {
    if (index >= 3) return false; // Optional static UBO values are immutable after Build.
    for (auto& pass : m_Passes) {
        if (pass.name != name) continue;
        pass.parameters[index] = value;
        pass.parameterCount = std::max(pass.parameterCount, index + 1);
        return true;
    }
    return false;
}
