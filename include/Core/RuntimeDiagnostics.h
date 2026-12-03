#pragma once
#include "Platform/Export.h"
#include <array>
#include <cstddef>
#include <cstdint>

namespace Core {
struct DiagnosticTiming { char name[64]{}; double milliseconds=0; };
struct RuntimeDiagnosticsSnapshot {
    bool enabled=false, gpuSupported=false;
    uint64_t cpuFrames=0, gpuSerial=0;
    // Age since CPU readback of the latest GPU sample, not GPU execution age.
    double gpuReadbackAgeMs=-1;
    uint32_t gpuSampleIntervalFrames=0;
    double frameMs=0, updateMs=0, renderWallMs=0, presentMs=0;
    std::array<DiagnosticTiming,32> cpu{};
    std::array<DiagnosticTiming,64> gpu{};
    uint32_t cpuCount=0,gpuCount=0;
    uint32_t gameWidth=0,gameHeight=0,postWidth=0,postHeight=0;
    uint64_t deviceIdleCalls=0,swapchainRebuilds=0;
};
// Opt-in, main-frame snapshots. Timings are nested wall-time scopes; CPU waits
// must not be reported as CPU computation. GPU samples arrive asynchronously.
MIKAN_API void SetRuntimeDiagnosticsEnabled(bool enabled);
MIKAN_API bool RuntimeDiagnosticsEnabled();
MIKAN_API RuntimeDiagnosticsSnapshot GetRuntimeDiagnosticsSnapshot();
MIKAN_API void RecordRuntimeCpuStage(const char* name,double milliseconds);
MIKAN_API void PublishRuntimeCpuFrame(double frameMs,double updateMs,double renderWallMs,double presentMs);
MIKAN_API void PublishRuntimeGpuFrame(uint64_t serial,const DiagnosticTiming* timings,size_t count,bool supported,
    uint32_t sampleIntervalFrames=1);
MIKAN_API void RecordRuntimeRenderSizes(uint32_t gameWidth,uint32_t gameHeight,uint32_t postWidth,uint32_t postHeight);
MIKAN_API void RecordRuntimeDeviceIdle();
MIKAN_API void RecordRuntimeSwapchainRebuild();
}
