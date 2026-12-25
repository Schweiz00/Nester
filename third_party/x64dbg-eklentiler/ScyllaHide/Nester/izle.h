// Nester: ScyllaHide'in hedef surece yazdiklari ve orada ayirdigi bellek Nester'e bildirilir. Nester'in bellek denetimi
// (nester-suzgec) bunlari programin kendi isi saymaz; yoksa kancalar ve kanca DLL'i "dosyasi olmayan kod" diye gorunur.
// Hedefe yazan ya da orada bellek ayiran dosyalar bu basligi kendi basliklarindan sonra alir. Nester disinda (x64dbg'de)
// bildirilecek yer yoktur: islevler yalniz asil Windows islevini cagirir.
#pragma once
#include <Windows.h>

LPVOID WINAPI NesterVirtualAllocEx(HANDLE process, LPVOID at, SIZE_T size, DWORD type, DWORD protect);
BOOL WINAPI NesterVirtualFreeEx(HANDLE process, LPVOID at, SIZE_T size, DWORD type);
BOOL WINAPI NesterWriteProcessMemory(HANDLE process, LPVOID at, LPCVOID from, SIZE_T size, SIZE_T* written);

#ifndef NESTER_IZLE_ASIL
#define VirtualAllocEx NesterVirtualAllocEx
#define VirtualFreeEx NesterVirtualFreeEx
#define WriteProcessMemory NesterWriteProcessMemory
#endif
