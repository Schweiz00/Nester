// nester-yukle64 / nester-yukle32: DLL'i tek başına çalıştırmak için küçük yükleyici. İstenirse dışa verdiği bir işlevi de çağırır.
//   nester-yukle64 BEKLEME_MS DLL [İŞLEV|#SIRA [değer...]]
//   değer: sayı (123, 0x7B), metin:... (char*), genis:... (wchar_t*), bos:N (N baytlık boş bellek)
//   nester-yukle64 BEKLEME_MS DLL *dur     yükleyince nester_hazir'ı çağırır: Neşter orada durup DLL'in fonksiyonlarını kendisi çağırır
// Hata ayıklayıcının altında çalışır; ne olduğunu OutputDebugString ile bildirir.
#include <windows.h>
#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

static void say(const std::wstring& s) { OutputDebugStringW((L"nester: " + s).c_str()); }

extern "C" __declspec(dllexport) __declspec(noinline) void nester_hazir() {
  static volatile int n = 0;
  n = n + 1;
}

#ifdef _WIN64
static ULONG_PTR invoke(FARPROC f, const std::vector<ULONG_PTR>& a) {
  using F = ULONG_PTR (*)(ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR, ULONG_PTR);
  ULONG_PTR v[8] = {};
  for (size_t i = 0; i < a.size() && i < 8; i++) v[i] = a[i];
  return ((F)f)(v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7]);
}
#else
static ULONG_PTR invoke(FARPROC f, const std::vector<ULONG_PTR>& a) {  // cdecl mi stdcall mı bilinmiyor: yığın kendimizce geri alınır
  const ULONG_PTR* p = a.data();
  int n = (int)a.size();
  ULONG_PTR r;
  __asm {
    push esi
    push edi
    mov edi, esp
    mov ecx, n
    mov esi, p
  yer:
    test ecx, ecx
    jz cagir
    dec ecx
    push dword ptr [esi + ecx * 4]
    jmp yer
  cagir:
    call f
    mov esp, edi
    pop edi
    pop esi
    mov r, eax
  }
  return r;
}
#endif

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int argc = 0;
  wchar_t** argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (argc < 3) return 1;
  const DWORD wait = wcstoul(argv[1], nullptr, 10);
  const HMODULE m = LoadLibraryExW(argv[2], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!m) {
    const DWORD e = GetLastError();
    wchar_t b[256] = L"";
    FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, b, 256, nullptr);
    say(L"yuklenemedi " + std::to_wstring(e) + L" " + b);
    return 2;
  }
  say(L"yuklendi");
  if (argc > 3 && !wcscmp(argv[3], L"*dur")) nester_hazir();
  else if (argc > 3) {
    const FARPROC f = argv[3][0] == '#' ? GetProcAddress(m, MAKEINTRESOURCEA(_wtoi(argv[3] + 1))) : [&] {
      char b[1024] = "";
      WideCharToMultiByte(CP_UTF8, 0, argv[3], -1, b, sizeof b, nullptr, nullptr);
      return GetProcAddress(m, b);
    }();
    if (!f) say(L"islev yok");
    else {
      std::vector<ULONG_PTR> a;
      for (int i = 4; i < argc; i++) {
        const std::wstring s = argv[i];
        if (!s.rfind(L"metin:", 0)) {
          char* t = (char*)calloc(1, s.size() * 4 + 4096);
          WideCharToMultiByte(CP_ACP, 0, s.c_str() + 6, -1, t, (int)s.size() * 4, nullptr, nullptr);
          a.push_back((ULONG_PTR)t);
        } else if (!s.rfind(L"genis:", 0)) {
          wchar_t* t = (wchar_t*)calloc(2, s.size() + 4096);
          wcscpy_s(t, s.size() + 4096, s.c_str() + 6);
          a.push_back((ULONG_PTR)t);
        } else if (!s.rfind(L"bos:", 0)) a.push_back((ULONG_PTR)calloc(1, wcstoul(s.c_str() + 4, nullptr, 0) + 16));
        else a.push_back((ULONG_PTR)wcstoull(s.c_str(), nullptr, 0));
      }
      const ULONG_PTR r = invoke(f, a);
      wchar_t b[64];
      swprintf_s(b, L"sonuc %lld (0x%llX)", (long long)(r <= 0xFFFFFFFF ? (LONG_PTR)(LONG)r : (LONG_PTR)r), (unsigned long long)r);
      say(b);
    }
  }
  Sleep(wait);  // DllMain'in başlattığı işler sürsün
  say(L"bitti");
  return 0;
}
