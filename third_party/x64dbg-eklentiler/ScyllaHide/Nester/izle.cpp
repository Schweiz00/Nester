// Nester: izle.h'nin islevleri. Bildirim yeri nester-ayikla'nin disa actigi iki islevdir (ayikla/denetim.cpp)
#define NESTER_IZLE_ASIL
#include "izle.h"

#include <map>
#include <mutex>
#include <vector>

namespace {

using AreaFn = void(__cdecl*)(unsigned long long at, unsigned long long size);  // size 0: birakildi
using BytesFn = void(__cdecl*)(unsigned long long at, const unsigned char* now, const unsigned char* was, unsigned long size);

AreaFn area() {
    static const AreaFn f = (AreaFn)GetProcAddress(GetModuleHandleW(nullptr), "NesterPluginArea");
    return f;
}
BytesFn bytes() {
    static const BytesFn f = (BytesFn)GetProcAddress(GetModuleHandleW(nullptr), "NesterPluginBytes");
    return f;
}

std::mutex g_m;
std::map<ULONG_PTR, SIZE_T> g_areas;  // bu eklentinin hedefte ayirdiklari: icine yazilanlar ayrica bildirilmez

bool self(HANDLE p) { return GetProcessId(p) == GetCurrentProcessId(); }
bool ours(ULONG_PTR a, SIZE_T n) {
    std::lock_guard<std::mutex> l(g_m);
    auto i = g_areas.upper_bound(a);
    if (i == g_areas.begin()) return false;
    --i;
    return a - i->first < i->second && n <= i->second - (a - i->first);
}

}  // namespace

LPVOID WINAPI NesterVirtualAllocEx(HANDLE process, LPVOID at, SIZE_T size, DWORD type, DWORD protect) {
    LPVOID r = VirtualAllocEx(process, at, size, type, protect);
    if (!r || self(process)) return r;
    MEMORY_BASIC_INFORMATION m = {};
    const ULONG_PTR base = VirtualQueryEx(process, r, &m, sizeof m) == sizeof m && m.AllocationBase ? (ULONG_PTR)m.AllocationBase : (ULONG_PTR)r;
    const SIZE_T n = (ULONG_PTR)r + size - base;
    {
        std::lock_guard<std::mutex> l(g_m);
        SIZE_T& k = g_areas[base];
        if (k < n) k = n;
    }
    if (area()) area()(base, n);
    return r;
}

BOOL WINAPI NesterVirtualFreeEx(HANDLE process, LPVOID at, SIZE_T size, DWORD type) {
    const BOOL ok = VirtualFreeEx(process, at, size, type);
    if (ok && (type & MEM_RELEASE) && !self(process)) {
        {
            std::lock_guard<std::mutex> l(g_m);
            g_areas.erase((ULONG_PTR)at);
        }
        if (area()) area()((ULONG_PTR)at, 0);
    }
    return ok;
}

BOOL WINAPI NesterWriteProcessMemory(HANDLE process, LPVOID at, LPCVOID from, SIZE_T size, SIZE_T* written) {
    if (!bytes() || !size || size > 0x10000 || !from || self(process) || ours((ULONG_PTR)at, size))
        return WriteProcessMemory(process, at, from, size, written);
    std::vector<unsigned char> was(size);
    SIZE_T k = 0;
    const bool known = ReadProcessMemory(process, at, was.data(), size, &k) && k == size;
    const BOOL ok = WriteProcessMemory(process, at, from, size, written);
    if (ok && known) bytes()((ULONG_PTR)at, (const unsigned char*)from, was.data(), (unsigned long)size);
    return ok;
}
