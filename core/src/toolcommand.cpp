// Dışarıdan gelen açık kaynak VMProtect araçları (third_party/vmp-araclari, derle.bat kaynaktan derler):
// NoVmp, VMPAttack: açılmış dosyadaki sanal fonksiyonları VTIL'e çevirir (VMP 3.0-3.5 için yazıldı)
// Mergen: bir fonksiyonu LLVM IR'a çevirir (VMP 3.8+, LLVM 18 ile derlenir)
// VMPDump, vmpfix: hata ayıklanan çalışan süreçte içe aktarmaları onarır (VMPDump bir de döküm yazar)
// Durağan araçlara incelenen görüntünün (paketliyse açılmış hâlinin) kopyası verilir; incelenen dosya çalıştırılmaz.
#include <windows.h>

#include <algorithm>
#include <chrono>
#include <filesystem>

#include "live.h"

namespace nester {
namespace fs = std::filesystem;

extern const char* const kToolHelp;
const char* const kToolHelp =
    "vmp-araclar                 dış VMProtect çözücüleri: hangisi var, ne yapar\n"
    "vmp-novmp [F...] [-noopt]   NoVmp: sanal fonksiyonları VTIL'e çevirir (F yoksa hepsi; VMP 3.0-3.5)\n"
    "vmp-attack                  VMPAttack: sanal fonksiyonları VTIL'e çevirir (VMP 3.x)\n"
    "vmp-mergen F                Mergen: fonksiyonu LLVM IR'a çevirir (VMP 3.8+)\n"
    "vmp-dump [MODÜL] [-ep=RVA]  VMPDump: hata ayıklanan süreci döker, içe aktarmaları onarır\n"
    "vmp-fix [MODÜL]             vmpfix: hata ayıklanan süreçte içe aktarma çağrılarını onarır\n";

namespace {

struct Tool {
  const char* cmd;
  const wchar_t* exe;
  const char* what;
};
constexpr Tool kTools[] = {
    {"vmp-novmp", L"NoVmp.exe", "NoVmp (can1357, GPL-3.0): VMP 3.0-3.5 x64 sanal fonksiyonlarını VTIL'e çevirir"},
    {"vmp-attack", L"VMPAttack.exe", "VMPAttack (0xnobody, GPL-3.0): VMP 3.x x64 sanal fonksiyonlarını VTIL'e çevirir"},
    {"vmp-mergen", L"lifter.exe", "Mergen (NaC-L, GPL-3.0): fonksiyonu LLVM IR'a çevirir; VMP 3.8+ ve Themida denendi"},
    {"vmp-dump", L"VMPDump.exe", "VMPDump (0xnobody, GPL-3.0): çalışan süreci döker, VMP içe aktarma kalıplarını onarır"},
    {"vmp-fix", L"vmpfix.exe", "vmpfix (archercreat, Unlicense): çalışan süreçte VMP 2.0-3.x içe aktarma çağrılarını onarır"},
};

// Paketle gelen yer araclar\, geliştirirken derle.bat'ın çıktısı (build-*\bin -> build-vmp\bin)
std::wstring toolPath(const wchar_t* exe) {
  const fs::path here = moduleDir();
  std::error_code ec;
  for (const fs::path& p : {here / L"araclar" / exe, here.parent_path().parent_path() / L"build-vmp" / L"bin" / exe})
    if (fs::is_regular_file(p, ec)) return p.wstring();
  return {};
}

std::string clipOut(const std::string& s, size_t n) {
  if (s.size() <= n) return s;
  size_t k = n;
  while (k && ((u8)s[k] & 0xC0) == 0x80) k--;
  return s.substr(0, k) + std::format("\n… {} bayt daha (tamamı çıktı dosyasında)\n", s.size() - k);
}

// Aracı çalıştırır: girdi boş, çıktı ve hata tek boruda, pencere yok, düşük öncelik, süre dolunca öldürülür
bool runTool(const std::wstring& exe, const std::wstring& args, const std::wstring& dir, int seconds, std::string& out, DWORD& code, std::string& err) {
  SECURITY_ATTRIBUTES sa{sizeof sa, nullptr, TRUE};
  HANDLE r = nullptr, w = nullptr;
  if (!CreatePipe(&r, &w, &sa, 1 << 16)) return err = "boru açılamadı", false;
  SetHandleInformation(r, HANDLE_FLAG_INHERIT, 0);
  HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
  // Yalnız bu üç tutamaç geçer: Neşter'in öteki tutamaçları araçta açık kalmasın
  HANDLE pass[3] = {nul, w, w};
  const int passCount = nul != INVALID_HANDLE_VALUE ? 2 : 1;
  SIZE_T room = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &room);
  std::vector<u8> list(room);
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof si, si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = nul != INVALID_HANDLE_VALUE ? nul : nullptr, si.StartupInfo.hStdOutput = si.StartupInfo.hStdError = w;
  si.lpAttributeList = (LPPROC_THREAD_ATTRIBUTE_LIST)list.data();
  PROCESS_INFORMATION pi{};
  std::wstring line = L"\"" + exe + L"\" " + args;
  const BOOL ok = InitializeProcThreadAttributeList(si.lpAttributeList, 1, 0, &room) &&
                  UpdateProcThreadAttribute(si.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, passCount == 2 ? pass : pass + 1, sizeof(HANDLE) * (size_t)passCount, nullptr, nullptr) &&
                  CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS | EXTENDED_STARTUPINFO_PRESENT, nullptr, dir.c_str(), &si.StartupInfo, &pi);
  const DWORD e = GetLastError();
  DeleteProcThreadAttributeList(si.lpAttributeList);
  CloseHandle(w);
  if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
  if (!ok) return CloseHandle(r), err = std::format("araç başlatılamadı (hata {})", e), false;
  CloseHandle(pi.hThread);
  const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
  bool late = false;
  char b[8192];
  for (;;) {
    DWORD have = 0;
    if (!PeekNamedPipe(r, nullptr, 0, nullptr, &have, nullptr)) break;  // araç borunun ucunu kapattı
    if (have) {
      DWORD k = 0;
      if (!ReadFile(r, b, std::min<DWORD>(have, sizeof b), &k, nullptr) || !k) break;
      if (out.size() < (64u << 20)) out.append(b, k);
      continue;
    }
    if (WaitForSingleObject(pi.hProcess, 50) == WAIT_OBJECT_0) {
      // bitti: boruda kalanlar
      while (PeekNamedPipe(r, nullptr, 0, nullptr, &have, nullptr) && have) {
        DWORD k = 0;
        if (!ReadFile(r, b, std::min<DWORD>(have, sizeof b), &k, nullptr) || !k) break;
        if (out.size() < (64u << 20)) out.append(b, k);
      }
      break;
    }
    if (std::chrono::steady_clock::now() > until) {
      TerminateProcess(pi.hProcess, 1), late = true;
      WaitForSingleObject(pi.hProcess, 5000);
      break;
    }
  }
  WaitForSingleObject(pi.hProcess, 5000);
  code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hProcess), CloseHandle(r);
  out = cleanUtf8(out);
  if (late) err = std::format("{} saniyede bitmedi, durduruldu", seconds);
  return true;
}

// Her çalıştırmaya boş bir klasör: %TEMP%\nester-araclar\<araç>-<zaman>
std::wstring workDir(const char* tool) {
  wchar_t t[MAX_PATH + 1];
  const DWORD n = GetTempPathW(MAX_PATH + 1, t);
  fs::path p = n ? fs::path(std::wstring(t, n)) : fs::temp_directory_path();
  p /= L"nester-araclar";
  p /= toWide(std::format("{}-{}-{}", tool, GetCurrentProcessId(), std::chrono::steady_clock::now().time_since_epoch().count()));
  makeFolder(p.wstring());
  return p.wstring();
}

// Klasördeki dosyalar (göreli yol, boy), adlarına göre
std::vector<std::pair<std::wstring, u64>> filesIn(const std::wstring& dir) {
  std::vector<std::pair<std::wstring, u64>> v;
  std::error_code ec;
  for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
    if (it->is_regular_file(ec)) v.push_back({fs::relative(it->path(), dir, ec).wstring(), (u64)it->file_size(ec)});
  std::sort(v.begin(), v.end());
  return v;
}

// Komutun sözcükleri; tırnak içindeki boşluklu yol tek sözcüktür
std::vector<std::string> wordsOf(std::string_view s) {
  std::vector<std::string> v;
  for (;;) {
    while (!s.empty() && isspace((u8)s[0])) s.remove_prefix(1);
    if (s.empty()) return v;
    std::string r;
    if (s[0] == '"') {
      s.remove_prefix(1);
      while (!s.empty() && s[0] != '"') r += s[0], s.remove_prefix(1);
      if (!s.empty()) s.remove_prefix(1);
    } else {
      while (!s.empty() && !isspace((u8)s[0])) r += s[0], s.remove_prefix(1);
    }
    if (!r.empty()) v.push_back(std::move(r));
  }
}

bool isText(const std::wstring& name) {
  const std::wstring x = fs::path(name).extension().wstring();
  for (const wchar_t* k : {L".ll", L".txt", L".log", L".json", L".c", L".asm"})
    if (_wcsicmp(x.c_str(), k) == 0) return true;
  return false;
}

}  // namespace

bool Session::toolCommand(const std::string& cmd, std::string a, std::string& out, bool& known) {
  known = true;
  auto fail = [&](const std::string& s) { return out = s, false; };
  if (cmd == "vmp-araclar") {
    for (const Tool& t : kTools) {
      const std::wstring p = toolPath(t.exe);
      out += std::format("{:<11} {}\n            {}\n", t.cmd, t.what, p.empty() ? "yok: third_party\\vmp-araclari\\derle.bat ile derlenir" : toUtf8(p));
    }
    out += "Neşter'in kendi çözücüsü sanal fonksiyonu kod komutunda kendiliğinden açar; bunlar ikinci görüş ya da eski VMP sürümleri içindir.\n";
    return true;
  }
  const Tool* tool = nullptr;
  for (const Tool& t : kTools)
    if (cmd == t.cmd) tool = &t;
  if (!tool) return known = false, false;
  const std::wstring exe = toolPath(tool->exe);
  if (exe.empty()) return fail(std::format("{} derlenmemiş: third_party\\vmp-araclari\\derle.bat çalıştırılmalı{}", toUtf8(tool->exe), cmd == "vmp-mergen" ? " (Mergen için LLVM 18 ve LLVM_DIR gerekir)" : ""));
  const Program& P = *program;
  const std::vector<std::string> words = wordsOf(a);
  auto address = [&](const std::string& w, u64& va) {
    if (P.find(w, va) && img->contains(va)) return true;
    char* e = nullptr;
    va = strtoull(w.c_str(), &e, 16);
    return !*e && img->contains(va);
  };
  std::wstring args, dir = workDir(tool->cmd), input;
  int limit = 300;
  if (cmd == "vmp-novmp" || cmd == "vmp-attack" || cmd == "vmp-mergen") {
    if (img->file.empty()) return fail("görüntünün dosya hâli yok (bellekten alınmış)");
    if (!img->x64 && cmd != "vmp-mergen") return fail("bu araç yalnız x64 dosyalarla çalışır");
    // Açılmış (ve yamalı) görüntü kopyalanır; araç özgün dosyaya dokunmaz
    std::wstring name = toWide(img->name.empty() ? "girdi.bin" : img->name);
    name = fs::path(name).filename().wstring();
    input = (fs::path(dir) / name).wstring();
    if (!writeFile(input, {(const char*)img->file.data(), img->file.size()})) return fail("geçici kopya yazılamadı");
    args = L"\"" + input + L"\"";
    if (cmd != "vmp-mergen") args += L" -dump";  // VTIL'in metin dökümü de yazılsın (.vtil dosyaları ikili)
    if (cmd == "vmp-novmp") {
      for (const std::string& w : words) {
        if (w[0] == '-') {
          args += L" " + toWide(w);
          continue;
        }
        u64 va = 0;
        if (!address(w, va)) return fail("bulunamadı: " + w);
        args += toWide(std::format(" -vms 0x{:X}", va - img->base));
      }
      if (std::none_of(words.begin(), words.end(), [](const std::string& w) { return w[0] != '-'; })) limit = 1200;
    } else if (cmd == "vmp-mergen") {
      u64 va = 0;
      if (words.empty()) return fail("fonksiyon gerekli: vmp-mergen F");
      if (!address(words[0], va)) return fail("bulunamadı: " + words[0]);
      args += toWide(std::format(" 0x{:X}", va));
    } else {
      limit = 1200;
    }
  } else {  // vmp-dump, vmp-fix: hata ayıklanan süreç
    Debugger& D = debugger();
    if (!D.alive() || !D.pid()) return fail("çalışan süreç yok: önce baslat ya da baglan; paket açılmış olmalı (asıl giriş noktasında ya da sonrasında)");
    std::string mod;
    std::vector<std::string> rest;
    for (const std::string& w : words) (w[0] == '-' ? rest : mod.empty() ? (mod = w, rest) : rest).push_back(w);
    if (!mod.empty()) rest.erase(std::find(rest.begin(), rest.end(), mod));
    if (mod.empty() && img->dll) mod = img->name;  // DLL: süreç rundll32 ya da yükleyici, modül incelenen dosya
    if (cmd == "vmp-dump") {
      args = toWide(std::format("{} \"{}\"", D.pid(), mod));
      for (const std::string& w : rest) args += L" " + toWide(w);
    } else {
      args = toWide(std::format("-p {}", D.pid()));
      if (!mod.empty()) args += toWide(std::format(" -m \"{}\"", mod));
      for (const std::string& w : rest) args += L" " + toWide(w);
    }
    limit = 600;
  }
  std::string text, err;
  DWORD code = 0;
  const auto t0 = std::chrono::steady_clock::now();
  if (!runTool(exe, args, dir, limit, text, code, err)) return fail(err);
  const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  // Araçların sonundaki system("pause") girdi boş olduğundan beklemez, yalnız satırını bırakır
  for (size_t p; (p = text.find("Press any key to continue . . .")) != std::string::npos;) {
    size_t e = p + 31;
    while (e < text.size() && (text[e] == ' ' || text[e] == '\r' || text[e] == '\n')) e++;
    text.erase(p, e - p);
  }
  writeFile((fs::path(dir) / L"cikti.txt").wstring(), text);
  out = std::format("{} {} ({:.1f} sn, çıkış kodu {}{}{})\nklasör: {}\n", toUtf8(tool->exe), toUtf8(args), took, (int)code, err.empty() ? "" : ", ", err, toUtf8(dir));
  out += clipOut(text, 12000);
  if (!out.empty() && out.back() != '\n') out += '\n';
  // Aracın yazdıkları: metin olanların başı gösterilir
  size_t shown = 0;
  for (auto& [f, size] : filesIn(dir)) {
    if (f == L"cikti.txt" || (fs::path(dir) / f).wstring() == input) continue;
    out += std::format("dosya: {} ({} bayt)\n", toUtf8(f), size);
    if (isText(f) && shown < 12000) {
      std::vector<u8> b;
      std::string e2;
      if (readFile((fs::path(dir) / f).wstring(), b, e2)) {
        const std::string s = cleanUtf8({(const char*)b.data(), std::min<size_t>(b.size(), 12000 - shown)});
        out += s + (b.size() > s.size() ? "\n…\n" : "\n");
        shown += s.size();
      }
    }
  }
  if (cmd == "vmp-dump")
    out += "VMPDump dökümü modülün klasörüne <ad>.VMPDump.<uzantı> adıyla yazar; ac DOSYA ile açılabilir.\n";
  return code == 0 && err.empty() ? true : (out += err.empty() ? std::format("araç {} koduyla bitti\n", (int)code) : "", true);
}

}  // namespace nester
