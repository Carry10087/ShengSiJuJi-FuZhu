#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>
#include "..\common\Protocol.h"

static SSJJControlBlock* g_ctl = nullptr;
static HANDLE g_map = nullptr;
static LONG g_lastFlags = -1;
static bool g_espApplied = false;
static bool g_diagDumped = false;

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
    if (!mono) { Log(L"未找到 mono 模块"); return false; }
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
    if (!ResolveMono(api)) { if (g_ctl) InterlockedExchange(&g_ctl->patchState, SSJJ_PATCH_ERROR); return false; }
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

struct MonoDiagApi {
    void* (__cdecl *domain_get)();
    void (__cdecl *domain_assembly_foreach)(void*, void(__cdecl *)(void*, void*), void*);
    void* (__cdecl *assembly_get_image)(void*);
    const char* (__cdecl *image_get_name)(void*);
    const char* (__cdecl *image_get_filename)(void*);
    const void* (__cdecl *image_get_table_info)(void*, int);
    int (__cdecl *table_info_get_rows)(const void*);
    void (__cdecl *metadata_decode_row)(const void*, int, uint32_t*, int);
    const char* (__cdecl *metadata_string_heap)(void*, uint32_t);
    void* (__cdecl *get_method)(void*, uint32_t, void*);
    char* (__cdecl *method_full_name)(void*, int);
    void (__cdecl *mono_free)(void*);
};

static bool ResolveDiagMono(MonoDiagApi& api) {
    HMODULE mono = GetModuleHandleW(L"mono-2.0-bdwgc.dll");
    if (!mono) mono = GetModuleHandleW(L"mono.dll");
    if (!mono) return false;
    api.domain_get = (decltype(api.domain_get))GetProcAddress(mono, "mono_domain_get");
    api.domain_assembly_foreach = (decltype(api.domain_assembly_foreach))GetProcAddress(mono, "mono_domain_assembly_foreach");
    api.assembly_get_image = (decltype(api.assembly_get_image))GetProcAddress(mono, "mono_assembly_get_image");
    api.image_get_name = (decltype(api.image_get_name))GetProcAddress(mono, "mono_image_get_name");
    api.image_get_filename = (decltype(api.image_get_filename))GetProcAddress(mono, "mono_image_get_filename");
    api.image_get_table_info = (decltype(api.image_get_table_info))GetProcAddress(mono, "mono_image_get_table_info");
    api.table_info_get_rows = (decltype(api.table_info_get_rows))GetProcAddress(mono, "mono_table_info_get_rows");
    api.metadata_decode_row = (decltype(api.metadata_decode_row))GetProcAddress(mono, "mono_metadata_decode_row");
    api.metadata_string_heap = (decltype(api.metadata_string_heap))GetProcAddress(mono, "mono_metadata_string_heap");
    api.get_method = (decltype(api.get_method))GetProcAddress(mono, "mono_get_method");
    api.method_full_name = (decltype(api.method_full_name))GetProcAddress(mono, "mono_method_full_name");
    api.mono_free = (decltype(api.mono_free))GetProcAddress(mono, "mono_free");
    return api.domain_get && api.domain_assembly_foreach && api.assembly_get_image && api.image_get_name &&
        api.image_get_table_info && api.table_info_get_rows && api.metadata_decode_row && api.metadata_string_heap;
}

static bool ContainsI(const char* s, const char* term) {
    if (!s || !term) return false;
    size_t n = lstrlenA(s), m = lstrlenA(term);
    if (!m || n < m) return false;
    for (size_t i = 0; i + m <= n; ++i) {
        size_t j = 0;
        for (; j < m; ++j) {
            char a = s[i+j], b = term[j];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (j == m) return true;
    }
    return false;
}

static bool IsCandidateName(const char* full) {
    static const char* terms[] = {"wall","through","visible","visiable","occl","ray","trace","sight","camera","render","renderer","material","shader","ztest","depth","outline","alpha","hide","show","player","enemy","skinned","mesh","cull","mask","lod"};
    for (auto t : terms) if (ContainsI(full, t)) return true;
    return false;
}

struct DiagCtx { MonoDiagApi* api; FILE* cand; FILE* all; int imageCount; int candidateCount; int allCount; };

static void WriteCandidateMethod(DiagCtx* ctx, void* image, const char* imageName, const char* typeName, const char* nsName, const char* methodName, int rid, uint32_t rva) {
    uint32_t token = 0x06000000u | (uint32_t)rid;
    char full[1024];
    _snprintf(full, sizeof(full)-1, "%s.%s::%s", nsName ? nsName : "", typeName ? typeName : "", methodName ? methodName : "");
    full[sizeof(full)-1] = 0;
    if (!IsCandidateName(full)) return;
    const char* monoFull = "";
    char* allocated = nullptr;
    if (ctx->api->get_method && ctx->api->method_full_name) {
        void* m = ctx->api->get_method(image, token, nullptr);
        if (m) { allocated = ctx->api->method_full_name(m, 1); if (allocated) monoFull = allocated; }
    }
    fprintf(ctx->cand, "image=%s token=0x%08X rid=%d rva=0x%X %s mono=%s\n", imageName ? imageName : "?", token, rid, rva, full, monoFull);
    ctx->candidateCount++;
    if (allocated && ctx->api->mono_free) ctx->api->mono_free(allocated);
}

static void __cdecl AssemblyEnumCb(void* assembly, void* user) {
    DiagCtx* ctx = (DiagCtx*)user;
    void* image = ctx->api->assembly_get_image(assembly);
    if (!image) return;
    const char* imageName = ctx->api->image_get_name ? ctx->api->image_get_name(image) : "?";
    const char* fileName = ctx->api->image_get_filename ? ctx->api->image_get_filename(image) : "";
    ctx->imageCount++;
    fprintf(ctx->cand, "\n=== IMAGE %s file=%s ===\n", imageName ? imageName : "?", fileName ? fileName : "");

    const int MONO_TABLE_TYPEDEF = 0x02;
    const int MONO_TABLE_METHOD = 0x06;
    const void* td = ctx->api->image_get_table_info(image, MONO_TABLE_TYPEDEF);
    const void* mt = ctx->api->image_get_table_info(image, MONO_TABLE_METHOD);
    if (!td || !mt) return;
    int typeRows = ctx->api->table_info_get_rows(td);
    int methodRows = ctx->api->table_info_get_rows(mt);
    if (typeRows <= 0 || methodRows <= 0) return;

    for (int ti = 0; ti < typeRows; ++ti) {
        uint32_t trow[8]{};
        ctx->api->metadata_decode_row(td, ti, trow, 6);
        const char* typeName = ctx->api->metadata_string_heap(image, trow[1]);
        const char* nsName = ctx->api->metadata_string_heap(image, trow[2]);
        int methodStart = (int)trow[5];
        int methodEnd = methodRows + 1;
        if (ti + 1 < typeRows) {
            uint32_t nrow[8]{};
            ctx->api->metadata_decode_row(td, ti + 1, nrow, 6);
            methodEnd = (int)nrow[5];
        }
        if (methodStart < 1) methodStart = 1;
        if (methodEnd > methodRows + 1) methodEnd = methodRows + 1;
        for (int rid = methodStart; rid < methodEnd; ++rid) {
            uint32_t mrow[8]{};
            ctx->api->metadata_decode_row(mt, rid - 1, mrow, 6);
            uint32_t rva = mrow[0];
            const char* methodName = ctx->api->metadata_string_heap(image, mrow[3]);
            if (ContainsI(imageName, "Assembly-CSharp")) {
                fprintf(ctx->all, "image=%s token=0x%08X rva=0x%X %s.%s::%s\n", imageName ? imageName : "?", 0x06000000u | (uint32_t)rid, rva, nsName ? nsName : "", typeName ? typeName : "", methodName ? methodName : "");
                ctx->allCount++;
            }
            WriteCandidateMethod(ctx, image, imageName, typeName, nsName, methodName, rid, rva);
        }
    }
}

static void DumpRuntimeMetadataOnce() {
    if (g_diagDumped) return;
    g_diagDumped = true;
    MonoDiagApi api{};
    if (!ResolveDiagMono(api)) { Log(L"诊断失败：Mono 元数据 API 不完整"); return; }
    FILE* cand = _wfopen(L"D:\\SSJJ-4399\\fuzhu\\SSJJTool_runtime_candidates.txt", L"w");
    FILE* all = _wfopen(L"D:\\SSJJ-4399\\fuzhu\\SSJJTool_AssemblyCSharp_all_methods.txt", L"w");
    if (!cand || !all) { if (cand) fclose(cand); if (all) fclose(all); Log(L"诊断失败：无法创建输出文件"); return; }
    DiagCtx ctx{&api, cand, all, 0, 0, 0};
    void* domain = api.domain_get();
    fprintf(cand, "SSJJTool runtime candidate dump\n");
    fprintf(all, "Assembly-CSharp runtime method dump\n");
    api.domain_assembly_foreach(domain, AssemblyEnumCb, &ctx);
    fprintf(cand, "\nSUMMARY images=%d candidates=%d assembly_csharp_methods=%d\n", ctx.imageCount, ctx.candidateCount, ctx.allCount);
    fprintf(all, "\nSUMMARY assembly_csharp_methods=%d\n", ctx.allCount);
    fclose(cand);
    fclose(all);
    Log(L"运行时诊断完成：images=%d candidates=%d Assembly-CSharp methods=%d", ctx.imageCount, ctx.candidateCount, ctx.allCount);
}

static bool InitControl() {
    wchar_t name[128]{};
    SSJJMakeMapName(GetCurrentProcessId(), name, 128);
    g_map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!g_map) g_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SSJJControlBlock), name);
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
        if ((flags & SSJJ_FLAG_LOG) != 0) DumpRuntimeMetadataOnce();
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
