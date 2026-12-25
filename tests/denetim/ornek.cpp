// Bellek denetimi testinin örnek programı. Zararsızdır: her şeyi yalnız kendi belleğinde yapar.
//   ornek.exe <ne> [bekle]     yaptığını ve adresini yazar. bekle: girişi kapanana kadar durur, yoksa hemen biter
#include <windows.h>

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#pragma section(".bos", read, execute)
extern "C" __declspec(allocate(".bos")) __declspec(align(4096)) const unsigned char g_bos[8192] = {0};

extern "C" __declspec(dllexport) __declspec(noinline) int hesapla(int a, int b) {
  volatile int t = a;
  for (int i = 0; i < b; i++) t += i * a ^ b;
  return t + 41;
}
extern "C" __declspec(dllexport) __declspec(noinline) int baska(int a, int b) {
  volatile int t = b;
  return t * 3 + a;
}
static DWORD WINAPI kendi_saati() { return 12345; }

#pragma runtime_checks("", off)
#pragma code_seg(push, ".tasin")
__declspec(noinline) __declspec(safebuffers) static DWORD WINAPI dongu(void* p) {
  volatile int n = 0;
  for (;;) ((void(WINAPI*)(DWORD))p)(20), n = n + 1;
}
#pragma code_seg(pop)
#pragma runtime_checks("", restore)

static IMAGE_NT_HEADERS* nt(void* m) { return (IMAGE_NT_HEADERS*)((char*)m + ((IMAGE_DOS_HEADER*)m)->e_lfanew); }
static void yaz(void* to, const void* from, size_t n) {
  DWORD old = 0;
  VirtualProtect(to, n, PAGE_EXECUTE_READWRITE, &old);
  memcpy(to, from, n);
  VirtualProtect(to, n, old, &old);
  FlushInstructionCache(GetCurrentProcess(), to, n);
}
static void atla(void* from, void* to) {
#ifdef _WIN64
  unsigned char b[12] = {0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
  memcpy(b + 2, &to, 8);
#else
  unsigned char b[5] = {0xE9};
  const int32_t d = (int32_t)((char*)to - (char*)from - 5);
  memcpy(b + 1, &d, 4);
#endif
  yaz(from, b, sizeof b);
}
// Kendi kodunun bir parçası, dosyasındaki hâliyle: bellektekinde hata ayıklayıcının durma noktaları da durur
static std::vector<char> dosyadan(const void* yer, size_t n) {
  char* m = (char*)GetModuleHandleW(nullptr);
  const DWORD rva = (DWORD)((char*)yer - m);
  const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(nt(m));
  while (rva < s->VirtualAddress || rva >= s->VirtualAddress + s->Misc.VirtualSize) s++;
  wchar_t ad[MAX_PATH];
  GetModuleFileNameW(nullptr, ad, MAX_PATH);
  const HANDLE f = CreateFileW(ad, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  std::vector<char> b(n);
  DWORD k = 0;
  SetFilePointer(f, (LONG)(s->PointerToRawData + rva - s->VirtualAddress), nullptr, FILE_BEGIN);
  if (!ReadFile(f, b.data(), (DWORD)n, &k, nullptr)) k = 0;
  CloseHandle(f);
  return b;
}
static const void* kod_basi() { return (char*)GetModuleHandleW(nullptr) + nt(GetModuleHandleW(nullptr))->OptionalHeader.BaseOfCode; }
static void* bellek(size_t n, DWORD koruma = PAGE_EXECUTE_READWRITE) { return VirtualAlloc(nullptr, n, MEM_COMMIT | MEM_RESERVE, koruma); }
// Dosyayı bölümleriyle belleğe yerleştirir (çalıştırmaz)
static void* yerlestir(const wchar_t* ad, void* to) {
  const HANDLE f = CreateFileW(ad, GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
  std::vector<char> b(GetFileSize(f, nullptr));
  DWORD k = 0;
  if (!ReadFile(f, b.data(), (DWORD)b.size(), &k, nullptr)) return nullptr;
  CloseHandle(f);
  const IMAGE_NT_HEADERS* h = nt(b.data());
  if (!to) to = bellek(h->OptionalHeader.SizeOfImage);
  memcpy(to, b.data(), h->OptionalHeader.SizeOfHeaders);
  const IMAGE_SECTION_HEADER* s = IMAGE_FIRST_SECTION(h);
  for (int i = 0; i < h->FileHeader.NumberOfSections; i++) memcpy((char*)to + s[i].VirtualAddress, b.data() + s[i].PointerToRawData, min(s[i].SizeOfRawData, s[i].Misc.VirtualSize));
  return to;
}

int wmain(int argc, wchar_t** argv) {
  const std::wstring ne = argc > 1 ? argv[1] : L"temiz";
  std::wstring yan = argv[0];
  yan.resize(yan.find_last_of(L"\\/") + 1);
  void* at = nullptr;
  if (ne == L"kod") {
    at = bellek(8192);
    memcpy(at, dosyadan(kod_basi(), 8192).data(), 8192);
  } else if (ne == L"gizli" || ne == L"silik") {
    at = yerlestir((yan + L"kopya.dll").c_str(), nullptr);
    if (ne == L"silik") { DWORD e = 0; memcpy(&e, (char*)at + 0x3C, 4), memset((char*)at + e, 0, 4), memset(at, 0, 64); }
  } else if (ne == L"kanca") {
    atla(at = (void*)hesapla, (void*)baska);
    void* w = (void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "Beep");
    atla(w, (void*)baska);
    printf("beep %p\n", w);
  } else if (ne == L"iat") {
    void** to = nullptr;
    char* m = (char*)GetModuleHandleW(nullptr);
    const auto& d = nt(m)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IAT];
    for (void** p = (void**)(m + d.VirtualAddress); (char*)p < m + d.VirtualAddress + d.Size; p++)
      if (*p == (void*)GetProcAddress(GetModuleHandleW(L"kernel32.dll"), "GetTickCount")) to = p;
    void* v = (void*)kendi_saati;
    if (to) yaz(to, &v, sizeof v);
    at = to;
    printf("saat %lu\n", GetTickCount());
  } else if (ne == L"yerine") {
    at = LoadLibraryW((yan + L"kitap.dll").c_str());
    DWORD old = 0;
    VirtualProtect(at, nt(at)->OptionalHeader.SizeOfImage, PAGE_EXECUTE_READWRITE, &old);
    yerlestir((yan + L"kopya.dll").c_str(), at);
  } else if (ne == L"acilmis") {
    yaz(at = (void*)g_bos, dosyadan(kod_basi(), sizeof g_bos).data(), sizeof g_bos);
  } else if (ne == L"parca") {
    at = bellek(4096);
    memcpy(at, dosyadan((void*)dongu, 256).data(), 256);
    DWORD old = 0, tid = 0;
    VirtualProtect(at, 4096, PAGE_EXECUTE_READ, &old);
    CloseHandle(CreateThread(nullptr, 0, (LPTHREAD_START_ROUTINE)at, (void*)Sleep, 0, &tid));
    printf("tid %lu\n", tid);
    Sleep(200);
  } else if (ne == L"bozuk") {
    // Bozuk başlıklar, bitmeyen tablolar, rastgele baytlar: tarayıcı bunlarla çökmemeli
    unsigned r = 12345;
    auto rnd = [&] { return r = r * 1103515245 + 12345, r >> 8; };
    for (int i = 0; i < 60; i++) {
      const size_t n = 4096 * (1 + rnd() % 8);
      char* m = (char*)(i % 3 ? yerlestir((yan + L"kopya.dll").c_str(), nullptr) : bellek(n));
      if (i % 3 == 0) for (size_t k = 0; k < n; k++) m[k] = (char)rnd();
      if (i % 3 == 0) memcpy(m, "MZ", 2), *(DWORD*)(m + 0x3C) = i % 2 ? 0x80 : rnd();
      if (i % 3 == 0 && i % 2) memcpy(m + 0x80, "PE\0\0\x64\x86", 6);
      if (i % 3 == 1) { auto* h = nt(m); ((DWORD*)&h->OptionalHeader)[rnd() % (sizeof h->OptionalHeader / 4)] = rnd() << 8 | rnd(); }
      if (i % 3 == 2) { auto* h = nt(m); for (int k = 0; k < 12; k++) ((unsigned char*)h)[4 + rnd() % 400] = (unsigned char)rnd(); }
      if (i == 58) at = m;
    }
  } else if (ne == L"cocuk") {
    std::wstring s = L"\"" + std::wstring(argv[0]) + L"\" gizli uyu";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, s.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) return 9;
    Sleep(700);
    printf("cocuk %lu\n", pi.dwProcessId);
  }
  printf("hazir %p %d\n", at, hesapla(3, 4));
  fflush(stdout);
  if (argc > 2 && !wcscmp(argv[2], L"bekle")) getchar();
  if (argc > 2 && !wcscmp(argv[2], L"uyu")) Sleep(20000);
  if (ne == L"yerine") TerminateProcess(GetCurrentProcess(), 7);  // DLL'in kapanış kodu artık yerinde değil
  return 7;
}
