// Neşter arayüzü - başlangıç. Ayrıca penceresiz senaryo: arayüzü belleğe çizip resmini kaydeder (deneme için).
#include <windows.h>

#include <shellapi.h>

#include <chrono>
#include <fstream>
#include <sstream>

#include "app.h"
#include "bridge.h"
#include "debugwin.h"
#include "platform.h"

namespace app {
void placementFromSettings(plat::Placement& p);
void catchCrashes();
}

namespace {

using namespace app;

void note(const std::string& s) {
  DWORD n = 0;
  const HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
  if (h && h != INVALID_HANDLE_VALUE) WriteFile(h, (s + "\n").c_str(), (DWORD)s.size() + 1, &n, nullptr);
}

void frames(int n) {
  for (int i = 0; i < n; i++) plat::frame();
}

// Yükleme ve arka plan işleri bitene kadar çizer
bool settle(double limit = 120) {
  const auto t0 = std::chrono::steady_clock::now();
  int quiet = 0;
  while (quiet < 12) {
    plat::frame();
    const bool busy = (loading && !loading->done) || codeWork.busy() || slowWork.busy() || comparing() || debugBusy() || ((assistantBusy() || bridgeBusy()) && !bridgeAsk());
    quiet = busy ? 0 : quiet + 1;
    if (busy) Sleep(10);
    if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > limit) return false;
  }
  frames(30);
  return true;
}

ImGuiKey keyOf(const std::string& s) {
  if (s.size() == 1 && s[0] >= 'A' && s[0] <= 'Z') return (ImGuiKey)(ImGuiKey_A + (s[0] - 'A'));
  if (s.size() == 1 && s[0] >= '0' && s[0] <= '9') return (ImGuiKey)(ImGuiKey_0 + (s[0] - '0'));
  if (s.size() >= 2 && s[0] == 'F' && isdigit((unsigned char)s[1])) return (ImGuiKey)(ImGuiKey_F1 + atoi(s.c_str() + 1) - 1);
  static const std::pair<const char*, ImGuiKey> k[] = {{"Tab", ImGuiKey_Tab}, {"Enter", ImGuiKey_Enter}, {"Esc", ImGuiKey_Escape}, {"Bosluk", ImGuiKey_Space}, {"Asagi", ImGuiKey_DownArrow}, {"Yukari", ImGuiKey_UpArrow},
                                                       {"Sag", ImGuiKey_RightArrow}, {"Sol", ImGuiKey_LeftArrow}, {"PgDn", ImGuiKey_PageDown}, {"PgUp", ImGuiKey_PageUp}, {"Home", ImGuiKey_Home}, {"End", ImGuiKey_End}, {"Sil", ImGuiKey_Backspace}};
  for (auto& [n, v] : k)
    if (s == n) return v;
  return ImGuiKey_None;
}

// Her satır bir iş: "ac YOL", "sayfa Asm", "git 140001000", "tikla 100 200 [sag|cift]", "tekerlek -3", "tus Ctrl+P",
// "yaz metin", "bekle", "kare 10", "boyut 1600 900", "tema acik", "resim dosya.png"
int scenario(const std::wstring& file) {
  std::ifstream in(file, std::ios::binary);
  if (!in) return note("Senaryo dosyası açılamadı"), 2;
  std::vector<std::string> lines;
  int w = 1480, h = 920;
  float dpi = 1;
  for (std::string l; std::getline(in, l);) {
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    if (l.empty() || l[0] == '#') continue;
    if (l.starts_with("boyut ")) sscanf(l.c_str() + 6, "%d %d %f", &w, &h, &dpi);
    else lines.push_back(l);
  }
  hidden = true;
  if (!plat::openHidden(w, h, dpi, [] { app::frame(); })) return note("Çizim başlatılamadı"), 3;
  app::start();
  bridgeStart();
  frames(3);
  ImGuiIO& io = ImGui::GetIO();
  int code = 0;
  for (auto& l : lines) {
    std::istringstream s(l);
    std::string op;
    s >> op;
    std::string rest = l.size() > op.size() + 1 ? l.substr(op.size() + 1) : "";
    if (op == "ac") {
      openFile(toWide(rest));
      if (!settle()) note("Süre doldu: " + l), code = 4;
    } else if (op == "karsilastir") {
      rest.empty() ? compareOriginal() : compareWith(toWide(rest));
      if (!settle()) note("Süre doldu: " + l), code = 4;
    } else if (op == "sayfa") {
      static const char* const n[] = {"Home", "Overview", "Asm", "Code", "Graph", "Hex", "Findings", "Strings", "Apis", "Classes", "Types", "Marks", "Patches", "Compare", "Script", "Debug", "Run", "Plugins", "Assistant", "Search", "Settings"};
      bool ok = false;
      for (int i = 0; i < (int)Page::Count; i++)
        if (rest == n[i]) go((Page)i), ok = true;
      if (!ok) note("Bilinmeyen sayfa: " + rest), code = 4;
      if (!settle()) note("Süre doldu: " + l), code = 4;
    } else if (op == "git") {
      u64 va = strtoull(rest.c_str(), nullptr, 16);
      if (rest == "main" && doc) va = doc->p().mainVa;
      go(va);
      settle();
    } else if (op == "fonksiyon") {  // adında geçen ilk fonksiyona git
      bool ok = false;
      for (u32 i = 0; doc && i < doc->p().funcs.size() && !ok; i++)
        if (funcTitle(i).find(rest) != std::string::npos) go(doc->fn(i).va), ok = true;
      if (!ok) note("Fonksiyon yok: " + rest), code = 4;
      settle();
    } else if (op == "tikla" || op == "gezdir") {
      float x = 0, y = 0;
      std::string how;
      s >> x >> y >> how;
      io.AddMousePosEvent(x, y), frames(2);
      if (op == "tikla") {
        const int b = how == "sag" ? 1 : 0;
        for (int i = 0; i < (how == "cift" ? 2 : 1); i++) io.AddMouseButtonEvent(b, true), frames(1), io.AddMouseButtonEvent(b, false), frames(1);
        settle();
      } else {
        for (int i = 0; i < 40; i++) plat::frame(), Sleep(16);
      }
    } else if (op == "surukle") {
      float x = 0, y = 0, x2 = 0, y2 = 0;
      s >> x >> y >> x2 >> y2;
      io.AddMousePosEvent(x, y), frames(2), io.AddMouseButtonEvent(0, true), frames(1);
      for (int i = 1; i <= 8; i++) io.AddMousePosEvent(x + (x2 - x) * (float)i / 8, y + (y2 - y) * (float)i / 8), frames(1);
      io.AddMouseButtonEvent(0, false), settle();
    } else if (op == "sekme") {
      if (!debugTab(rest)) note("Bilinmeyen sekme: " + rest), code = 4;
      settle();
    } else if (op == "tekerlek") {
      io.AddMouseWheelEvent(0, (float)atof(rest.c_str())), settle();
    } else if (op == "tus") {
      bool ctrl = false, shift = false, alt = false;
      for (;;) {
        if (rest.starts_with("Ctrl+")) ctrl = true, rest = rest.substr(5);
        else if (rest.starts_with("Shift+")) shift = true, rest = rest.substr(6);
        else if (rest.starts_with("Alt+")) alt = true, rest = rest.substr(4);
        else break;
      }
      const ImGuiKey k = keyOf(rest);
      io.AddKeyEvent(ImGuiMod_Ctrl, ctrl), io.AddKeyEvent(ImGuiMod_Shift, shift), io.AddKeyEvent(ImGuiMod_Alt, alt), frames(1);
      if (k != ImGuiKey_None) io.AddKeyEvent(k, true), frames(1), io.AddKeyEvent(k, false);
      else for (char c : rest) io.AddInputCharacter((unsigned char)c);
      frames(1), io.AddKeyEvent(ImGuiMod_Ctrl, false), io.AddKeyEvent(ImGuiMod_Shift, false), io.AddKeyEvent(ImGuiMod_Alt, false);
      settle();
    } else if (op == "yaz") {
      io.AddInputCharactersUTF8(rest.c_str()), settle();
    } else if (op == "bekle") {
      if (!settle()) note("Süre doldu"), code = 4;
    } else if (op == "kare") {
      frames(std::max(1, atoi(rest.c_str())));
    } else if (op == "uyu") {
      const auto t = std::chrono::steady_clock::now() + std::chrono::milliseconds(atoi(rest.c_str()));
      while (std::chrono::steady_clock::now() < t) plat::frame(), Sleep(10);
    } else if (op == "tema") {
      cfg.dark = rest != "acik", ui::theme(cfg.dark), ui::apply(plat::dpi() * cfg.zoom), frames(4);
    } else if (op == "ayar") {
      std::string k;
      int v = 1;
      s >> k >> v;
      if (k == "yan") cfg.split = v != 0;
      if (k == "bayt") cfg.bytes = v != 0;
      if (k == "bilgi") cfg.info = v != 0;
      if (k == "menu") cfg.nav = v != 0;
      if (k == "kitaplik") cfg.library = v != 0;
      if (k == "ayikla_c") cfg.dbgC = v != 0;
      if (k == "dusunme") cfg.aiEffort = rest.substr(rest.find(' ') + 1);
      settle();
    } else if (op == "asistan") {
      for (size_t i; (i = rest.find("\\n")) != rest.npos;) rest.replace(i, 2, "\n");
      assistantSend(rest), settle();
    } else if (op == "izin") {  // evet | hep | hayir [en çok kaç saniye beklensin]
      std::string how;
      int sec = 0;
      s >> how >> sec;
      const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(sec);
      while (!bridgeAsk() && std::chrono::steady_clock::now() < end) plat::frame(), Sleep(10);
      if (const auto a = bridgeAsk()) bridgeAnswer(a->no, how != "hayir", how == "hep"), note("izin " + how + ": " + a->command);
      else note("İzin sorusu yok"), code = 4;
      if (!sec) settle();
    } else if (op == "betik") {
      loadScript(toWide(rest)), settle();
    } else if (op == "betik-ac") {  // Betik sayfasına
      openScript(toWide(rest)), settle();
    } else if (op == "komut") {  // oturum komutu (command.cpp)
      std::string out;
      if (!doc || !doc->s->command(rest, out)) note("Komut olmadı: " + rest + " -> " + out), code = 4;
      settle();
    } else if (op == "resim") {
      frames(2);
      if (!plat::savePng(toWide(rest))) note("Resim yazılamadı: " + rest), code = 5;
      else note("resim " + rest);
    } else {
      note("Bilinmeyen iş: " + op), code = 4;
    }
  }
  assistantStop(), bridgeStop();
  leaveDebug(true);
  codeWork.clear(), slowWork.clear();
  while (codeWork.busy() || slowWork.busy() || debugWork.busy()) Sleep(5);
  loading.reset(), doc.reset();
  plat::close();
  return code;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
  int n = 0;
  wchar_t** a = CommandLineToArgvW(GetCommandLineW(), &n);
  std::wstring file, scene;
  for (int i = 1; i < n; i++) {
    if (!wcscmp(a[i], L"--senaryo") && i + 1 < n) scene = a[++i];
    else file = a[i];
  }
  LocalFree(a);
  hidden = !scene.empty();
  catchCrashes();
  if (hidden) return scenario(scene);
  loadSettings();
  plat::Placement at;
  placementFromSettings(at);
  if (!plat::open(L"Neşter", at, [] { app::frame(); })) {
    MessageBoxW(nullptr, L"Pencere açılamadı. Ekran kartı sürücüsü Direct3D 11 desteklemiyor olabilir.", L"Neşter", MB_ICONERROR);
    return 1;
  }
  app::start();
  bridgeStart();
  if (!file.empty()) openFile(file);
  plat::run();
  if (loading) loading->cancel = true;
  assistantStop(), bridgeStop();
  leaveDebug(true);
  codeWork.clear(), slowWork.clear();
  while (codeWork.busy() || slowWork.busy() || debugWork.busy()) Sleep(5);
  loading.reset(), doc.reset();
  plat::close();
  return 0;
}
