#include "DiskPatch.h"
#include <windows.h>
#include <string>
#include <vector>
#include <fstream>

static const wchar_t* kDllPath = L"D:\\SSJJ-4399\\battle\\21_64\\SSJJ_BattleClient_Unity_Data\\Managed\\SSJJEntitas_Library.dll";
static const wchar_t* kBakPath = L"D:\\SSJJ-4399\\battle\\21_64\\SSJJ_BattleClient_Unity_Data\\Managed\\SSJJEntitas_Library.dll.bak_tool";
static const wchar_t* kOldBakPath = L"D:\\SSJJ-4399\\battle\\21_64\\SSJJ_BattleClient_Unity_Data\\Managed\\SSJJEntitas_Library.dll.bak_visiable";

struct DiskBytePatch {
    size_t off;
    unsigned char orig;
    unsigned char patched;
};

static const DiskBytePatch kPatches[] = {
    {0x17828, 0x03, 0x17}, {0x1782F, 0x04, 0x17}, {0x17836, 0x05, 0x16},
    {0x17860, 0x03, 0x17}, {0x17867, 0x04, 0x17}, {0x1786E, 0x05, 0x16},
    {0x204C0, 0x03, 0x17}, {0x204C7, 0x04, 0x17}, {0x204CE, 0x05, 0x16},
    {0x204F8, 0x03, 0x17}, {0x204FF, 0x04, 0x17}, {0x20506, 0x05, 0x16},
};

static bool FileExists(const wchar_t* path) {
    DWORD attr = GetFileAttributesW(path);
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

static bool ReadAll(const wchar_t* path, std::vector<unsigned char>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    auto sz = f.tellg();
    if (sz <= 0) return false;
    f.seekg(0, std::ios::beg);
    out.resize((size_t)sz);
    f.read((char*)out.data(), sz);
    return !!f;
}

static bool WriteAll(const wchar_t* path, const std::vector<unsigned char>& data) {
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write((const char*)data.data(), (std::streamsize)data.size());
    return !!f;
}

bool ApplyDiskVisibilityPatch(bool enable, std::wstring& message) {
    std::vector<unsigned char> data;
    if (!ReadAll(kDllPath, data)) {
        message = L"读取 SSJJEntitas_Library.dll 失败";
        return false;
    }

    if (enable) {
        if (!FileExists(kBakPath)) {
            const wchar_t* srcBak = FileExists(kOldBakPath) ? kOldBakPath : kDllPath;
            if (!CopyFileW(srcBak, kBakPath, TRUE)) {
                message = L"创建 .bak_tool 备份失败";
                return false;
            }
        }
        int changed = 0, already = 0;
        for (auto& p : kPatches) {
            if (p.off >= data.size()) { message = L"DLL 大小异常，补丁偏移越界"; return false; }
            if (data[p.off] == p.orig) { data[p.off] = p.patched; changed++; }
            else if (data[p.off] == p.patched) { already++; }
            else {
                wchar_t buf[256];
                wsprintfW(buf, L"偏移 0x%IX 字节异常: 0x%02X", p.off, data[p.off]);
                message = buf;
                return false;
            }
        }
        if (!WriteAll(kDllPath, data)) { message = L"写入补丁 DLL 失败"; return false; }
        wchar_t buf[256]; wsprintfW(buf, L"磁盘透视补丁已开启，修改 %d 项，已有 %d 项", changed, already);
        message = buf;
        return true;
    }

    if (FileExists(kBakPath)) {
        if (!CopyFileW(kBakPath, kDllPath, FALSE)) {
            message = L"从 .bak_tool 恢复失败";
            return false;
        }
        message = L"已从 .bak_tool 备份恢复";
        return true;
    }

    int changed = 0;
    for (auto& p : kPatches) {
        if (p.off >= data.size()) { message = L"DLL 大小异常，补丁偏移越界"; return false; }
        if (data[p.off] == p.patched) { data[p.off] = p.orig; changed++; }
    }
    if (!WriteAll(kDllPath, data)) { message = L"写入恢复 DLL 失败"; return false; }
    wchar_t buf[256]; wsprintfW(buf, L"磁盘透视补丁已关闭，恢复 %d 项", changed);
    message = buf;
    return true;
}
