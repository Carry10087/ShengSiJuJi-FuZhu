#pragma once
#include <windows.h>
#include <stdint.h>

#define SSJJ_TOOL_MAGIC 0x4A4A5353u
#define SSJJ_TOOL_VERSION 1u

#define SSJJ_FLAG_ESP  0x00000001u
#define SSJJ_FLAG_LOG  0x00000002u
#define SSJJ_FLAG_EXIT 0x80000000u

#define SSJJ_PATCH_NONE     0
#define SSJJ_PATCH_APPLIED  1
#define SSJJ_PATCH_REMOVED  2
#define SSJJ_PATCH_PARTIAL  3
#define SSJJ_PATCH_ERROR   -1

struct SSJJControlBlock {
    uint32_t magic;
    uint32_t version;
    volatile LONG flags;
    uint32_t injectorPid;
    uint32_t targetPid;
    volatile LONG injected;
    volatile LONG patchState;
    volatile LONG lastError;
    volatile LONG heartbeat;
    volatile LONG logSeq;
    wchar_t status[256];
    wchar_t lastLog[2048];
};

inline void SSJJMakeMapName(DWORD pid, wchar_t* out, size_t cch) {
    wsprintfW(out, L"Local\\SSJJTool_Control_%lu", (unsigned long)pid);
}
