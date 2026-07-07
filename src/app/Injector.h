#pragma once
#include <windows.h>
#include <string>
#include <vector>

DWORD FindProcessIdByName(const wchar_t* processName);
bool EnableDebugPrivilege();
bool InjectPayloadDll(DWORD pid, const unsigned char* dllBytes, unsigned int dllSize, std::wstring& message);
std::wstring GetProcessImagePath(DWORD pid);
