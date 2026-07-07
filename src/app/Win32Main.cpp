#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <string>
#include <sstream>
#include "..\common\Protocol.h"
#include "Injector.h"
#include "DiskPatch.h"
#include "PayloadBytes.h"

#pragma comment(lib, "comctl32.lib")

#define IDC_BTN_INJECT 1001
#define IDC_CHK_ESP    1002
#define IDC_CHK_LOG    1003
#define IDC_BTN_REFRESH 1004
#define IDC_EDIT_LOG   1005
#define IDC_STATUS     1006
#define IDC_PID        1007

static HWND g_hwnd = nullptr;
static HWND g_status = nullptr;
static HWND g_pidLabel = nullptr;
static HWND g_logEdit = nullptr;
static HWND g_chkEsp = nullptr;
static HWND g_chkLog = nullptr;
static DWORD g_pid = 0;
static HANDLE g_map = nullptr;
static SSJJControlBlock* g_ctl = nullptr;
static LONG g_seenLogSeq = -1;

static void AppendLog(const std::wstring& s) {
    if (!g_logEdit) return;
    SYSTEMTIME st{}; GetLocalTime(&st);
    wchar_t prefix[64]; wsprintfW(prefix, L"[%02u:%02u:%02u] ", st.wHour, st.wMinute, st.wSecond);
    std::wstring line = prefix + s + L"\r\n";
    int len = GetWindowTextLengthW(g_logEdit);
    SendMessageW(g_logEdit, EM_SETSEL, len, len);
    SendMessageW(g_logEdit, EM_REPLACESEL, FALSE, (LPARAM)line.c_str());
}

static bool IsAdmin() {
    BOOL isAdmin = FALSE;
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID group = nullptr;
    if (AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
        0,0,0,0,0,0, &group)) {
        CheckTokenMembership(nullptr, group, &isAdmin);
        FreeSid(group);
    }
    return isAdmin == TRUE;
}

static void RelaunchAsAdmin() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    ShellExecuteW(nullptr, L"runas", path, nullptr, nullptr, SW_SHOWNORMAL);
}

static void SetStatus(const std::wstring& s) {
    SetWindowTextW(g_status, s.c_str());
}

static bool EnsureControlMap(DWORD pid) {
    if (g_ctl && g_ctl->targetPid == pid) return true;
    if (g_ctl) { UnmapViewOfFile(g_ctl); g_ctl = nullptr; }
    if (g_map) { CloseHandle(g_map); g_map = nullptr; }
    wchar_t name[128]{};
    SSJJMakeMapName(pid, name, 128);
    g_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(SSJJControlBlock), name);
    if (!g_map) return false;
    g_ctl = (SSJJControlBlock*)MapViewOfFile(g_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SSJJControlBlock));
    if (!g_ctl) return false;
    if (GetLastError() != ERROR_ALREADY_EXISTS || g_ctl->magic != SSJJ_TOOL_MAGIC) {
        ZeroMemory(g_ctl, sizeof(*g_ctl));
        g_ctl->magic = SSJJ_TOOL_MAGIC;
        g_ctl->version = SSJJ_TOOL_VERSION;
        g_ctl->injectorPid = GetCurrentProcessId();
        g_ctl->targetPid = pid;
        g_ctl->patchState = SSJJ_PATCH_NONE;
        lstrcpynW(g_ctl->status, L"控制通道已创建", 256);
    }
    return true;
}

static void RefreshTarget() {
    g_pid = FindProcessIdByName(L"SSJJ_BattleClient_Unity.exe");
    wchar_t buf[256]{};
    if (g_pid) {
        wsprintfW(buf, L"目标 PID: %lu", (unsigned long)g_pid);
        EnsureControlMap(g_pid);
        SetStatus(IsAdmin() ? L"已找到战斗进程，可注入" : L"已找到战斗进程；建议点注入时提升管理员");
    } else {
        lstrcpyW(buf, L"目标 PID: 未找到");
        SetStatus(L"未找到 SSJJ_BattleClient_Unity.exe，请先进入战斗");
    }
    SetWindowTextW(g_pidLabel, buf);
}

static void SyncFlags() {
    if (!g_ctl) return;
    LONG flags = 0;
    if (SendMessageW(g_chkEsp, BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= SSJJ_FLAG_ESP;
    if (SendMessageW(g_chkLog, BM_GETCHECK, 0, 0) == BST_CHECKED) flags |= SSJJ_FLAG_LOG;
    InterlockedExchange(&g_ctl->flags, flags);
}

static void OnToggleEsp() {
    bool enabled = SendMessageW(g_chkEsp, BM_GETCHECK, 0, 0) == BST_CHECKED;
    std::wstring msg;
    if (ApplyDiskVisibilityPatch(enabled, msg)) AppendLog(msg + L"（重进战斗一定生效）");
    else AppendLog(L"磁盘补丁失败：" + msg);
    SyncFlags();
}

static void OnInject() {
    RefreshTarget();
    if (!g_pid) return;
    if (!IsAdmin()) {
        AppendLog(L"当前不是管理员，尝试以管理员重新打开本工具");
        RelaunchAsAdmin();
        return;
    }
    if (!EnsureControlMap(g_pid)) {
        AppendLog(L"创建共享控制通道失败");
        return;
    }
    SyncFlags();
    std::wstring msg;
    bool ok = InjectPayloadDll(g_pid, g_payloadDll, g_payloadDllSize, msg);
    AppendLog(msg);
    SetStatus(ok ? L"payload 已注入" : L"注入失败");
}

static void PollStatus() {
    if (!g_pid) RefreshTarget();
    if (!g_ctl) return;
    if (g_ctl->magic == SSJJ_TOOL_MAGIC && g_ctl->status[0]) {
        SetWindowTextW(g_status, g_ctl->status);
    }
    LONG seq = g_ctl->logSeq;
    if (seq != g_seenLogSeq && g_ctl->lastLog[0]) {
        g_seenLogSeq = seq;
        AppendLog(std::wstring(L"payload: ") + g_ctl->lastLog);
    }
}

static void Layout(HWND hwnd) {
    RECT rc{}; GetClientRect(hwnd, &rc);
    int w = rc.right - rc.left;
    MoveWindow(g_pidLabel, 16, 14, 260, 24, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_BTN_REFRESH), 290, 10, 80, 28, TRUE);
    MoveWindow(GetDlgItem(hwnd, IDC_BTN_INJECT), 382, 10, 100, 28, TRUE);
    MoveWindow(g_chkEsp, 16, 50, 120, 24, TRUE);
    MoveWindow(g_chkLog, 150, 50, 120, 24, TRUE);
    MoveWindow(g_status, 16, 84, w - 32, 24, TRUE);
    MoveWindow(g_logEdit, 16, 116, w - 32, rc.bottom - 132, TRUE);
}

static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        g_pidLabel = CreateWindowW(L"STATIC", L"目标 PID: 未找到", WS_CHILD|WS_VISIBLE, 0,0,0,0, hwnd, (HMENU)IDC_PID, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"刷新", WS_CHILD|WS_VISIBLE, 0,0,0,0, hwnd, (HMENU)IDC_BTN_REFRESH, nullptr, nullptr);
        CreateWindowW(L"BUTTON", L"注入", WS_CHILD|WS_VISIBLE, 0,0,0,0, hwnd, (HMENU)IDC_BTN_INJECT, nullptr, nullptr);
        g_chkEsp = CreateWindowW(L"BUTTON", L"启用透视", WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX, 0,0,0,0, hwnd, (HMENU)IDC_CHK_ESP, nullptr, nullptr);
        g_chkLog = CreateWindowW(L"BUTTON", L"打日志", WS_CHILD|WS_VISIBLE|BS_AUTOCHECKBOX, 0,0,0,0, hwnd, (HMENU)IDC_CHK_LOG, nullptr, nullptr);
        g_status = CreateWindowW(L"STATIC", L"初始化", WS_CHILD|WS_VISIBLE, 0,0,0,0, hwnd, (HMENU)IDC_STATUS, nullptr, nullptr);
        g_logEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD|WS_VISIBLE|ES_MULTILINE|ES_AUTOVSCROLL|WS_VSCROLL|ES_READONLY, 0,0,0,0, hwnd, (HMENU)IDC_EDIT_LOG, nullptr, nullptr);
        SendMessageW(g_logEdit, EM_LIMITTEXT, 512*1024, 0);
        Layout(hwnd);
        SetTimer(hwnd, 1, 500, nullptr);
        RefreshTarget();
        AppendLog(L"工具启动。只在开关变化时补丁，不做逐帧扫描。" );
        break;
    }
    case WM_SIZE: Layout(hwnd); break;
    case WM_TIMER: PollStatus(); break;
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDC_BTN_REFRESH) RefreshTarget();
        else if (id == IDC_BTN_INJECT) OnInject();
        else if (id == IDC_CHK_ESP) OnToggleEsp();
        else if (id == IDC_CHK_LOG) { SyncFlags(); AppendLog(L"日志开关已更新"); }
        break;
    }
    case WM_CLOSE:
        if (g_ctl) InterlockedOr(&g_ctl->flags, SSJJ_FLAG_EXIT);
        DestroyWindow(hwnd);
        break;
    case WM_DESTROY:
        if (g_ctl) UnmapViewOfFile(g_ctl);
        if (g_map) CloseHandle(g_map);
        PostQuitMessage(0);
        break;
    default: return DefWindowProcW(hwnd, msg, wp, lp);
    }
    return 0;
}

int APIENTRY wWinMain(HINSTANCE hInst, HINSTANCE, LPWSTR, int nCmdShow) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hIcon = LoadIcon(nullptr, IDI_APPLICATION);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"SSJJToolWindow";
    RegisterClassExW(&wc);
    g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"SSJJ 注入管理工具", WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT, CW_USEDEFAULT, 760, 520, nullptr, nullptr, hInst, nullptr);
    ShowWindow(g_hwnd, nCmdShow);
    UpdateWindow(g_hwnd);
    MSG m{};
    while (GetMessageW(&m, nullptr, 0, 0)) {
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return 0;
}
