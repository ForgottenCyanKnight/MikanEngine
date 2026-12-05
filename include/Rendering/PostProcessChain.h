#pragma once
#include "Platform/Export.h"
#include "Rendering/PostProcessQuad.h"
#include "Rendering/Denoising/Fsr2Raster.h"
#include "Rendering/Denoising/NssRaster.h"

#include <vulkan/vulkan.h>
#include <string>
#include <string_view>
#include <vector>
#include <functional>

// 配置驱动的后处理链（参考 FMDS Shadercfg.json 的 pipline_sets / material 组合思想）：
//  - 每个 pass 0-8 个纹理槽（binding 0..7），槽位可引用：
    //      "composite"（合成中间附件）/ "pass:<name>"（前方任意 pass 输出）/ "gbuffer0"/"depth"/"skyrt"/"ibl"/"irradiance"/"skybox"/"cloudrt"
//  - 每输入槽独立 sampler 过滤配置（filter + wrap，类似 material samplerStates）
//  - 链末 pass 输出到调用方提供的 final target（显示附件 / swapchain）
//  - 数据流（跨 pass 引用）由 JSON 声明，代码不写死——前后 pass 任意指向
class MIKAN_API PostProcessChain {
public:
    struct PassInput {
        int slot = 0;
        std::string source;             // "composite" | "pass:<name>" | "gbuffer0" | "depth" | "skyrt" | "ibl" | "irradiance" | "skybox" | "cloudrt"
        std::string filter = "Linear";  // "Linear" | "Nearest"
        std::string wrap = "Clamp";     // "Clamp" | "Repeat" | "Mirrored"
    };
    struct PassDef {
        std::string name;
        std::string shader;             // frag shader 名（如 "filter.frag.spv"）
        // 输出格式（仅中间 pass 生效；末 pass 输出到显示附件，格式由 m_FinalRenderPass 决定）。
        // JSON "format": "rgba16f"(默认) | "rgba8" | "r8" | "r16" | "r11g11b10" | "rg16f"
        VkFormat outputFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
        float scale = 1.0f;
        bool enabled = true;
        std::string before;
        std::string group;              // 模块组（JSON "group"）：bloom/taa/aa.smaa 等，开关单位
        std::vector<PassInput> inputs;
        // Three push vec4s followed by up to eight optional static UBO vec4s.
        glm::vec4 parameters[11] = {};
        size_t parameterCount=0;
    };

    // 从 JSON 加载链定义（如 engine/postprocess_chain.json）。
    // 同一配置因窗口重建而重新加载时可保留运行时开关；切换 profile 时关闭该选项，
    // 让新配置中的 enable 值生效。
    bool LoadFromJson(const std::string& path, bool preserveRuntimeStates = true);
    ~PostProcessChain();

    // 构建：workingWidth/workingHeight 是链内的工作分辨率。
    // 每个非末 pass 按该分辨率和自身 scale 创建中间附件；链末 pass 只绑定
    // finalRenderPass，实际输出尺寸由 Execute 的 outputWidth/outputHeight 决定。
    // 这样可以让 G-Buffer/后处理保持内部 1080p，同时把最后一个 pass 输出到
    // 与窗口或 swapchain 一致的尺寸。
    bool Build(uint32_t workingWidth, uint32_t workingHeight, VkRenderPass finalRenderPass);
    void ConfigureUpscaler(bool fsr2, bool nss, VkExtent2D renderSize, VkExtent2D outputSize);
    bool IsFsr2Active() const { return m_Fsr2 != nullptr; }
    bool IsNssActive() const { return m_Nss != nullptr; }
    bool IsTemporalUpscalerActive() const { return IsFsr2Active() || IsNssActive(); }
    glm::vec2 UpscalerJitter(uint32_t index) const;
    void ResetUpscalerHistory();

    void Cleanup();
    void Resize(uint32_t w, uint32_t h);

    struct ExternalInputs {
        VkImageView hardwareRayTracingView = VK_NULL_HANDLE;
        VkImage compositeImage = VK_NULL_HANDLE; // Explicit handle for debug sampling layout transitions.
        VkImageView compositeView = VK_NULL_HANDLE;  // 合成中间附件（链入口）
        VkImageView gbufferView = VK_NULL_HANDLE;
        VkImageView gbuffer1View = VK_NULL_HANDLE;
        VkImageView gbuffer2View = VK_NULL_HANDLE;
        VkImageView depthView = VK_NULL_HANDLE;
        VkImageView skyView = VK_NULL_HANDLE;
        VkSampler skySampler = VK_NULL_HANDLE;
        VkImageView skyCubeView = VK_NULL_HANDLE;  // IBL sky cube（已包含体积云）
        VkSampler skyCubeSampler = VK_NULL_HANDLE;
        VkImageView cloudView = VK_NULL_HANDLE;  // 独立低分辨率云全景 RT（RGB=散射，A=透射率）
        VkSampler cloudSampler = VK_NULL_HANDLE;
        VkImageView atmoTransmittanceView = VK_NULL_HANDLE;  // 物理太阳透射率 LUT
        VkSampler atmoTransmittanceSampler = VK_NULL_HANDLE;
        VkImageView atmoScatteringView = VK_NULL_HANDLE;     // Bruneton 3D 散射 LUT（云层环境入射光）
        VkSampler atmoScatteringSampler = VK_NULL_HANDLE;
        VkImageView areaTexView = VK_NULL_HANDLE;
        VkSampler areaTexSampler = VK_NULL_HANDLE;
        VkImageView searchTexView = VK_NULL_HANDLE;
        VkSampler searchTexSampler = VK_NULL_HANDLE;
        VkImageView cmaaWeightView = VK_NULL_HANDLE;
        VkSampler cmaaWeightSampler = VK_NULL_HANDLE;
        PostProcessQuad::PushData pushData = {};
        PostProcessQuad::CameraUBO cameraUBO = {};  // 完整相机 UBO（所有后处理 shader 共享）
        VkImageView historyView = VK_NULL_HANDLE;  // 时序 GTAO 历史（半分辨率 RGBA8：AO/体积光/Godray）
        VkSampler historySampler = VK_NULL_HANDLE;
        VkImageView taaHistoryView = VK_NULL_HANDLE;
        VkSampler taaHistorySampler = VK_NULL_HANDLE;
        // MRT3: RG16F motion normally, or RGBA16F raw linear RGB emission
        // for the explicit rgbEmissionBuffer profile (input="emission").
        VkImageView gbufferMotionView = VK_NULL_HANDLE;
        VkImage gbufferMotionImage = VK_NULL_HANDLE;
        glm::vec2 rasterJitter{0.0f};
        VkImageView csmShadowView = VK_NULL_HANDLE;       // 2026-：CSM 阴影 2D array（gtao 半分辨率体积光采样）
        VkSampler csmShadowSampler = VK_NULL_HANDLE;     // 硬件 shadow sampler（compareOp=LESS）
        VkImageView ssgiHistoryView = VK_NULL_HANDLE;     // 2026-：SSGI 历史（半分辨率 RGBA8，跨帧累积降噪）
        VkSampler ssgiHistorySampler = VK_NULL_HANDLE;
        VkImageView cloudHistoryView = VK_NULL_HANDLE;
        VkSampler cloudHistorySampler = VK_NULL_HANDLE;
        VkImageView waterTargetView = VK_NULL_HANDLE;  // WaterTargetRT（水类型/线性视距/八面体法线）
        // Camera-near waterline proxy plane: xyz points toward air, w is the
        // signed camera distance to the local water surface. Large |w| disables it.
        glm::vec4 waterlinePlane = glm::vec4(0.0f, 1.0f, 0.0f, 1e6f);
        // 场景反射探针（cubemap）：帧尾捕获、读上一帧；alpha = 场景覆盖掩码
        VkImageView sceneProbeView = VK_NULL_HANDLE;
        VkSampler sceneProbeSampler = VK_NULL_HANDLE;
        // Unfiltered environment sky/reflection; separate from GGX IBL mips.
        VkImageView skyboxView = VK_NULL_HANDLE;
        VkSampler skyboxSampler = VK_NULL_HANDLE;
    };

    // 每帧执行链：逐 pass（输入 barrier → render pass → quad 绘制）。
    // outputWidth/outputHeight 只用于链末 pass；中间 pass 使用 Build 时的工作尺寸。
    // finalFB：链末 pass 的输出 framebuffer（显示附件或 swapchain per-image framebuffer）。
    void Execute(VkCommandBuffer cmd, int outputWidth, int outputHeight,
                 ExternalInputs& ext, VkFramebuffer finalFB);

    // 传入其 view + image）。CMAA2 compute 用它"在 tonemap 之后"原地修改 tonemap 输出（官方语义，无 result 图）
    using PassHookFn = std::function<void(VkCommandBuffer, VkImageView, VkImage)>;
    void SetPassHook(const std::string& afterPass, PassHookFn fn) { m_HookAfterPass = afterPass; m_PassHook = std::move(fn); }

    // Updates animated effect parameters without rebuilding images or pipelines.
    bool SetPassParameter(const std::string& name, size_t index, const glm::vec4& value);
    using OverlayHookFn=std::function<void(VkCommandBuffer,VkImageView,VkImage,uint32_t,uint32_t,const ExternalInputs&)>;
    void SetPassOverlayHook(const std::string& afterPass,OverlayHookFn hook){m_OverlayAfterPass=afterPass;m_OverlayHook=std::move(hook);}
    bool IsPassEnabled(const std::string& name) const;

    // ===== 模块组 / AA 槽位（2026-09-26）=====
    // JSON: pass 加可选 "group": "bloom"；顶层可选
    // "aaProfiles": { "fxaa": ["fxaa"], "smaa": ["smaa_edge", ...], ... }。
    // 开关单位 = 组；AA 是互斥槽（选一个 profile，组内启用、其余 AA pass 禁用）。
    bool SetGroupEnabled(const std::string& group, bool enabled);
    bool IsGroupEnabled(const std::string& group) const;
    std::vector<std::string> GetGroups() const;
    const std::vector<std::pair<std::string, std::vector<std::string>>>& GetAaProfiles() const { return m_AaProfiles; }
    const std::string& GetAaProfile() const { return m_AaProfile; }
    bool SetAaProfile(const std::string& profileName);

    // 运行时切换 pass。定义始终保留在 m_Passes 中；调用方在下一安全帧
    // 通过 Build 重建链，以便启用/禁用末端 pass 时重新选择 final render pass。
    // 返回 true 表示找到该 pass 且状态确实发生变化。
    bool SetPassEnabled(const std::string& name, bool enabled);

    bool IsBuilt() const { return m_Built; }
    uint32_t GetWorkingWidth() const { return m_Width; }
    uint32_t GetWorkingHeight() const { return m_Height; }
    bool UsesInput(std::string_view source) const;
    bool UsesHardwareRayTracing() const;
    bool UsesDirectRayTracingLighting() const { return m_DirectRayTracingLighting; }
    // Project deferred lighting may explicitly replace the native lighting draw.
    // Retain the native path until a valid replacement chain has been built.
    bool NeedsNativeLighting() const { return !m_Built || m_Runtime.empty() || m_NativeLighting; }
    bool UsesRenderResolution() const { return m_UseRenderResolution; }
    const std::vector<PassDef>& GetPasses() const { return m_Passes; }
    int GetPassCount() const { return (int)m_Runtime.size(); }
    int GetEnabledPassCount() const;
    VkImage GetPassOutputImage(const std::string& passName) const;
    // pass 中间附件的视图（管线预览窗口采样用；末 pass 输出到显示附件，返回空）
    VkImageView GetPassOutputView(const std::string& passName) const;

private:
    bool IsPassActive(const PassDef& pass) const {
        if (pass.shader == "builtin:fsr2") return pass.enabled && IsFsr2Active();
        if (pass.shader == "builtin:nss") return pass.enabled && IsNssActive();
        if (IsTemporalUpscalerActive() && (pass.name == "taa" || pass.name == "fxaa" ||
            pass.group.starts_with("aa."))) return false;
        return pass.enabled;
    }
    struct PassRuntime {
        size_t passIndex = 0;            // 指向 m_Passes[passIndex]（不复制 PassDef——本环境 string/vector 拷贝入 PassRuntime 崩溃，已定位）
        VkRenderPass renderPass = VK_NULL_HANDLE;   // 中间 pass 输出（末 pass 用调用方 final render pass）
        VkFramebuffer framebuffer = VK_NULL_HANDLE; // 中间附件 framebuffer（末 pass 用调用方 final framebuffer）
        VkImage image = VK_NULL_HANDLE;             // 中间附件（末 pass 无）
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkImageView sampledView = VK_NULL_HANDLE; // Output owned by a built-in pass.
        VkImageView ReadView() const { return sampledView ? sampledView : view; }
        uint32_t width = 0, height = 0;
        bool usesFinalTarget = false;
        PostProcessQuad quad;
    };

    bool ResolveSource(const PassInput& in, const ExternalInputs& ext, PostProcessQuad::InputBinding& out,
                       size_t currentPassIndex = 0);
    VkSampler SamplerFor(const PassInput& in);

    std::vector<PassDef> m_Passes;
    bool m_DirectRayTracingLighting = false;
    bool m_NativeLighting = true;
    bool m_UseRenderResolution = false;
    std::vector<PassRuntime> m_Runtime;
    std::unique_ptr<Rendering::Fsr2Raster> m_Fsr2;
    std::unique_ptr<Rendering::NssRaster> m_Nss;
    bool m_Fsr2Requested = false, m_NssRequested = false;
    VkExtent2D m_UpscalerRenderSize{}, m_UpscalerOutputSize{};
    std::string m_UpscalerScenePath;
    PostProcessQuad m_TriangleDebugDisplay;
    // AA 互斥槽位（顶层 "aaProfiles": { name: [pass...] }）+ 当前选中项（空 = JSON 默认）
    std::vector<std::pair<std::string, std::vector<std::string>>> m_AaProfiles;
    std::string m_AaProfile;
    VkRenderPass m_FinalRenderPass = VK_NULL_HANDLE;
    uint32_t m_Width = 0, m_Height = 0;
    bool m_Built = false;
    std::string m_HookAfterPass;
    PassHookFn m_PassHook;
    std::string m_OverlayAfterPass;OverlayHookFn m_OverlayHook;
};
