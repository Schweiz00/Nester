// nester-kur.exe - Neşter'in kurulumu ve kaldırılması.
//
// Tek dosya: paketlenince programın dosyaları sıkıştırılıp bu exe'nin içine (RCDATA 1) konur. İçinde paket yoksa kaldırma
// programıdır; kurulan klasörde kaldir.exe adıyla durur ve yanındaki kurulum.txt'de yazan dosyaları siler.
//
//   nester-kur.exe --paketle KLASÖR ÇIKTI.exe      KLASÖR'deki dosyalardan kurulum programı yapar
//   Nester-Kur.exe [--sessiz] [--klasor YOL] [--masaustu] [--kisayolsuz]
//   kaldir.exe [--sessiz]
//
// Kurulum yönetici hakkı istemez: yalnız o kullanıcının klasörüne, Başlat menüsüne ve kaldırma listesine yazar.
// Paket: SHA-256 (32), açılmış boy (8), LZMS. Açılmış hâli her dosya için: u32 ad boyu, u64 boy, ad (UTF-8), baytlar.
#include <windows.h>
#include <bcrypt.h>
#include <commctrl.h>
#include <compressapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <set>
#include <span>
#include <string>
#include <thread>
#include <vector>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "cabinet.lib")
#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "ole32.lib")
#pragma comment(lib, "shell32.lib")
#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")

namespace fs = std::filesystem;
using Microsoft::WRL::ComPtr;
using u8 = uint8_t;
using u32 = uint32_t;
using u64 = uint64_t;

static const wchar_t* const kProgram = L"Nester.exe";
static const wchar_t* const kRemover = L"kaldir.exe";
static const wchar_t* const kList = L"kurulum.txt";
static const wchar_t* const kLink = L"Neşter.lnk";
static const wchar_t* const kKey = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Nester";
static const wchar_t* const kVersion = L"1.0.1";

static std::string narrow(std::wstring_view w) {
  std::string r(w.size() * 3, 0);
  r.resize(w.empty() ? 0 : (size_t)WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), r.data(), (int)r.size(), nullptr, nullptr));
  return r;
}
static std::wstring widen(std::string_view s) {
  std::wstring r(s.size(), 0);
  r.resize(s.empty() ? 0 : (size_t)MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size()));
  return r;
}
static std::wstring reason(DWORD e) {  // Windows'un hata açıklaması
  wchar_t b[512];
  std::wstring r(b, FormatMessageW(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, nullptr, e, 0, b, 512, nullptr));
  while (!r.empty() && r.back() <= L' ') r.pop_back();
  return r.empty() ? std::format(L"hata {}", e) : r;
}
static fs::path self() {
  std::wstring b(32768, 0);
  b.resize(GetModuleFileNameW(nullptr, b.data(), (DWORD)b.size()));
  return b;
}
static fs::path known(const KNOWNFOLDERID& id) {
  wchar_t* p = nullptr;
  const fs::path r = SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p)) ? p : L"";
  CoTaskMemFree(p);
  return r;
}
static bool readAll(const fs::path& p, std::string& s) {
  std::ifstream f(p, std::ios::binary);
  if (!f) return false;
  s.assign(std::istreambuf_iterator<char>(f), {});
  return !f.bad();
}
static void sha256(std::span<const char> d, u8* h) { BCryptHash(BCRYPT_SHA256_ALG_HANDLE, nullptr, 0, (u8*)d.data(), (ULONG)d.size(), h, 32); }

// ---------------------------------------------------------------- paket

struct File {
  std::wstring name;
  std::string_view data;
};

static std::span<const char> inside() {  // bu exe'nin içindeki paket; yoksa boş
  const HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(1), RT_RCDATA);
  const HGLOBAL h = r ? LoadResource(nullptr, r) : nullptr;
  return h ? std::span((const char*)LockResource(h), SizeofResource(nullptr, r)) : std::span<const char>{};
}

static bool pack(const fs::path& dir, const fs::path& out, std::wstring& err) {
  std::vector<fs::path> files;
  std::error_code ec;
  for (fs::recursive_directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec))
    if (i->is_regular_file()) files.push_back(i->path());
  if (ec || files.empty()) return err = L"klasör okunamadı ya da boş: " + dir.wstring(), false;
  std::sort(files.begin(), files.end());
  std::string plain;
  auto add = [&](const std::string& name, const std::string& data) {
    const u32 n = (u32)name.size();
    const u64 z = data.size();
    plain.append((const char*)&n, 4).append((const char*)&z, 8).append(name).append(data);
  };
  std::string d;
  for (const fs::path& p : files) {
    if (!readAll(p, d)) return err = L"okunamadı: " + p.wstring(), false;
    add(narrow(fs::relative(p, dir, ec).generic_wstring()), d);
  }
  if (!readAll(self(), d)) return err = L"kurulum programı kendini okuyamadı", false;
  add(narrow(kRemover), d);

  COMPRESSOR_HANDLE c = nullptr;
  DWORD block = 64u << 20;
  SIZE_T n = 0;
  std::string packed;
  bool ok = CreateCompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &c) && SetCompressorInformation(c, COMPRESS_INFORMATION_CLASS_BLOCK_SIZE, &block, sizeof block);
  if (ok) {
    Compress(c, plain.data(), plain.size(), nullptr, 0, &n);
    packed.resize(n + 40);
    ok = Compress(c, plain.data(), plain.size(), packed.data() + 40, n, &n);
    packed.resize(n + 40);
  }
  if (!ok) err = L"sıkıştırılamadı: " + reason(GetLastError());
  if (c) CloseCompressor(c);
  if (!ok) return false;
  const u64 size = plain.size();
  memcpy(packed.data() + 32, &size, 8);
  sha256({packed.data() + 32, packed.size() - 32}, (u8*)packed.data());

  if (!CopyFileW(self().c_str(), out.c_str(), FALSE)) return err = L"yazılamadı: " + out.wstring() + L": " + reason(GetLastError()), false;
  const HANDLE u = BeginUpdateResourceW(out.c_str(), FALSE);
  ok = u && UpdateResourceW(u, RT_RCDATA, MAKEINTRESOURCEW(1), MAKELANGID(LANG_NEUTRAL, SUBLANG_NEUTRAL), packed.data(), (DWORD)packed.size());
  if (u && !EndUpdateResourceW(u, !ok)) ok = false;
  if (!ok) err = L"paket exe'ye konamadı: " + reason(GetLastError()), DeleteFileW(out.c_str());
  return ok;
}

static bool unpack(std::string& plain, std::vector<File>& files, std::wstring& err) {
  const auto s = inside();
  u8 h[32]{};
  if (s.size() > 40) sha256(s.subspan(32), h);
  if (s.size() <= 40 || memcmp(h, s.data(), 32)) return err = L"Kurulum dosyası bozuk ya da yarım inmiş: yeniden indir.", false;
  u64 n;
  memcpy(&n, s.data() + 32, 8);
  plain.resize((size_t)n);
  DECOMPRESSOR_HANDLE d = nullptr;
  SIZE_T got = 0;
  bool ok = CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &d) && Decompress(d, s.data() + 40, s.size() - 40, plain.data(), plain.size(), &got) && got == n;
  if (!ok) err = L"Paket açılamadı: " + reason(GetLastError());
  if (d) CloseDecompressor(d);
  for (size_t i = 0; ok && i < plain.size();) {
    u32 k = 0;
    u64 z = 0;
    if (plain.size() - i < 12) return err = L"Paket bozuk.", false;
    memcpy(&k, &plain[i], 4), memcpy(&z, &plain[i + 4], 8), i += 12;
    if (k > plain.size() - i || z > plain.size() - i - k) return err = L"Paket bozuk.", false;
    const std::wstring name = widen({&plain[i], k});
    if (name.empty() || name.find(L"..") != name.npos || name.find(L':') != name.npos || name[0] == L'/') return err = L"Paket bozuk.", false;
    files.push_back({name, {&plain[i + k], (size_t)z}}), i += k + (size_t)z;
  }
  return ok;
}

// ---------------------------------------------------------------- dosyalar

static bool busy(const fs::path& p) {  // çalışan programın dosyası yazmaya açılamaz
  const HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
  const DWORD e = GetLastError();
  if (h != INVALID_HANDLE_VALUE) return CloseHandle(h), false;
  return e == ERROR_SHARING_VIOLATION;
}

static bool place(const fs::path& p, std::string_view data, std::wstring& err) {
  const std::wstring fresh = p.wstring() + L".yeni";
  std::error_code ec;
  fs::create_directories(p.parent_path(), ec);
  const HANDLE h = CreateFileW(fresh.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  bool ok = h != INVALID_HANDLE_VALUE;
  for (size_t i = 0; ok && i < data.size();) {
    DWORD n = 0;
    ok = WriteFile(h, data.data() + i, (DWORD)std::min<size_t>(data.size() - i, 1 << 20), &n, nullptr) && n, i += n;
  }
  DWORD e = ok ? 0 : GetLastError();
  if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
  if (ok && !MoveFileExW(fresh.c_str(), p.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    // Kullanımdaki dosya silinemez ama adı değişir (yapay zekâ uygulamasının açtığı nester-cli.exe gibi): sonraki kurulum siler
    const std::wstring old = std::format(L"{}.{}.eski", p.wstring(), GetTickCount64());
    ok = MoveFileExW(p.c_str(), old.c_str(), 0) && MoveFileExW(fresh.c_str(), p.c_str(), 0);
    e = ok ? 0 : GetLastError();
  }
  if (!ok) DeleteFileW(fresh.c_str()), err = p.wstring() + L" yazılamadı: " + reason(e);
  return ok;
}

static std::vector<std::wstring> listed(const fs::path& dir) {  // önceki kurulumun dosyaları
  std::vector<std::wstring> r;
  std::string s;
  if (!readAll(dir / kList, s)) return r;
  for (size_t i = 0, k; i < s.size(); i = k + 1) {
    k = std::min(s.find('\n', i), s.size());
    std::wstring n = widen(std::string_view(s).substr(i, k - i));
    if (!n.empty() && n.find(L"..") == n.npos && n.find(L':') == n.npos && n[0] != L'/') r.push_back(std::move(n));
  }
  return r;
}
static void sweepOld(const fs::path& dir) {  // kenara çekilmiş eski dosyalar
  std::error_code ec;
  std::vector<fs::path> v;
  for (fs::recursive_directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec))
    if (i->path().extension() == L".eski" || i->path().extension() == L".yeni") v.push_back(i->path());
  for (const fs::path& p : v) DeleteFileW(p.c_str());
}
static void dropFolders(const fs::path& dir) {  // boş kalan klasörler; dolu olan silinmez
  std::set<std::wstring, std::greater<>> v;  // içteki önce
  std::error_code ec;
  for (fs::recursive_directory_iterator i(dir, ec), end; !ec && i != end; i.increment(ec))
    if (i->is_directory(ec) && !i->is_symlink(ec)) v.insert(i->path().wstring());
  for (const std::wstring& n : v) RemoveDirectoryW(n.c_str());
}

// ---------------------------------------------------------------- kısayol ve kaldırma listesi

static bool makeLink(const fs::path& at, const fs::path& target) {
  ComPtr<IShellLinkW> l;
  ComPtr<IPersistFile> f;
  return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) && SUCCEEDED(l->SetPath(target.c_str())) &&
         SUCCEEDED(l->SetWorkingDirectory(target.parent_path().c_str())) && SUCCEEDED(l->SetDescription(L"Program inceleme")) && SUCCEEDED(l.As(&f)) &&
         SUCCEEDED(f->Save(at.c_str(), TRUE));
}
static void dropLink(const fs::path& at, const fs::path& dir) {  // yalnız bu klasörü gösteren kısayol silinir
  ComPtr<IShellLinkW> l;
  ComPtr<IPersistFile> f;
  wchar_t p[MAX_PATH]{};
  if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&l))) && SUCCEEDED(l.As(&f)) && SUCCEEDED(f->Load(at.c_str(), STGM_READ)) &&
      SUCCEEDED(l->GetPath(p, MAX_PATH, nullptr, SLGP_RAWPATH)) && !_wcsicmp(fs::path(p).parent_path().c_str(), dir.c_str()))
    f.Reset(), l.Reset(), DeleteFileW(at.c_str());
}
static std::wstring installed() {  // kuruluysa klasörü
  wchar_t b[1024];
  DWORD n = sizeof b;
  return RegGetValueW(HKEY_CURRENT_USER, kKey, L"InstallLocation", RRF_RT_REG_SZ, nullptr, b, &n) ? L"" : b;
}
static void enlist(const fs::path& dir, u64 size) {
  auto text = [&](const wchar_t* n, const std::wstring& v) { RegSetKeyValueW(HKEY_CURRENT_USER, kKey, n, REG_SZ, v.c_str(), (DWORD)(v.size() + 1) * 2); };
  auto num = [&](const wchar_t* n, DWORD v) { RegSetKeyValueW(HKEY_CURRENT_USER, kKey, n, REG_DWORD, &v, 4); };
  text(L"DisplayName", L"Neşter"), text(L"DisplayVersion", kVersion), text(L"Publisher", L"Neşter");
  text(L"DisplayIcon", (dir / kProgram).wstring()), text(L"InstallLocation", dir.wstring());
  text(L"UninstallString", L"\"" + (dir / kRemover).wstring() + L"\""), text(L"QuietUninstallString", L"\"" + (dir / kRemover).wstring() + L"\" --sessiz");
  num(L"NoModify", 1), num(L"NoRepair", 1), num(L"EstimatedSize", (DWORD)(size / 1024));
}

// ---------------------------------------------------------------- iş

struct Job {
  fs::path dir;
  bool desktop = false, links = true;
  std::atomic<int> done{0};  // binde
  std::atomic<bool> over{false};
  std::wstring error;
};

static bool install(Job& j) {
  std::string plain;
  std::vector<File> files;
  if (busy(j.dir / kProgram)) return j.error = L"Neşter açık: kapat, sonra yeniden dene.", false;
  j.done = 30;
  if (!unpack(plain, files, j.error)) return false;
  j.done = 400;
  std::error_code ec;
  fs::create_directories(j.dir, ec);
  ULARGE_INTEGER room{};
  if (ec) return j.error = L"Klasör açılamadı: " + j.dir.wstring() + L"\n" + reason((DWORD)ec.value()), false;
  if (GetDiskFreeSpaceExW(j.dir.c_str(), &room, nullptr, nullptr) && room.QuadPart < plain.size() + (32u << 20)) return j.error = L"Diskte yer yok: " + std::to_wstring((plain.size() >> 20) + 32) + L" MB gerekiyor.", false;
  const std::vector<std::wstring> before = listed(j.dir);
  std::string list;
  for (const File& f : files) list += narrow(f.name) + '\n';
  // Liste önce yazılır: yarıda kesilirse kaldırma programı yine her dosyayı bilir
  std::string both = list;
  for (const std::wstring& n : before) both += narrow(n) + '\n';
  if (!place(j.dir / kList, both, j.error)) return false;
  size_t sum = 0;
  for (const File& f : files) {
    if (!place(j.dir / fs::path(f.name).make_preferred(), f.data, j.error)) return false;
    sum += f.data.size(), j.done = 400 + (int)(580 * sum / plain.size());
  }
  // Yeni sürümde olmayan eski dosyalar
  std::set<std::wstring> now;
  for (const File& f : files) now.insert(f.name);
  for (const std::wstring& n : before)
    if (!now.contains(n)) DeleteFileW((j.dir / fs::path(n).make_preferred()).c_str());
  sweepOld(j.dir), dropFolders(j.dir);
  if (!place(j.dir / kList, list, j.error)) return false;
  if (j.links) {
    if (!makeLink(known(FOLDERID_Programs) / kLink, j.dir / kProgram)) return j.error = L"Başlat menüsüne kısayol konamadı.", false;
    if (j.desktop) makeLink(known(FOLDERID_Desktop) / kLink, j.dir / kProgram);
    enlist(j.dir, plain.size());
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
  }
  j.done = 1000;
  return true;
}

static bool uninstall(Job& j) {
  std::vector<std::wstring> names = listed(j.dir);
  if (names.empty()) return j.error = L"Kurulum listesi bulunamadı: " + (j.dir / kList).wstring(), false;
  for (const std::wstring& n : names)
    if (const fs::path p = j.dir / fs::path(n).make_preferred(); busy(p))
      return j.error = n == kProgram ? L"Neşter açık: kapat, sonra yeniden dene." : n + L" kullanımda: onu kullanan programı kapat (Claude gibi bir yapay zekâ uygulaması olabilir), sonra yeniden dene.", false;
  size_t k = 0;
  std::wstring left;
  for (const std::wstring& n : names) {
    const fs::path p = j.dir / fs::path(n).make_preferred();
    if (!DeleteFileW(p.c_str()) && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_PATH_NOT_FOUND && left.empty()) left = p.wstring() + L" silinemedi: " + reason(GetLastError());
    j.done = (int)(900 * ++k / names.size());
  }
  if (!left.empty()) return j.error = left, false;  // liste duruyor: yeniden denenebilir
  DeleteFileW((j.dir / kList).c_str()), sweepOld(j.dir), dropFolders(j.dir), RemoveDirectoryW(j.dir.c_str());
  dropLink(known(FOLDERID_Programs) / kLink, j.dir), dropLink(known(FOLDERID_Desktop) / kLink, j.dir);
  if (!_wcsicmp(installed().c_str(), j.dir.c_str())) RegDeleteTreeW(HKEY_CURRENT_USER, kKey);
  j.done = 1000;
  return true;
}

// ---------------------------------------------------------------- pencereler

static fs::path chooseFolder(HWND w) {
  ComPtr<IFileOpenDialog> d;
  ComPtr<IShellItem> i;
  wchar_t* p = nullptr;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return {};
  d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM), d->SetTitle(L"Neşter nereye kurulsun?");
  if (FAILED(d->Show(w)) || FAILED(d->GetResult(&i)) || FAILED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) return {};
  fs::path r = p;
  CoTaskMemFree(p);
  std::error_code ec;
  return fs::is_empty(r, ec) || fs::exists(r / kList, ec) ? r : r / L"Nester";  // dolu bir klasörün içine dağılmasın
}

struct Page {
  std::wstring main, text, check;
  std::vector<TASKDIALOG_BUTTON> buttons;
  const wchar_t* icon = MAKEINTRESOURCEW(1);
  bool checked = false;
  Job* job = nullptr;                        // sürerken çubuk; bitince pencere kendiliğinden kapanır
  std::function<std::wstring(HWND)> link;    // bağlantıya basılınca; yeni metni verir
};
static HRESULT CALLBACK onPage(HWND w, UINT m, WPARAM a, LPARAM, LONG_PTR ref) {
  Page& p = *(Page*)ref;
  if (m == TDN_CREATED) {
    SetForegroundWindow(w);
    if (p.job) SendMessageW(w, TDM_SET_PROGRESS_BAR_RANGE, 0, MAKELPARAM(0, 1000)), SendMessageW(w, TDM_ENABLE_BUTTON, IDCANCEL, FALSE);
  } else if (m == TDN_TIMER && p.job) {
    SendMessageW(w, TDM_SET_PROGRESS_BAR_POS, p.job->done, 0);
    if (p.job->over) SendMessageW(w, TDM_ENABLE_BUTTON, IDCANCEL, TRUE), SendMessageW(w, TDM_CLICK_BUTTON, IDCANCEL, 0);
  } else if (m == TDN_BUTTON_CLICKED && p.job && !p.job->over) {
    return S_FALSE;
  } else if (m == TDN_HYPERLINK_CLICKED && p.link) {
    p.text = p.link(w), SendMessageW(w, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, (LPARAM)p.text.c_str());
  }
  (void)a;
  return S_OK;
}
static int show(Page& p) {
  TASKDIALOGCONFIG c{sizeof c};
  c.hInstance = GetModuleHandleW(nullptr);
  c.dwFlags = TDF_ENABLE_HYPERLINKS | TDF_ALLOW_DIALOG_CANCELLATION | (p.job ? TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER : 0) | (p.checked ? TDF_VERIFICATION_FLAG_CHECKED : 0);
  c.pszWindowTitle = L"Neşter", c.pszMainIcon = p.icon, c.pszMainInstruction = p.main.c_str(), c.pszContent = p.text.c_str();
  c.pButtons = p.buttons.data(), c.cButtons = (UINT)p.buttons.size(), c.dwCommonButtons = p.job ? TDCBF_CANCEL_BUTTON : 0;
  if (!p.check.empty()) c.pszVerificationText = p.check.c_str();
  c.pfCallback = onPage, c.lpCallbackData = (LONG_PTR)&p, c.cxWidth = 260;
  int b = IDCANCEL;
  BOOL v = FALSE;
  TaskDialogIndirect(&c, &b, nullptr, &v);
  p.checked = v;
  return b;
}

// İşi çubukla yürütür; olmazsa nedenini söyleyip yeniden denemeyi sorar
static bool run(Job& j, bool (*f)(Job&), const wchar_t* doing, const wchar_t* failed, bool silent) {
  for (;;) {
    j.done = 0, j.over = false, j.error.clear();
    bool ok = false;
    if (silent) {
      ok = f(j);
      if (!ok) {
        const std::string s = narrow(j.error) + "\n";
        DWORD n;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), s.data(), (DWORD)s.size(), &n, nullptr);
      }
      return ok;
    }
    std::thread t([&] {
      const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
      ok = f(j);
      if (SUCCEEDED(com)) CoUninitialize();
      j.over = true;
    });
    Page p{.main = doing, .text = j.dir.wstring(), .job = &j};
    show(p), t.join();
    if (ok) return true;
    Page e{.main = failed, .text = j.error, .buttons = {{100, L"Yeniden dene"}, {IDCANCEL, L"Kapat"}}, .icon = TD_WARNING_ICON};
    if (show(e) != 100) return false;
  }
}

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);  // indirilenler klasöründeki yabancı bir DLL yüklenmesin
  int n = 0;
  wchar_t** v = CommandLineToArgvW(GetCommandLineW(), &n);
  std::vector<std::wstring> a(v + (n > 0), v + n);
  auto has = [&](const wchar_t* k) { return std::find(a.begin(), a.end(), k) != a.end(); };
  auto value = [&](const wchar_t* k) { const auto i = std::find(a.begin(), a.end(), k); return i != a.end() && i + 1 != a.end() ? i[1] : std::wstring(); };
  const bool silent = has(L"--sessiz");
  const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  (void)com;
  Job j;

  if (a.size() == 3 && a[0] == L"--paketle") {
    std::wstring err;
    const bool ok = pack(a[1], a[2], err);
    const std::string s = narrow(err) + "\n";
    DWORD k;
    if (!ok) WriteFile(GetStdHandle(STD_ERROR_HANDLE), s.data(), (DWORD)s.size(), &k, nullptr);
    return !ok;
  }

  if (inside().empty()) {  // kaldırma programı
    std::error_code ec;
    if (const std::wstring at = value(L"--kaldir"); at.empty()) {
      // Çalışan exe kendini silemez: geçici klasördeki kopyası siler
      const fs::path here = self();
      if (!fs::exists(here.parent_path() / kList, ec)) {
        Page p{.main = L"Kurulacak paket bulunamadı", .text = L"Dosya eksik inmiş olabilir: yeniden indir.", .buttons = {{IDCANCEL, L"Kapat"}}, .icon = TD_WARNING_ICON};
        if (!silent) show(p);
        return 1;
      }
      const fs::path copy = fs::temp_directory_path(ec) / L"nester-kaldir.exe";  // orada kalır; adı hep aynı ki birikmesin
      if (!CopyFileW(here.c_str(), copy.c_str(), FALSE)) return 1;
      std::wstring line = std::format(L"\"{}\" --kaldir \"{}\" --bekle {}{}", copy.wstring(), here.parent_path().wstring(), GetCurrentProcessId(), silent ? L" --sessiz" : L"");
      STARTUPINFOW si{sizeof si};
      PROCESS_INFORMATION pi{};
      if (!CreateProcessW(copy.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, copy.parent_path().c_str(), &si, &pi)) return 1;
      AllowSetForegroundWindow(pi.dwProcessId);
      return CloseHandle(pi.hThread), CloseHandle(pi.hProcess), 0;
    } else {
      j.dir = at;
    }
    if (const DWORD pid = wcstoul(value(L"--bekle").c_str(), nullptr, 10))
      if (const HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid)) WaitForSingleObject(h, 10000), CloseHandle(h);
    if (!silent) {
      Page p{.main = L"Neşter kaldırılsın mı?", .text = L"Klasör: " + j.dir.wstring() + L"\n\nNotların, yamaların ve ayarların Belgeler\\Neşter klasöründe kalır.", .buttons = {{100, L"Kaldır"}, {IDCANCEL, L"Vazgeç"}}};
      if (show(p) != 100) return 2;
    }
    if (!run(j, uninstall, L"Neşter kaldırılıyor", L"Neşter kaldırılamadı", silent)) return 1;
    if (!silent) {
      Page p{.main = L"Neşter kaldırıldı", .buttons = {{IDCANCEL, L"Kapat"}}};
      show(p);
    }
    return 0;
  }

  const std::wstring old = installed();
  std::error_code ec;
  const bool update = !old.empty() && fs::exists(fs::path(old) / kProgram, ec);
  j.dir = has(L"--klasor") ? fs::absolute(value(L"--klasor"), ec) : update ? fs::path(old) : known(FOLDERID_LocalAppData) / L"Programs" / L"Nester";
  j.desktop = has(L"--masaustu"), j.links = !has(L"--kisayolsuz");
  if (!silent) {
    u64 size = 0;
    if (inside().size() > 40) memcpy(&size, inside().data() + 32, 8);
    auto text = [&] { return std::format(L"Klasör: {}\n<a href=\"klasor\">Klasörü değiştir</a>\n\n{} MB yer kaplar. Yönetici hakkı ve başka bir kurulum gerekmez.", j.dir.wstring(), size >> 20); };
    Page p{.main = update ? L"Neşter güncellensin mi?" : L"Neşter kurulsun mu?", .text = text(), .check = L"Masaüstüne de kısayol koy", .buttons = {{100, update ? L"Güncelle" : L"Kur"}, {IDCANCEL, L"Vazgeç"}}};
    p.checked = j.desktop || (update && fs::exists(known(FOLDERID_Desktop) / kLink, ec));
    p.link = [&](HWND w) {
      if (const fs::path d = chooseFolder(w); !d.empty()) j.dir = d;
      return text();
    };
    if (show(p) != 100) return 2;
    j.desktop = p.checked;
  }
  if (!run(j, install, L"Neşter kuruluyor", L"Neşter kurulamadı", silent)) return 1;
  if (!silent) {
    Page p{.main = L"Neşter kuruldu", .text = L"Başlat menüsünde Neşter adıyla duruyor.", .buttons = {{100, L"Neşter'i aç"}, {IDCANCEL, L"Kapat"}}};
    if (show(p) == 100) ShellExecuteW(nullptr, nullptr, (j.dir / kProgram).c_str(), nullptr, j.dir.c_str(), SW_SHOWNORMAL);
  }
  return 0;
}
