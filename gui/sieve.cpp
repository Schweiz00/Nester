// Neşter arayüzü - bellek denetimi: çalışan programların belleğinde, dosyalarında olmayan kod
#include <algorithm>
#include <filesystem>

#include "app.h"
#include "debugwin.h"
#include "platform.h"

using namespace ui;

namespace app {
namespace {

Debugger& dbg() { return doc->s->debugger(); }
ImU32 tone(int level) { return level >= 3 ? C.bad : level == 2 ? C.warn : C.off; }
void wrapped(const std::string& s, ImU32 c, Face f, float size) {
  Use u(f, size);
  ImGui::PushStyleColor(ImGuiCol_Text, c);
  ImGui::PushTextWrapPos(0);
  ImGui::TextUnformatted(s.c_str(), s.c_str() + s.size());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

// Düğmenin yanındaki yazı, düğmeyle aynı hizada
void beside(const char* s) {
  ImGui::SameLine(0, px(12));
  ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(6));
  dimText(s);
}

// Bir sürecin bulguları. least: en az önem; live: adresler hata ayıklanan programın, tıklanınca belleği açılır
void findings(const SieveProcess& p, int least, bool live) {
  int id = 0;
  for (const SieveFinding& f : p.found) {
    const SieveNote n = SieveScan::note(p, f);
    if (n.level < least) continue;
    ImGui::PushID(id++);
    const ImVec2 at = ImGui::GetCursorScreenPos();
    ImGui::GetWindowDrawList()->AddCircleFilled({at.x + px(5), at.y + px(11)}, px(4), tone(n.level));
    ImGui::SetCursorScreenPos({at.x + px(18), at.y});
    ImGui::BeginGroup();
    wrapped(n.title, C.text, Face::Bold, 15.5f);
    wrapped(n.text, C.dim, Face::Text, 14.5f);
    int shown_ = 0;
    for (const SievePatch& x : f.patches) {
      if (!x.to && x.func.empty()) continue;
      if (shown_++ == 10) { wrapped("...", C.off, Face::Mono, 13.5f); break; }
      wrapped((x.func.empty() ? "+" + hex(x.rva) : shown(x.func)) + (x.to ? "  ->  " + (x.where.empty() ? hex(x.to) : shown(x.where)) : "  değiştirilmiş"), x.side.empty() && x.to ? C.warn : C.dim, Face::Mono, 13.5f);
    }
    gap(1);
    if (live) {
      if (button(hex(f.at).c_str(), Look::Outline, Ico::Memory)) liveMemory(f.at);
      tip("Bellekte göster");
      ImGui::SameLine(0, px(8));
    }
    std::error_code ec;
    if (!f.dump.empty() && std::filesystem::exists(toWide(f.dump), ec)) {
      if (button("Neşter'de aç", Look::Outline, Ico::Doc)) later([path = toWide(f.dump)] { openFile(path); });
      tip("Bellekten dosyaya çıkarılan kodu açar");
      ImGui::SameLine(0, px(8));
      if (button("Klasörünü aç", Look::Plain, Ico::Folder)) plat::showInFolder(toWide(f.dump));
    } else if (!live) {
      wrapped(hex(f.at), C.off, Face::Mono, 13.5f);
    } else {
      ImGui::NewLine();
    }
    ImGui::EndGroup();
    gap(6);
    ImGui::PopID();
  }
}
std::string fileOf(const std::string& p) { return p.substr(p.find_last_of("\\/") + 1); }

struct Local {
  Sieve all, one;
  SieveScan scan;
  u64 seen = 0, seenOne = 0;
  std::vector<size_t> order;
  bool open = false, quiet = false, started = false;
  u32 busyPid = 0;
  std::string error;
};
Local& local() {
  static Local w;
  return w;
}
void startLocal() {
  Local& W = local();
  W.all.onChange([] { plat::wake(); }), W.one.onChange([] { plat::wake(); });
  W.error.clear(), W.scan = {}, W.order.clear(), W.busyPid = 0;
  W.started = W.all.start(0, false, false, W.error);
}
void sortLocal() {
  Local& W = local();
  W.order.resize(W.scan.list.size());
  for (size_t i = 0; i < W.order.size(); i++) W.order[i] = i;
  std::stable_sort(W.order.begin(), W.order.end(), [&](size_t a, size_t b) { return SieveScan::level(W.scan.list[a]) > SieveScan::level(W.scan.list[b]); });
}

}  // namespace

bool sieveFound(const SieveScan& s) {
  return std::any_of(s.list.begin(), s.list.end(), [](const SieveProcess& p) { return p.state != "tamam" || SieveScan::level(p) >= 1; });
}
void sieveFindings(const SieveScan& s, u32 live) {
  const auto many = std::count_if(s.list.begin(), s.list.end(), [](const SieveProcess& p) { return p.state != "tamam" || SieveScan::level(p) >= 1; });
  for (const SieveProcess& p : s.list) {
    if (p.state == "tamam" && SieveScan::level(p) < 1) continue;
    ImGui::PushID((int)p.pid);
    if (many > 1 || p.state != "tamam") {
      wrapped(std::format("{}  ({})", fileOf(p.path), p.pid) + (p.state == "tamam" ? "" : "  " + SieveScan::stateText(p)), C.text, Face::Bold, 16);
      gap(3);
    }
    findings(p, 1, live && p.pid == live);
    ImGui::PopID();
  }
}

void sieveTab(ImVec2 z) {
  static u64 version = ~0ull;
  static const RunData* of = nullptr;
  static SieveScan scan;
  const RunData& R = dbg().data();
  if (&R != of || R.version() != version) of = &R, version = R.version(), scan = R.sieve();
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(16), px(12)});
  ImGui::BeginChild("denetim", z, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const bool busy = !scan.empty() && !scan.over;
  if (busy) {
    if (button("Vazgeç", Look::Outline, Ico::Close)) std::thread([d = doc] { d->s->debugger().skipInspect(); }).detach();
    beside("Belleği denetleniyor");
    plat::every(200);
  } else {
    if (button("Şimdi denetle", Look::Outline, Ico::Shield, 0, debugAlive())) act("denetim", [](Debugger& D, std::string& e) { return D.inspect(false, e); });
    tip("Programın ve başlattığı süreçlerin belleğinde, dosyalarında olmayan kodu arar; bulduğunu dosyaya çıkarır");
    beside("Program kapanırken kendiliğinden de denetlenir.");
  }
  gap(8);
  sieveFindings(scan, debugAlive() ? dbg().pid() : 0);
  if (!sieveFound(scan) && !busy) dimText(scan.list.empty() ? "Bu programın belleği daha denetlenmedi." : "Belleğinde dosyasında olmayan kod bulunmadı.", true);
  ImGui::EndChild();
}

void openSieve() {
  Local& W = local();
  W.open = true;
  if (!W.started) startLocal();
}
bool sieveOpen() { return local().open; }

// Ana sayfada: bu bilgisayarda çalışan bütün programlar
void drawSieve(ImVec2 z) {
  Local& W = local();
  if (W.all.version() != W.seen) W.seen = W.all.version(), W.scan = W.all.get(), sortLocal();
  if (W.busyPid && W.one.version() != W.seenOne) {
    W.seenOne = W.one.version();
    if (!W.one.busy()) {  // dökümleriyle yeniden tarandı: satırı yenilenir
      for (auto& p : W.one.get().list)
        if (p.pid == W.busyPid && p.state == "tamam")
          for (auto& q : W.scan.list)
            if (q.pid == p.pid) q = p;
      W.busyPid = 0, sortLocal();
    }
  }
  const bool busy = W.all.busy();
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float w = std::min(px(980), z.x - px(24));
  ImGui::SetCursorScreenPos({at.x + std::floor((z.x - w) / 2), at.y + px(12)});
  beginCard("denetim", {w, z.y - px(24)}, 22);
  if (iconButton("geri", Ico::Left, "Ana sayfa")) W.open = false;
  ImGui::SameLine(0, px(10));
  title("Çalışan programların belleği");
  gap(4);
  dimText("Dosyasında olmayan kod: içi değiştirilmiş programlar, gizli DLL'ler, kabuk kodları, kancalar. Hiçbir program değiştirilmez.", true);
  gap(6);
  size_t bad = 0, usual = 0, denied = 0, looked = 0;
  for (auto& p : W.scan.list) {
    const int l = SieveScan::level(p);
    bad += l >= 2, usual += l == 1, denied += p.state == "izin", looked += p.state == "tamam";
  }
  if (busy) {
    bar({ImGui::GetContentRegionAvail().x, px(6)}, W.scan.total ? (float)W.scan.done / (float)W.scan.total : 0, C.accent);
    gap(2);
    if (button("Vazgeç", Look::Outline, Ico::Close)) W.all.stop();
    beside(std::format("{} / {} süreç", W.scan.done, W.scan.total).c_str());
    plat::every(200);
  } else {
    if (button("Yeniden denetle", Look::Outline, Ico::Refresh)) startLocal();
    beside(!W.error.empty() ? W.error.c_str() : std::format("{} süreç denetlendi, {}{}", looked, bad ? std::format("{} tanesinde şüpheli kod var", bad) : "şüpheli kod bulunmadı", denied ? std::format("; {} sürece Windows izin vermedi", denied) : "").c_str());
  }
  if (usual) {
    gap(4);
    toggle(std::format("Olağan görünenleri de göster ({})", usual).c_str(), W.quiet, "Tarayıcıların kendi korumaları, .NET ve JavaScript motorlarının ürettiği kod, sürücülerin kancaları");
  }
  gap(6), line(), gap(6);
  ImGui::BeginChild("liste", {0, 0}, 0, ImGuiWindowFlags_NoNav);
  for (const size_t i : W.order) {
    const SieveProcess& p = W.scan.list[i];
    if (SieveScan::level(p) < (W.quiet ? 1 : 2)) break;
    ImGui::PushID((int)p.pid);
    wrapped(std::format("{}  ({}, {} bit)", fileOf(p.path), p.pid, p.x64 ? 64 : 32), C.text, Face::Bold, 16.5f);
    wrapped(p.path, C.off, Face::Text, 13.5f);
    gap(3);
    const bool dumped = std::any_of(p.found.begin(), p.found.end(), [](auto& f) { return !f.dump.empty(); });
    if (!dumped && std::any_of(p.found.begin(), p.found.end(), [](auto& f) { return f.kind == "yerine" || f.kind == "gizli" || f.kind == "kod" || f.kind == "acilmis"; })) {
      if (button(W.busyPid == p.pid ? "Çıkarılıyor" : "Bulunan kodu dosyaya çıkar", Look::Outline, Ico::Export, 0, !busy && !W.busyPid))
        if (W.one.start(p.pid, false, true, W.error)) W.busyPid = p.pid;
      gap(4);
    }
    findings(p, W.quiet ? 1 : 2, false);
    gap(2), line(), gap(6);
    ImGui::PopID();
  }
  ImGui::EndChild();
  endCard();
}

}  // namespace app
