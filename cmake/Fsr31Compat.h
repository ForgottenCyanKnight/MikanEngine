#pragma once
// The 2.2 and 3.1 SDKs have different ABIs for identically named exports.
// Keep the aliases private to this SDK and its translation unit.
#define ffxGetDeviceVK mikan31GetDeviceVK
#define ffxGetCommandListVK mikan31GetCommandListVK
#define ffxAssertReport mikan31AssertReport
#define ffxAssertSetPrintingCallback mikan31AssertSetPrintingCallback
#define BackendContext_VK Mikan31BackendContextVK
#include <algorithm>
#include <cassert>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <cstdio>
#ifndef _WIN32
#include "Fsr2PortableCompat.h"
inline void wcscpy_s(wchar_t* dest, size_t n, const wchar_t* source) {
    if (n) { std::wcsncpy(dest, source, n-1); dest[n-1] = 0; }
}
inline void strcpy_s(char* dest, size_t n, const char* source) {
    if (n) { std::strncpy(dest, source, n-1); dest[n-1] = 0; }
}
#define sprintf_s std::snprintf
#endif
#define findMemoryTypeIndex mikan31FindMemoryTypeIndex
#define getVKAccessFlagsFromResourceState mikan31GetVKAccessFlagsFromResourceState
#define getVKImageLayoutFromResourceState mikan31GetVKImageLayoutFromResourceState
#define getVKImageUsageFlagsFromResourceUsage mikan31GetVKImageUsageFlagsFromResourceUsage
#define getVKPipelineStageFlagsFromResourceState mikan31GetVKPipelineStageFlagsFromResourceState
