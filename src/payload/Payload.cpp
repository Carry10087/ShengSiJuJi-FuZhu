#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include "..\common\Protocol.h"

static SSJJControlBlock* g_ctl = nullptr;
static HANDLE g_map = nullptr;
static LONG g_lastFlags = -1;
static bool g_espApplied = false;

struct MonoApi {
    void* (__cdecl *image_loaded)(const char* name);
    void* (__cdecl *image_rva_map)(void* image, uint32_t rva);
};

struct MemBytePatch {
    uint32_t rva;
    unsigned char orig;
    unsigned char patched;
    const wchar_t* name;
};

static const MemBytePatch kPatches[] = {
    {0x19628, 0x03, 0x17, L"Player.Add IsVisiable"},
    {0x1962F, 0x04, 0x17, L"Player.Add IsNear"},
    {0x19636, 0x05, 0x16, L"Player.Add Particle"},
    {0x19660, 0x03, 0x17, L"Player.Replace IsVisiable"},
    {0x19667, 0x04, 0x17, L"Player.Replace IsNear"},
    {0x1966E, 0x05, 0x16, L"Player.Replace Particle"},
    {0x222C0, 0x03, 0x17, L"Scene.Add IsVisiable"},
    {0x222C7, 0x04, 0x17, L"Scene.Add IsNear"},
    {0x222CE, 0x05, 0x16, L"Scene.Add Particle"},
    {0x222F8, 0x03, 0x17, L"Scene.Replace IsVisiable"},
    {0x222FF, 0x04, 0x17, L"Scene.Replace IsNear"},
    {0x22306, 0x05, 0x16, L"Scene.Replace Particle"},
};

static void SetText(wchar_t* dst, size_t cch, const wchar_t* src) {
    if (!dst || !cch) return;
    lstrcpynW(dst, src ? src : L"", (int)cch);
}

static void Log(const wchar_t* fmt, ...) {
    if (!g_ctl) return;
    wchar_t buf[1024]{};
    va_list ap;
    va_start(ap, fmt);
    _vsnwprintf(buf, 1023, fmt, ap);
    va_end(ap);
    SetText(g_ctl->lastLog, 2048, buf);
    InterlockedIncrement(&g_ctl->logSeq);
}

static bool ResolveMono(MonoApi& api) {
    HMODULE mono = GetModuleHandleW(L"mono-2.0-bdwgc.dll");
    if (!mono) mono = GetModuleHandleW(L"mono.dll");
    if (!mono) {
        Log(L"未找到 mono 模块");
        return false;
    }
    api.image_loaded = (decltype(api.image_loaded))GetProcAddress(mono, "mono_image_loaded");
    api.image_rva_map = (decltype(api.image_rva_map))GetProcAddress(mono, "mono_image_rva_map");
    if (!api.image_loaded || !api.image_rva_map) {
        Log(L"Mono API 不完整 image_loaded=%p image_rva_map=%p", api.image_loaded, api.image_rva_map);
        return false;
    }
    return true;
}

static void* GetEntitasImage(MonoApi& api) {
    void* img = api.image_loaded("SSJJEntitas_Library");
    if (!img) img = api.image_loaded("SSJJEntitas_Library.dll");
    return img;
}

static bool WriteByte(void* addr, unsigned char value) {
    DWORD oldProtect = 0;
    if (!VirtualProtect(addr, 1, PAGE_EXECUTE_READWRITE, &oldProtect)) return false;
    *(volatile unsigned char*)addr = value;
    FlushInstructionCache(GetCurrentProcess(), addr, 1);
    DWORD temp = 0;
    VirtualProtect(addr, 1, oldProtect, &temp);
    return true;
}

static bool ApplyEspPatch(bool enable) {
    MonoApi api{};
    if (!ResolveMono(api)) {
        if (g_ctl) InterlockedExchange(&g_ctl->patchState, SSJJ_PATCH_ERROR);
        return false;
    }
    void* img = GetEntitasImage(api);
    if (!img) {
        Log(L"未找到 SSJJEntitas_Library 镜像，可能还没进战斗");
        if (g_ctl) InterlockedExchange(&g_ctl->patchState, SSJJ_PATCH_ERROR);
        return false;
    }

    int ok = 0, already = 0, failed = 0;
    for (auto& p : kPatches) {
        void* addr = api.image_rva_map(img, p.rva);
        if (!addr) { failed++; Log(L"RVA 映射失败 0x%X %s", p.rva, p.name); continue; }
        unsigned char cur = *(volatile unsigned char*)addr;
        unsigned char want = enable ? p.patched : p.orig;
        unsigned char other = enable ? p.orig : p.patched;
        if (cur == want) { already++; continue; }
        if (cur != other) {
            failed++;
            Log(L"字节不匹配 0x%X 当前=0x%02X 期望=0x%02X/%02X", p.rva, cur, want, other);
            continue;
        }
        if (WriteByte(addr, want)) ok++; else failed++;
    }

    if (failed == 0) {
        InterlockedExchange(&g_ctl->patchState, enable ? SSJJ_PATCH_APPLIED : SSJJ_PATCH_REMOVED);
        SetText(g_ctl->status, 256, enable ? L"透视内存补丁已开启" : L"透视内存补丁已关闭");
        Log(enable ? L"透视开启：内存 IL 补丁 OK，修改=%d 已有=%d" : L"透视关闭：内存 IL 已恢复，修改=%d 已有=%d", ok, already);
        g_espApplied = enable;
        return true;
    }

    InterlockedExchange(&g_ctl->patchState, ok > 0 ? SSJJ_PATCH_PARTIAL : SSJJ_PATCH_ERROR);
    Log(L"透视补丁部分失败：修改=%d 已有=%d 失败=%d", ok, already, failed);
    g_espApplied = enable && ok > 0;
    return ok > 0;
}

static bool InitControl() {
    wchar_t name[128]{};
    SSJJMakeMapName(GetCurrentProcessId(), name, 128);
    g_map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!g_map) {
        g_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SSJJControlBlock), name);
    }
    if (!g_map) return false;
    g_ctl = (SSJJControlBlock*)MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SSJJControlBlock));
    if (!g_ctl) return false;
    if (g_ctl->magic != SSJJ_TOOL_MAGIC) {
        ZeroMemory(g_ctl, sizeof(*g_ctl));
        g_ctl->magic = SSJJ_TOOL_MAGIC;
        g_ctl->version = SSJJ_TOOL_VERSION;
        g_ctl->targetPid = GetCurrentProcessId();
    }
    InterlockedExchange(&g_ctl->injected, 1);
    SetText(g_ctl->status, 256, L"payload 已注入，等待开关");
    Log(L"payload 初始化完成 pid=%lu", GetCurrentProcessId());
    return true;
}

DWORD WINAPI Worker(LPVOID) {
    Sleep(800);
    if (!InitControl()) return 0;
    while (true) {
        LONG flags = g_ctl->flags;
        InterlockedIncrement(&g_ctl->heartbeat);
        if (flags & SSJJ_FLAG_EXIT) break;
        bool esp = (flags & SSJJ_FLAG_ESP) != 0;
        if (flags != g_lastFlags) {
            g_lastFlags = flags;
            if ((flags & SSJJ_FLAG_LOG) != 0) Log(L"开关变化 flags=0x%08X", (unsigned)flags);
        }
        if (esp != g_espApplied) ApplyEspPatch(esp);
        Sleep(250);
    }
    if (g_espApplied) ApplyEspPatch(false);
    SetText(g_ctl->status, 256, L"payload 已退出");
    return 0;
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        HANDLE th = CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr);
        if (th) CloseHandle(th);
    }
    return TRUE;
}
