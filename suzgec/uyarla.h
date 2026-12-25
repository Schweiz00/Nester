// Neşter - PE-sieve kaynakları değiştirilmeden derlenir. Windows'a yaptığı şu çağrılar bizim işlevlerimizden geçer:
// derleyici bu başlığı third_party/pe-sieve içindeki her dosyadan önce okur (/FI).
#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <dbghelp.h>

namespace nester::sieve {

BOOL WINAPI readMemory(HANDLE p, LPCVOID at, LPVOID to, SIZE_T n, SIZE_T* got);
SIZE_T WINAPI queryMemory(HANDLE p, LPCVOID at, MEMORY_BASIC_INFORMATION* m, SIZE_T n);
BOOL WINAPI protectMemory(HANDLE p, LPVOID at, SIZE_T n, DWORD now, DWORD* old);
BOOL WINAPI exitCode(HANDLE p, DWORD* code);
BOOL WINAPI listModules(HANDLE p, HMODULE* m, DWORD room, DWORD* need, DWORD filter);
DWORD WINAPI moduleName(HANDLE p, HMODULE m, char* to, DWORD n);
DWORD WINAPI mappedName(HANDLE p, void* at, char* to, DWORD n);
HANDLE WINAPI openFile(const char* path, DWORD access, DWORD share, SECURITY_ATTRIBUTES* sa, DWORD how, DWORD flags, HANDLE like);
DWORD WINAPI symbolOptions(DWORD o);
BOOL WINAPI startSymbols(HANDLE p, const char* path, BOOL modules);

}  // namespace nester::sieve

#undef CreateFile
#undef EnumProcessModulesEx
#undef GetModuleFileNameExA
#undef GetMappedFileNameA
#define ReadProcessMemory ::nester::sieve::readMemory
#define VirtualQueryEx ::nester::sieve::queryMemory
#define VirtualProtectEx ::nester::sieve::protectMemory
#define GetExitCodeProcess ::nester::sieve::exitCode
#define EnumProcessModulesEx ::nester::sieve::listModules
#define GetModuleFileNameExA ::nester::sieve::moduleName
#define GetMappedFileNameA ::nester::sieve::mappedName
#define CreateFile ::nester::sieve::openFile
#define CreateFileA ::nester::sieve::openFile
#define SymSetOptions ::nester::sieve::symbolOptions
#define SymInitialize ::nester::sieve::startSymbols
