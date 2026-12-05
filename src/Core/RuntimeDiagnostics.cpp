#include "Core/RuntimeDiagnostics.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string_view>

namespace Core {
namespace {
std::atomic<bool> enabled{false};
std::atomic<uint64_t> deviceIdleCalls{0}, swapchainRebuilds{0};
std::mutex snapshotMutex;
RuntimeDiagnosticsSnapshot snapshot;
std::array<DiagnosticTiming, 32> workingCpu;
uint32_t workingCpuCount = 0;
using Clock=std::chrono::steady_clock;
Clock::time_point gpuReadbackTime{};

void CopyTiming(DiagnosticTiming& destination, const char* name, double milliseconds) {
    destination = {};
    if (name) std::memcpy(destination.name, name,
        std::min(std::strlen(name), sizeof(destination.name) - 1));
    destination.milliseconds = milliseconds;
}

bool IsPanelCpuTiming(std::string_view name) {
    return name.starts_with("cpu.") || name.starts_with("swapchain.") ||
           name.starts_with("ui.") || name == "raster.voxel_cull" || name == "raster.voxel_record";
}
}

void SetRuntimeDiagnosticsEnabled(bool value) {
    std::lock_guard lock(snapshotMutex);
    if (enabled.load(std::memory_order_relaxed) == value) return;
    // Start each opt-in session with fresh timing samples. Process-wide event
    // counters deliberately survive toggles so repeated rebuilds stay visible.
    snapshot = {};
    workingCpu = {};
    workingCpuCount = 0;
    gpuReadbackTime = {};
    enabled.store(value, std::memory_order_release);
}

bool RuntimeDiagnosticsEnabled() {
    return enabled.load(std::memory_order_relaxed);
}

RuntimeDiagnosticsSnapshot GetRuntimeDiagnosticsSnapshot() {
    std::lock_guard lock(snapshotMutex);
    auto result = snapshot;
    result.enabled = enabled.load(std::memory_order_relaxed);
    result.deviceIdleCalls = deviceIdleCalls.load(std::memory_order_relaxed);
    result.swapchainRebuilds = swapchainRebuilds.load(std::memory_order_relaxed);
    if (gpuReadbackTime != Clock::time_point{})
        result.gpuReadbackAgeMs=std::chrono::duration<double,std::milli>(Clock::now()-gpuReadbackTime).count();
    return result;
}

void RecordRuntimeCpuStage(const char* name, double milliseconds) {
    if (!RuntimeDiagnosticsEnabled() || !name || !std::isfinite(milliseconds) || milliseconds < 0) return;
    std::lock_guard lock(snapshotMutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    for (uint32_t i = 0; i < workingCpuCount; ++i) {
        if (std::strncmp(workingCpu[i].name, name, sizeof(workingCpu[i].name) - 1) == 0) {
            workingCpu[i].milliseconds += milliseconds;
            return;
        }
    }
    if (workingCpuCount < workingCpu.size()) {
        CopyTiming(workingCpu[workingCpuCount++], name, milliseconds);
    } else if (IsPanelCpuTiming(name)) {
        // Keep the visible frame timings when detailed streaming and mesh
        // scopes have already filled the bounded diagnostic snapshot.
        const auto replace = std::find_if(workingCpu.rbegin(), workingCpu.rend(), [](const auto& entry) {
            return !IsPanelCpuTiming(entry.name);
        });
        if (replace != workingCpu.rend()) CopyTiming(*replace, name, milliseconds);
    }
}

void PublishRuntimeCpuFrame(double frameMs, double updateMs, double renderWallMs, double presentMs) {
    if (!RuntimeDiagnosticsEnabled()) return;
    std::lock_guard lock(snapshotMutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    ++snapshot.cpuFrames;
    snapshot.frameMs = frameMs;
    snapshot.updateMs = updateMs;
    snapshot.renderWallMs = renderWallMs;
    snapshot.presentMs = presentMs;
    snapshot.cpu = workingCpu;
    snapshot.cpuCount = workingCpuCount;
    workingCpu = {};
    workingCpuCount = 0;
}

void PublishRuntimeGpuFrame(uint64_t serial, const DiagnosticTiming* timings, size_t count, bool supported,
    uint32_t sampleIntervalFrames) {
    if (!RuntimeDiagnosticsEnabled()) return;
    std::lock_guard lock(snapshotMutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    // GPU readback belongs to an older submitted frame; CPU publication must
    // not clear it while waiting for the next asynchronous sample.
    snapshot.gpuSerial = serial;
    snapshot.gpuSupported = supported;
    snapshot.gpuSampleIntervalFrames = sampleIntervalFrames;
    gpuReadbackTime = supported && timings && count ? Clock::now() : Clock::time_point{};
    snapshot.gpu = {};
    snapshot.gpuCount = timings ? static_cast<uint32_t>(std::min(count, snapshot.gpu.size())) : 0;
    for (uint32_t i = 0; i < snapshot.gpuCount; ++i)
        CopyTiming(snapshot.gpu[i], timings[i].name, timings[i].milliseconds);
}

void RecordRuntimeRenderSizes(uint32_t gameWidth, uint32_t gameHeight, uint32_t postWidth, uint32_t postHeight) {
    if (!RuntimeDiagnosticsEnabled()) return;
    std::lock_guard lock(snapshotMutex);
    if (!enabled.load(std::memory_order_relaxed)) return;
    snapshot.gameWidth = gameWidth;
    snapshot.gameHeight = gameHeight;
    snapshot.postWidth = postWidth;
    snapshot.postHeight = postHeight;
}

void RecordRuntimeDeviceIdle() {
    deviceIdleCalls.fetch_add(1, std::memory_order_relaxed);
}

void RecordRuntimeSwapchainRebuild() {
    swapchainRebuilds.fetch_add(1, std::memory_order_relaxed);
}
}
