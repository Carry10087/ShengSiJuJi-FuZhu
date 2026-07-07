#include "Injector.h"
#include <tlhelp32.h>
#include <psapi.h>
#include <shellapi.h>
#include <vector>
#include <fstream>

DWORD FindProcessIdByName(const wchar_t* processName) {
    DWORD result = 0;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, processName) == 0) {
                result = pe.th32ProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return result;
}

bool EnableDebugPrivilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    TOKEN_PRIVILEGES tp{};
    tp.PrivilegeCount = 1;
    if (!LookupPrivilegeValueW(nullptr, SE_DEBUG_NAME, &tp.Privileges[0].Luid)) {
        CloseHandle(token);
        return false;
    }
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(token, FALSE, &tp, sizeof(tp), nullptr, nullptr);
    DWORD err = GetLastError();
    CloseHandle(token);
    return err == ERROR_SUCCESS;
}

std::wstring GetProcessImagePath(DWORD pid) {
    std::wstring out;
    HANDLE hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!hp) hp = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!hp) return out;
    wchar_t buf[MAX_PATH * 4]{};
    DWORD size = (DWORD)(sizeof(buf) / sizeof(buf[0]));
    if (QueryFullProcessImageNameW(hp, 0, buf, &size)) out.assign(buf, size);
    CloseHandle(hp);
    return out;
}

static std::wstring WriteTempPayload(const unsigned char* bytes, unsigned int size) {
    wchar_t temp[MAX_PATH]{};
    GetTempPathW(MAX_PATH, temp);
    wchar_t path[MAX_PATH]{};
    wsprintfW(path, L"%sSSJJTool_payload_%lu.dll", temp, (unsigned long)GetCurrentProcessId());
    HANDLE hf = CreateFileW(path, GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hf == INVALID_HANDLE_VALUE) return L"";
    DWORD written = 0;
    BOOL ok = WriteFile(hf, bytes, size, &written, nullptr);
    CloseHandle(hf);
    if (!ok || written != size) return L"";
    return path;
}

bool InjectPayloadDll(DWORD pid, const unsigned char* dllBytes, unsigned int dllSize, std::wstring& message) {
    EnableDebugPrivilege();
    std::wstring dllPath = WriteTempPayload(dllBytes, dllSize);
    if (dllPath.empty()) {
        message = L"写出内嵌 payload DLL 失败";
        return false;
    }

    HANDLE hp = OpenProcess(PROCESS_CREATE_THREAD | PROCESS_QUERY_INFORMATION | PROCESS_VM_OPERATION | PROCESS_VM_WRITE | PROCESS_VM_READ, FALSE, pid);
    if (!hp) {
        wchar_t buf[128]; wsprintfW(buf, L"OpenProcess 失败: %lu，需要以管理员运行", GetLastError());
        message = buf;
        return false;
    }

    SIZE_T bytes = (dllPath.size() + 1) * sizeof(wchar_t);
    void* remote = VirtualAllocEx(hp, nullptr, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!remote) {
        wchar_t buf[128]; wsprintfW(buf, L"VirtualAllocEx 失败: %lu", GetLastError());
        message = buf;
        CloseHandle(hp);
        return false;
    }
    if (!WriteProcessMemory(hp, remote, dllPath.c_str(), bytes, nullptr)) {
        wchar_t buf[128]; wsprintfW(buf, L"WriteProcessMemory 失败: %lu", GetLastError());
        message = buf;
        VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
        CloseHandle(hp);
        return false;
    }

    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto loadLibraryW = (LPTHREAD_START_ROUTINE)GetProcAddress(k32, "LoadLibraryW");
    HANDLE th = CreateRemoteThread(hp, nullptr, 0, loadLibraryW, remote, 0, nullptr);
    if (!th) {
        wchar_t buf[128]; wsprintfW(buf, L"CreateRemoteThread 失败: %lu", GetLastError());
        message = buf;
        VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
        CloseHandle(hp);
        return false;
    }

    WaitForSingleObject(th, 10000);
    DWORD ret = 0;
    GetExitCodeThread(th, &ret);
    CloseHandle(th);
    VirtualFreeEx(hp, remote, 0, MEM_RELEASE);
    CloseHandle(hp);

    if (!ret) {
        message = L"LoadLibraryW 返回 0，payload 加载失败";
        return false;
    }
    message = L"注入成功";
    return true;
}
