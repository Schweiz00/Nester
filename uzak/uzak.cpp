// nester-uzak.exe - uzaktan hata ayıklamanın öteki bilgisayardaki ucu.
//
// Bu tek dosya öteki bilgisayara (ya da sanal makineye) kopyalanıp çalıştırılır; bir adres ve şifre gösterir. Neşter o adrese
// bağlanınca hata ayıklama parçasını ve incelenen dosyayı kendisi yollar, bu program da onu başlatıp borularını ağa bağlar.
//
// İletiler (şifreli yol: core/src/channel.h), istemciden:           yanıtı:
//   ?                      burası nasıl bir bilgisayar               ! sürüm \t ad \t Windows \t 64|32 \t klasör \t yönetici
//   D ad \t boy \t özet \n ...   bu dosyalardan hangileri eksik      d sıra sıra ...
//   F ad \t boy \t özet    dosya geliyor, ardından f baytlar         k 1 ya da 0 \t neden
//   P                      çalışan programlar                        p no \t 1|0 \t ad \t başlık \n ...
//   S 64|32                yardımcıyı başlat                         k
//   I baytlar, Z           yardımcının girdisi, girdi bitti          O baytlar, E bitti
//   G ad                   buradaki dosyayı yolla                    g baytlar ..., k
//   X ad                   gelen dosyalardan birini sil              k
//   H 64|32 \t yol         bu bilgisayardaki bir dosyanın özeti      h özet ya da boş
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <thread>

#include "../core/src/channel.h"
#include "../core/src/link.h"

#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "advapi32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "ole32.lib")

using namespace nester;

static std::string narrow(const std::wstring& w) {
  std::string r(w.size() * 3 + 1, 0);
  r.resize(w.empty() ? 0 : (size_t)WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), r.data(), (int)r.size(), nullptr, nullptr));
  return r;
}
static std::wstring widen(const std::string& s) {
  std::wstring r(s.size() + 1, 0);
  r.resize(s.empty() ? 0 : (size_t)MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size()));
  return r;
}
static std::vector<std::string> split(const std::string& s, char c) {
  std::vector<std::string> v;
  for (size_t i = 0;;) {
    const size_t k = s.find(c, i);
    v.push_back(s.substr(i, k == s.npos ? k : k - i));
    if (k == s.npos) return v;
    i = k + 1;
  }
}
static void say(const std::string& s) {
  SYSTEMTIME t;
  GetLocalTime(&t);
  printf("  %02d:%02d:%02d  %s\n", t.wHour, t.wMinute, t.wSecond, s.c_str()), fflush(stdout);
}

static std::wstring g_dir;  // gelen dosyaların durduğu yer

// Klasörün dışına çıkmayan ad: "x64dbg/x64/a.dll". Uygun değilse boş
static std::wstring placeOf(const std::string& name) {
  std::wstring r = g_dir;
  for (const std::string& p : split(name, '/')) {
    if (p.empty() || p == "." || p == ".." || p.back() == '.' || p.back() == ' ' || p.find_first_of("\\:*?\"<>|") != p.npos) return {};
    for (char c : p)
      if ((unsigned char)c < 32) return {};
    r += L"\\" + widen(p);
  }
  return r;
}
static void makeFolders(const std::wstring& file) {
  for (size_t k = 3; (k = file.find(L'\\', k)) != file.npos; k++) CreateDirectoryW(file.substr(0, k).c_str(), nullptr);
}
static uint64_t sizeOf(const std::wstring& p) {
  WIN32_FILE_ATTRIBUTE_DATA d;
  return GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d) && !(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? (uint64_t)d.nFileSizeHigh << 32 | d.nFileSizeLow : ~0ull;
}
static bool is64() {
  SYSTEM_INFO s;
  GetNativeSystemInfo(&s);
  return s.wProcessorArchitecture == PROCESSOR_ARCHITECTURE_AMD64;
}
static std::string windowsName() {
  struct Info { ULONG size, major, minor, build, platform; wchar_t pack[128]; } v{sizeof v};
  using Fn = LONG(WINAPI*)(Info*);
  if (auto f = (Fn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) f(&v);
  const std::string n = v.major == 10 ? v.build >= 22000 ? "11" : "10" : v.major == 6 && v.minor == 1 ? "7" : v.major == 6 && v.minor > 1 ? "8" : std::to_string(v.major);
  return "Windows " + n + " (" + std::to_string(v.build) + ")";
}
static std::string computer() {
  wchar_t b[256] = L"";
  DWORD n = 256;
  GetComputerNameExW(ComputerNameDnsHostname, b, &n);
  return narrow(b);
}

// Gelen dosya: önce yanına yazılır, özeti tutarsa yerine geçer
struct Incoming {
  std::wstring to, part;
  uint64_t size = 0, got = 0;
  std::string hash, name;
  HANDLE f = INVALID_HANDLE_VALUE;
  bool bad = false;
  void close() {
    if (f != INVALID_HANDLE_VALUE) CloseHandle(f), f = INVALID_HANDLE_VALUE;
  }
  ~Incoming() {
    close();
    if (!part.empty()) DeleteFileW(part.c_str());
  }
};

static std::string finish(Incoming& in) {
  in.close();
  if (in.bad) return "0\tyazılamadı: " + in.name;
  if (fileHash(in.part) != in.hash) return "0\tyolda bozuldu: " + in.name;
  if (MoveFileExW(in.part.c_str(), in.to.c_str(), MOVEFILE_REPLACE_EXISTING)) return in.part.clear(), "1";
  // Aynı dosyayı başka bir bağlantı da göndermiş, onunki kullanılıyor olabilir
  return fileHash(in.to) == in.hash ? "1" : "0\tdosya kullanımda, değiştirilemedi: " + in.name;
}

static void serve(Channel& c) {
  std::unique_ptr<HelperProcess> helper;
  std::thread pump;
  std::unique_ptr<Incoming> in;
  char type = 0;
  std::string d;
  while (c.recv(type, d)) {
    bool ok = true;
    switch (type) {
      case '?': ok = c.send('!', std::string("1\t") + computer() + "\t" + windowsName() + "\t" + (is64() ? "64" : "32") + "\t" + narrow(g_dir) + "\t" + (IsUserAnAdmin() ? "1" : "0")); break;
      case 'D': {
        std::string r;
        int i = 0;
        for (const std::string& l : split(d, '\n')) {
          const auto f = split(l, '\t');
          const std::wstring p = f.size() < 3 ? L"" : placeOf(f[0]);
          if (f.size() > 2 && (p.empty() || sizeOf(p) != strtoull(f[1].c_str(), nullptr, 10) || fileHash(p) != f[2])) r += (r.empty() ? "" : " ") + std::to_string(i);
          i++;
        }
        ok = c.send('d', r);
        break;
      }
      case 'F': {
        const auto f = split(d, '\t');
        in = std::make_unique<Incoming>();
        if (f.size() > 2) in->to = placeOf(f[0]), in->name = f[0], in->size = strtoull(f[1].c_str(), nullptr, 10), in->hash = f[2];
        if (in->to.empty()) { in.reset(), ok = c.send('k', "0\tuygunsuz dosya adı"); break; }
        static std::atomic<int> no = 0;
        makeFolders(in->to), in->part = in->to + L".gelen" + std::to_wstring(++no);
        in->f = CreateFileW(in->part.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
        in->bad = in->f == INVALID_HANDLE_VALUE;
        if (!in->size) ok = c.send('k', finish(*in)), in.reset();
        break;
      }
      case 'f': {
        if (!in) break;
        DWORD k = 0;
        if (!in->bad) in->bad = !WriteFile(in->f, d.data(), (DWORD)d.size(), &k, nullptr) || k != d.size();
        in->got += d.size();
        if (in->got < in->size) break;
        const std::string r = finish(*in);
        if (r == "1" && !in->name.starts_with("x64dbg/")) say("dosya geldi: " + in->name.substr(in->name.rfind('/') + 1));
        ok = c.send('k', r), in.reset();
        break;
      }
      case 'P': {
        std::string r;
        for (auto& p : processList()) r += std::to_string(p.pid) + "\t" + (p.x64 ? "1" : "0") + "\t" + narrow(p.name) + "\t" + narrow(p.title) + "\n";
        ok = c.send('p', r.substr(0, Channel::kMost));
        break;
      }
      case 'S': {
        if (helper) { ok = c.send('k', "0\tyardımcı zaten çalışıyor"); break; }
        if (d == "64" && !is64()) { ok = c.send('k', "0\tbu bilgisayarın Windows'u 32 bit: 64 bit program çalıştırılamaz"); break; }
        const std::wstring at = g_dir + (d == "64" ? L"\\x64dbg\\x64\\" : L"\\x64dbg\\x32\\"), notes = g_dir + (d == "64" ? L"\\ayar\\x64" : L"\\ayar\\x32");
        makeFolders(notes + L"\\."), makeFolders(g_dir + L"\\iz\\.");
        auto h = std::make_unique<HelperProcess>();
        std::string err;
        if (!h->start(at + (d == "64" ? L"nester-ayikla64.exe" : L"nester-ayikla32.exe"), notes, err)) { ok = c.send('k', "0\t" + err); break; }
        helper = std::move(h);
        ok = c.send('k', "1");
        pump = std::thread([&c, h = helper.get()] {
          std::string b(1 << 17, 0);
          for (int n; (n = h->read(b.data(), (int)b.size())) > 0;)
            if (!c.send('O', b.data(), (size_t)n)) break;
          c.send('E');
        });
        break;
      }
      case 'I':
        for (size_t i = 0; helper && i < d.size();) {
          const int n = helper->write(d.data() + i, (int)(d.size() - i));
          if (n <= 0) break;
          i += (size_t)n;
        }
        break;
      case 'Z':
        if (helper) helper->finish();
        break;
      case 'G': {
        const std::wstring p = placeOf(d);
        const HANDLE f = p.empty() ? INVALID_HANDLE_VALUE : CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (f == INVALID_HANDLE_VALUE) { ok = c.send('k', "0\tdosya yok: " + d); break; }
        std::string b(1 << 18, 0);
        DWORD n = 0;
        while (ok && ReadFile(f, b.data(), (DWORD)b.size(), &n, nullptr) && n) ok = c.send('g', b.data(), n);
        CloseHandle(f);
        ok = ok && c.send('k', "1");
        break;
      }
      case 'X': {
        const std::wstring p = placeOf(d);
        ok = c.send('k', !p.empty() && (DeleteFileW(p.c_str()) || GetLastError() == ERROR_FILE_NOT_FOUND || GetLastError() == ERROR_PATH_NOT_FOUND) ? "1" : "0\tsilinemedi: " + d);
        break;
      }
      case 'H': {
        // Bu program 32 bit: System32 yazan yol ona SysWOW64'ü açar. 64 bit program kendi System32'sini görsün
        const size_t k = d.find('\t');
        void* was = nullptr;
        const bool plain = d.starts_with("64") && is64() && Wow64DisableWow64FsRedirection(&was);
        const std::string h = k == d.npos ? "" : fileHash(widen(d.substr(k + 1)));
        if (plain) Wow64RevertWow64FsRedirection(was);
        ok = c.send('h', h);
        break;
      }
      default: break;  // daha yeni bir Neşter'in bilmediğimiz isteği
    }
    if (!ok) break;
  }
  c.shut();
  if (!helper) return;
  helper->finish();  // yardımcı, girdisi kapanınca programı da kapatıp çıkar
  if (!helper->ended(5000)) helper->kill();
  pump.join();
}

static std::vector<std::string> addresses() {
  std::vector<std::string> v;
  wchar_t name[256] = L"";
  DWORD n = 256;
  GetComputerNameExW(ComputerNameDnsHostname, name, &n);
  ADDRINFOW hint{}, *list = nullptr;
  hint.ai_family = AF_INET, hint.ai_socktype = SOCK_STREAM;
  if (GetAddrInfoW(name, nullptr, &hint, &list)) return v;
  for (ADDRINFOW* a = list; a; a = a->ai_next) {
    char t[64] = "";
    inet_ntop(AF_INET, &((sockaddr_in*)a->ai_addr)->sin_addr, t, sizeof t);
    if (strncmp(t, "127.", 4) && strncmp(t, "169.254.", 8)) v.push_back(t);
  }
  FreeAddrInfoW(list);
  return v;
}

static int fail(const char* s) {
  printf("\n  %s\n\n", s);
  DWORD ids[2];
  if (GetConsoleProcessList(ids, 2) == 1) printf("  Kapatmak için Enter'a bas."), getchar();  // çift tıklanarak açılmış
  return 1;
}

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(CP_UTF8);
  SetConsoleTitleW(L"Neşter - uzaktan hata ayıklama");
  int port = Channel::kPort;
  std::string key = randomKey(), at;
  for (int i = 1; i < argc; i++) {
    const std::wstring a = argv[i];
    const bool more = i + 1 < argc;
    if (a == L"--kapi" && more) port = _wtoi(argv[++i]);
    else if (a == L"--sifre" && more) key = narrow(argv[++i]);
    else if (a == L"--adres" && more) at = narrow(argv[++i]);
    else if (a == L"--klasor" && more) g_dir = argv[++i];
    else {
      printf("nester-uzak.exe [--kapi SAYI] [--sifre YAZI] [--adres IP] [--klasor KLASÖR]\n"
             "  --kapi     dinlenecek kapı (yoksa %d)\n  --sifre    kendi şifren; en az 8 harf (yoksa her açılışta yeni bir şifre)\n"
             "  --adres    yalnız bu adresten dinle (127.0.0.1: yalnız bu bilgisayar)\n  --klasor   gelen dosyaların duracağı yer\n", Channel::kPort);
      return 2;
    }
  }
  if (key.size() < 8) return fail("Şifre en az 8 harf olmalı: bilen herkes bu bilgisayarda program çalıştırabilir.");
  if (g_dir.empty()) {
    wchar_t p[MAX_PATH];
    if (SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, p)) return fail("Klasör bulunamadı.");
    g_dir = std::wstring(p) + L"\\NesterUzak";
  } else {
    wchar_t p[32768];
    if (GetFullPathNameW(g_dir.c_str(), 32768, p, nullptr)) g_dir = p;
    while (g_dir.size() > 3 && g_dir.back() == L'\\') g_dir.pop_back();
  }
  makeFolders(g_dir + L"\\.");

  WSADATA w;
  WSAStartup(MAKEWORD(2, 2), &w);
  const SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  sockaddr_in a{};
  a.sin_family = AF_INET, a.sin_port = htons((u_short)port), a.sin_addr.s_addr = INADDR_ANY;
  if (!at.empty() && inet_pton(AF_INET, at.c_str(), &a.sin_addr) != 1) return fail("Adres anlaşılmadı.");
  const BOOL one = TRUE;
  setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&one, sizeof one);
  if (bind(s, (sockaddr*)&a, sizeof a) || listen(s, 4)) return fail("Bu kapı dinlenemiyor: nester-uzak.exe zaten açık olabilir. --kapi ile başka bir sayı verebilirsin.");

  printf("\n  Neşter - uzaktan hata ayıklama\n\n");
  const auto all = at.empty() ? addresses() : std::vector<std::string>{at};
  for (size_t i = 0; i < std::max<size_t>(all.size(), 1); i++) printf("  %s  %s%s\n", i ? "       " : "Adres :", i < all.size() ? all[i].c_str() : computer().c_str(), port == Channel::kPort ? "" : (":" + std::to_string(port)).c_str());
  printf("  Şifre :  %s\n\n", key.c_str());
  printf("  Neşter'de Hata ayıklayıcı sayfasında \"Uzak bilgisayar\"ı seç, bu adresi ve şifreyi yaz.\n"
         "  Şifreyi bilen, bu bilgisayarda program çalıştırabilir: işin bitince bu pencereyi kapat.\n"
         "  Windows güvenlik duvarı sorarsa izin ver.%s\n"
         "  Gelen dosyalar: %s\n\n", IsUserAnAdmin() ? "" : " Yönetici hakkı isteyen programlar için bunu yönetici olarak aç.", narrow(g_dir).c_str());
  say("bekleniyor");
  for (;;) {
    sockaddr_storage from{};
    int n = sizeof from;
    const SOCKET c = accept(s, (sockaddr*)&from, &n);
    if (c == INVALID_SOCKET) { Sleep(200); continue; }
    // Şifreler sırayla sınanır (yanlışında 1 saniye beklenir); bağlananların işi ayrı ayrı yürür
    std::string err;
    std::shared_ptr<Channel> ch = Channel::accept(c, key, err);
    if (!ch) { say("bağlantı reddedildi: " + err); continue; }
    std::thread([ch] {
      const std::string who = ch->peer();
      say("bağlandı: " + who);
      serve(*ch);
      say("bağlantı kapandı: " + who);
    }).detach();
  }
}
