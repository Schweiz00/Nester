// Neşter arayüzü - Assembly ve C kodu sayfaları, fonksiyon listesi, bilgi paneli
#include <algorithm>
#include <cmath>

#include "app.h"
#include "bridge.h"
#include "debug.h"
#include "nester/trace.h"
#include "platform.h"

using namespace ui;

namespace app {

bool inC() { return here.page == Page::Code || (here.page == Page::Debug && cfg.dbgC); }

namespace {

// ---------------------------------------------------------------- fonksiyon listesi

struct FuncList {
  std::string filter, used = "\x01";
  std::vector<u32> rows;
  u64 version = ~0ull, seen = ~0ull;
  int sort = -1;
  bool library = false;
  float scroll = -1;
  std::shared_ptr<const Overrides> ov;

  static std::string lower(std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
  }
  void build() {
    const Program& p = doc->p();
    used = filter, version = doc->s->version(), sort = cfg.sort, library = cfg.library;
    rows.clear();
    const std::string q = lower(filter);
    std::vector<u8> rank(p.funcs.size(), 0);  // 1: adı, 2: adresi, 3: görevi uyuyor
    std::vector<std::string> names;
    if (sort == 1 || !q.empty()) names.resize(p.funcs.size());
    ov = doc->s->overrides();
    for (u32 i = 0; i < p.funcs.size(); i++) {
      const Function& f = p.funcs[i];
      if (!names.empty()) names[i] = lower(funcTitle(i));
      if (q.empty()) {
        if (!library && (f.library || doc->info(i).kind == FuncKind::Library || doc->info(i).kind == FuncKind::Startup) && f.va != p.mainVa) continue;
        rank[i] = 1;
      } else if (names[i].find(q) != std::string::npos) {
        rank[i] = 1;
      } else if (const auto t = ov->tags.find(f.va); t != ov->tags.end() && lower(t->second).find(q) != std::string::npos) {
        rank[i] = 1;
      } else if (q.size() > 3 && lower(hex(f.va)).find(q) != std::string::npos) {
        rank[i] = 2;
      } else if (q.size() > 2 && lower(doc->info(i).role).find(q) != std::string::npos) {
        rank[i] = 3;
      } else {
        continue;
      }
      rows.push_back(i);
    }
    auto less = [&](u32 a, u32 b) {
      if (rank[a] != rank[b]) return rank[a] < rank[b];
      if (sort == 1) return names[a] < names[b];
      if (sort == 2) return doc->info(a).score > doc->info(b).score;
      if (sort == 3) return p.funcs[a].bytes > p.funcs[b].bytes;
      return a < b;
    };
    std::stable_sort(rows.begin(), rows.end(), less);
  }

  void draw(float w, float h) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(8), px(8)});
    ImGui::BeginChild("fonksiyonlar", {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();
    const float in = ImGui::GetContentRegionAvail().x;
    search("##ara", "Fonksiyon ara", filter, in - px(36));
    ImGui::SameLine(0, px(6));
    if (iconButton("suz", Ico::Filter, "Sıralama ve süzme", true, cfg.library || cfg.sort != 0, 30)) ImGui::OpenPopup("suzgec");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(10)});
    if (ImGui::BeginPopup("suzgec")) {
      caption("SIRALAMA");
      int s = cfg.sort;
      if (segmented("sira", s, {"Adres", "Ad", "Önem", "Boy"})) cfg.sort = s;
      gap(4);
      toggle("Kitaplık fonksiyonlarını göster", cfg.library, "Derleyicinin ve standart kitaplıkların kodu");
      ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
    if (used != filter || version != doc->s->version() || sort != cfg.sort || library != cfg.library) build();
    const int cur = curFunc();
    const float rh = px(24);
    ImGui::BeginChild("satirlar", {0, ImGui::GetContentRegionAvail().y - px(20)}, 0, ImGuiWindowFlags_NoNav);
    if (seen != jump) {  // başka yerden gidilen fonksiyonu listede göster
      seen = jump;
      const auto it = std::find(rows.begin(), rows.end(), (u32)cur);
      if (cur >= 0 && it != rows.end()) {
        const float y = (float)(it - rows.begin()) * rh, top = ImGui::GetScrollY(), vh = ImGui::GetWindowHeight();
        if (y < top || y + rh > top + vh) ImGui::SetScrollY(std::max(0.0f, y - vh * 0.4f));
      }
    }
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
    ImGuiListClipper c;
    c.Begin((int)rows.size(), rh);
    while (c.Step())
      for (int k = c.DisplayStart; k < c.DisplayEnd; k++) {
        const u32 f = rows[(size_t)k];
        const Function& fn = doc->fn(f);
        const ImVec2 p = ImGui::GetCursorScreenPos();
        const float rw = ImGui::GetContentRegionAvail().x;
        ImGui::PushID((int)f);
        const bool r = ImGui::InvisibleButton("f", {std::max(1.0f, rw), rh});
        const bool hov = ImGui::IsItemHovered();
        ImDrawList* d = ImGui::GetWindowDrawList();
        if ((int)f == cur) d->AddRectFilled(p, {p.x + rw, p.y + rh}, C.select, px(6));
        else if (hov) d->AddRectFilled(p, {p.x + rw, p.y + rh}, C.hover, px(6));
        const ImU32 col = kindColor(doc->info(f).kind, fn.library);
        d->AddCircleFilled({p.x + px(10), p.y + rh / 2}, px(2.6f), alpha(col, 0.9f));
        float room = rw - px(24);
        if (cfg.sort == 3) {
          const std::string z = std::to_string(fn.bytes);
          const float zw = ui::width(z, Face::Text, 13);
          ui::text(d, {p.x + rw - zw - px(6), p.y + (rh - lineOf(Face::Text, 13)) / 2}, C.off, z, Face::Text, 13);
          room -= zw + px(8);
        } else if (const auto t = ov->tags.find(fn.va); t != ov->tags.end()) {
          const float zw = std::min(ui::width(t->second, Face::Text, 13), room * 0.45f);
          textClip(d, {p.x + rw - zw - px(6), p.y + (rh - lineOf(Face::Text, 13)) / 2}, zw + 1, C.accent, t->second, Face::Text, 13);
          room -= zw + px(8);
        }
        textClip(d, {p.x + px(20), p.y + (rh - lineOf(Face::Mono, 14)) / 2}, room, (int)f == cur ? C.text : mix(col, C.text, 0.25f), funcTitle(f), Face::Mono, 14);
        if (r) go(fn.va, here.page);
        if (hov && ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) funcTip(f);
        if (ImGui::IsItemClicked(1)) ImGui::OpenPopup("sag");
        if (beginMenu("sag")) {
          if (ImGui::MenuItem("Ad değiştir...", "N")) askRename(fn.va);
          if (ImGui::MenuItem("Etiketle...")) askTag(f);
          if (ImGui::MenuItem("Kullanıldığı yerler...", "X")) askXrefs(fn.va);
          if (ImGui::MenuItem("Değerlerle çağır...")) askCall(fn.va);
          if (ImGui::MenuItem("Adını kopyala")) plat::copyText(funcTitle(f));
          if (ImGui::MenuItem("Adresini kopyala")) plat::copyText(hex(fn.va));
          if (ImGui::MenuItem("Asistana sor...")) askAssistant(fn.va);
          ImGui::Separator();
          if (ImGui::MenuItem("C kodunu aç")) go(fn.va, Page::Code);
          if (ImGui::MenuItem("Assembly'yi aç")) go(fn.va, Page::Asm);
          if (ImGui::MenuItem("Grafiği aç")) go(fn.va, Page::Graph);
          endMenu();
        }
        ImGui::PopID();
      }
    ImGui::PopStyleVar();
    if (rows.empty()) dimText("Eşleşen fonksiyon yok");
    ImGui::EndChild();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const size_t all = doc->p().funcs.size();
    ui::text(ImGui::GetWindowDrawList(), {p.x + px(2), p.y}, C.off, rows.size() == all ? std::format("{} fonksiyon", all) : std::format("{} / {} fonksiyon", rows.size(), all), Face::Text, 13);
    ImGui::EndChild();
  }
};
FuncList g_list;

// ---------------------------------------------------------------- ortak: seçilen parça, ipucu, sağ tık

struct Picked {
  u64 ref = 0;   // Func, Label, Data, String, Import
  u64 va = 0;    // satırın adresi
  int var = -1;
  u64 value = 0; // sayıysa değeri ve boyu
  int size = 0;
  size_t line = 0;
  std::string word;
};
Picked g_pick;
// C sayfasında gösterilen kod: değişkenin düzenleme anahtarı buradan bulunur
std::shared_ptr<const Decompiled> g_shown;
const Decompiled::VarInfo* pickedVar() {
  if (!inC() || !g_shown || g_pick.var == -1 || g_pick.ref || g_pick.size) return nullptr;
  for (auto& v : g_shown->vars)
    if (v.id == g_pick.var) return &v;
  return nullptr;
}
// Değişkenin izi: gösterilen kodun satırlarına uzaklıkları
struct Trace {
  std::shared_ptr<const Decompiled> d;
  std::vector<int> depth;
  std::string name;
  bool forward = false;
  size_t from = 0, count = 0;
};
Trace g_trace;
u64 g_traceSerial = 0;
void startTrace(int var, size_t line, bool forward) {
  if (!g_shown) return;
  g_trace = {};
  g_trace.d = g_shown, g_trace.forward = forward, g_trace.from = line, g_trace.depth = traceVariable(*g_shown, var, line, forward);
  for (auto& v : g_shown->vars)
    if (v.id == var) g_trace.name = v.name;
  for (int k : g_trace.depth) g_trace.count += k > 0;
  g_traceSerial++;
}
void stopTrace() { g_trace = {}, g_traceSerial++; }

// "S1*" -> "S1": çözücünün çıkardığı, henüz kalıcı olmayan yapı
std::string madeStruct(const std::string& text) {
  if (g_shown)
    for (auto& [n, t] : g_shown->structs)
      if (text == n || text.starts_with(n + "*") || text.starts_with(n + "[") || text.starts_with(n + " ")) return n;
  return "";
}

struct Hover {
  u64 key = 0;
  double since = 0;
};
Hover g_hover;

enum : int { kNum = 100 };  // Span::kind: sayı (ref: değeri)

void numberTip(u64 v) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(9)});
  if (ImGui::BeginTooltip()) {
    Use u(Face::Mono, 14);
    auto row = [&](const char* n, const std::string& s) {
      dimText(n);
      ImGui::SameLine(px(74));
      ImGui::TextUnformatted(s.c_str());
    };
    row("onlu", std::to_string(v));
    if (v > 0x7FFFFFFF && v <= 0xFFFFFFFF) row("işaretli", std::to_string((i32)(u32)v));
    else if (v >> 63) row("işaretli", std::to_string((i64)v));
    row("onaltılı", std::format("{:#x}", v));
    if (v < 0x10000) row("ikili", std::format("{:b}", v));
    std::string s;
    bool ok = v > 0x1F;
    for (u64 q = v; q; q >>= 8) {
      const u8 c = (u8)q;
      ok &= c >= 0x20 && c < 0x7F;
      s += (char)c;
    }
    if (ok) row("harf", "'" + s + "'");
    if (v > 0xFFFF && v <= 0xFFFFFFFF) {
      float f;
      const u32 q = (u32)v;
      memcpy(&f, &q, 4);
      if (std::isfinite(f) && std::abs(f) > 1e-6f && std::abs(f) < 1e12f) row("float", std::format("{:g}", f));
    } else if (v > 0xFFFFFFFF) {
      double f;
      memcpy(&f, &v, 8);
      if (std::isfinite(f) && std::abs(f) > 1e-9 && std::abs(f) < 1e18) row("double", std::format("{:g}", f));
    }
    u.done();
    ImGui::EndTooltip();
  }
  ImGui::PopStyleVar();
}

void hover(const LineView::Event& e) {
  if (!e.hovering || !e.span || popupOpen()) {
    if (!e.hovering) g_hover.key = 0;
    return;
  }
  const u64 key = (u64)e.line * 4096 + e.span->pos + 1;
  if (g_hover.key != key) g_hover = {key, ImGui::GetTime()};
  if (e.span->ref && e.span->kind != kNum) ImGui::SetMouseCursor(ImGui::GetIO().KeyCtrl ? ImGuiMouseCursor_Hand : ImGuiMouseCursor_Arrow);
  const double wait = ImGui::GetTime() - g_hover.since;
  if (wait < 0.45) return plat::every((int)((0.46 - wait) * 1000));
  if (e.span->kind == kNum) {
    if (e.span->ref > 9) numberTip(e.span->ref);
  } else if (e.span->ref) {
    refTip(e.span->ref);
  }
}

void pick(const LineView::Event& e, const std::string& word, u64 lineVa) {
  g_pick = {};
  g_pick.va = lineVa, g_pick.word = word, g_pick.line = e.line;
  if (e.span && e.span->kind != kNum) g_pick.ref = e.span->ref, g_pick.var = e.span->var;
  else if (e.span && e.span->var > 0) g_pick.value = e.span->ref, g_pick.size = e.span->var;
}

// from, to: birden çok satır seçiliyse kapladıkları adresler
u64 g_from = 0, g_to = 0;
void contextMenu(const std::string& selected, u64 from = 0, u64 to = 0) {
  g_from = from, g_to = to;
  if (beginMenu("sagtik")) {
    const u64 at = g_pick.ref ? g_pick.ref : g_pick.va;
    if (g_pick.ref) {
      const std::string l = doc->p().label(g_pick.ref);
      dimText(l.size() > 48 ? (l.substr(0, 48) + "...").c_str() : l.c_str());
      ImGui::Separator();
      if (ImGui::MenuItem("Oraya git", "Enter")) go(g_pick.ref);
      if (ImGui::MenuItem("Ad değiştir...", "N")) askRename(g_pick.ref);
      if (ImGui::MenuItem("Kullanıldığı yerler...", "X")) askXrefs(g_pick.ref);
      if (doc->p().importIndex(g_pick.ref) >= 0) {
        if (ImGui::MenuItem(hasStop(g_pick.ref) ? "Bu API'de artık durma" : "Bu API çağrılınca dur")) toggleStop(g_pick.ref);
      } else if (debugAlive() && !doc->img().isCode(g_pick.ref)) {
        if (ImGui::MenuItem("Çalışan bellekte göster")) debugMemory(g_pick.ref);
      }
      if (const int k = doc->p().functionIndex(g_pick.ref); k >= 0 && !doc->fn((u32)k).thunk) {
        if (ImGui::MenuItem("İmzasını değiştir...", "Y")) askProto((u32)k);
      } else if (k < 0 && doc->p().importIndex(g_pick.ref) < 0 && !doc->img().isCode(g_pick.ref)) {
        if (ImGui::MenuItem("Tipini değiştir...", "Y")) askGlobalType(g_pick.ref);
      }
      ImGui::Separator();
    }
    const int cf = curFunc();
    if (const auto* v = pickedVar(); v && cf >= 0) {
      dimText((v->type + "  " + v->name).c_str());
      ImGui::Separator();
      if (ImGui::MenuItem("Ad değiştir...", "N")) askLocal(doc->fn((u32)cf).va, *v, false);
      if (ImGui::MenuItem("Tipini değiştir...", "Y")) askLocal(doc->fn((u32)cf).va, *v, true);
      if (const std::string s = madeStruct(v->type); !s.empty() && ImGui::MenuItem((s + " yapısını kalıcı tip yap...").c_str())) askStruct(*g_shown, s, doc->fn((u32)cf).va, v);
      if (ImGui::MenuItem("Değeri nereden geliyor?")) startTrace(v->id, g_pick.line, false);
      if (ImGui::MenuItem("Nereyi etkiliyor?")) startTrace(v->id, g_pick.line, true);
      ImGui::Separator();
    } else if (const std::string s = inC() ? madeStruct(g_pick.word) : ""; !s.empty() && cf >= 0) {
      if (ImGui::MenuItem((s + " yapısını kalıcı tip yap...").c_str())) askStruct(*g_shown, s, doc->fn((u32)cf).va, nullptr);
      ImGui::Separator();
    }
    if (inC() && g_pick.size && cf >= 0) numberMenu(g_pick.va ? g_pick.va : doc->fn((u32)cf).va, g_pick.value, g_pick.size), ImGui::Separator();
    if (ImGui::MenuItem("Yorum yaz...", ";", false, g_pick.va != 0)) askComment(g_pick.va);
    if (const u64 v = g_pick.va ? g_pick.va : here.va) {
      if (ImGui::MenuItem(isMarked(v) ? "Yer imini kaldır" : "Yer imi koy", "B")) toggleMark(v);
      if (ImGui::MenuItem("Notlu yer imi...")) askMark(v);
      debugMenu(v);
      // Tıklanan ad bir fonksiyonsa o, değilse imlecin bulunduğu fonksiyon
      if (const u64 fn = g_pick.ref && callable(g_pick.ref) ? g_pick.ref : cf >= 0 ? doc->fn((u32)cf).va : 0; fn && ImGui::MenuItem(fn == g_pick.ref ? "Değerlerle çağır..." : "Bu fonksiyonu değerlerle çağır...")) askCall(fn);
    }
    if (!inC() && from && to > from)
      if (const std::string s = doc->s->insnPattern(from, to); !s.empty() && ImGui::MenuItem("Bu komut dizisini her yerde ara")) searchFor(s);
    if (ImGui::MenuItem("Kopyala", "Ctrl+C", false, !selected.empty())) plat::copyText(selected);
    if (ImGui::MenuItem("Adresi kopyala", nullptr, false, at != 0)) plat::copyText(hex(at));
    if (const u64 v = from ? from : g_pick.va ? g_pick.va : here.va) patchMenu(v, from ? to : 0), fixMenu(v, from ? to : 0, g_pick.ref);
    if (const u64 v = at ? at : here.va; v && ImGui::MenuItem("Asistana sor...")) askAssistant(v);
    ImGui::Separator();
    if (here.page != Page::Code && ImGui::MenuItem("C kodunda göster", "Tab")) go(g_pick.va, Page::Code);
    if (here.page != Page::Asm && ImGui::MenuItem("Assembly'de göster", "Tab")) go(g_pick.va ? g_pick.va : here.va, Page::Asm);
    if (ImGui::MenuItem("Grafikte göster", "Boşluk")) go(g_pick.va ? g_pick.va : here.va, Page::Graph);
    if (ImGui::MenuItem("Hex'te göster", "H")) go(at ? at : here.va, Page::Hex);
    endMenu();
  }
}

// Kod sayfalarının ortak kısayolları
void codeKeys() {
  ImGuiIO& io = ImGui::GetIO();
  if (popupOpen() || io.WantTextInput || io.KeyCtrl || io.KeyAlt) return;
  auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
  const int f = curFunc();
  if (const auto* v = pickedVar(); v && f >= 0 && (key(ImGuiKey_N) || key(ImGuiKey_Y))) return askLocal(doc->fn((u32)f).va, *v, ImGui::IsKeyPressed(ImGuiKey_Y, false));
  if (key(ImGuiKey_Y) && inC()) {
    const int k = g_pick.ref ? doc->p().functionIndex(g_pick.ref) : f;
    if (k >= 0) askProto((u32)k);
    else if (g_pick.ref && doc->p().importIndex(g_pick.ref) < 0) askGlobalType(g_pick.ref);
  }
  if (key(ImGuiKey_N)) askRename(g_pick.ref ? g_pick.ref : f >= 0 && inC() ? doc->fn((u32)f).va : here.va);
  if (key(ImGuiKey_X)) askXrefs(g_pick.ref ? g_pick.ref : f >= 0 ? doc->fn((u32)f).va : here.va);
  if (key(ImGuiKey_Tab) && here.page == Page::Debug) return void((cfg.dbgC = !cfg.dbgC, jump++));
  if (key(ImGuiKey_Tab)) go(here.va, here.page == Page::Code ? Page::Asm : Page::Code);
  if (key(ImGuiKey_Space)) go(here.va, here.page == Page::Graph ? Page::Code : Page::Graph);
  if (key(ImGuiKey_H)) go(g_pick.ref ? g_pick.ref : here.va, Page::Hex);
  if (key(ImGuiKey_B)) toggleMark(g_pick.va ? g_pick.va : here.va);
  if (key(ImGuiKey_E) && !inC()) askAsm(g_pick.va ? g_pick.va : here.va);
  if (here.page == Page::Asm) {
    const u64 at = g_from ? g_from : g_pick.va ? g_pick.va : here.va;
    if (key(ImGuiKey_P)) fixStart(at);
    if (key(ImGuiKey_U)) fixInner(at);
    if (key(ImGuiKey_D)) fixData(at, g_from ? g_to : 0);
  }
  // ';' işaretinin tuşu klavye düzenine göre değişir; yazılan karaktere bakılır
  for (ImWchar c : io.InputQueueCharacters)
    if (c == ';') askComment(g_pick.va ? g_pick.va : here.va);
}

// Sol kenar: durma noktası ve programın durduğu satır. Boş kenara gelince noktanın konacağı yer belirir
float stopWidth() { return px(22); }
void paintStop(ImDrawList* d, ImVec2 p, float lh, int stop, bool now) {  // stop: 0 yok, 1 açık, 2 kapalı
  if (now) d->AddRectFilled(p, {p.x + px(8000), p.y + lh}, alpha(C.warn, 0.17f));
  const ImVec2 c{p.x + px(11), p.y + lh / 2};
  if (stop == 1) d->AddCircleFilled(c, px(5.2f), C.bad);
  else if (stop) d->AddCircle(c, px(4.6f), C.bad, 0, px(1.6f));
  else if (!now && ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(p, {p.x + stopWidth(), p.y + lh})) d->AddCircleFilled(c, px(4.6f), alpha(C.bad, 0.35f)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  if (now) d->AddTriangleFilled({p.x + px(6), p.y + lh / 2 - px(5)}, {p.x + px(17), p.y + lh / 2}, {p.x + px(6), p.y + lh / 2 + px(5)}, stop == 1 ? C.onAccent : C.warn);
}
int stopAt(const Overrides& o, u64 va) {
  const auto it = o.stops.find(va);
  return it == o.stops.end() ? 0 : it->second.on ? 1 : 2;
}

// ---------------------------------------------------------------- Assembly

struct AsmPane {
  LineView view;
  std::unordered_map<size_t, Row> rows;
  std::unordered_map<size_t, std::array<u64, 2>> jumps;  // satır -> hedef, satırın adresi
  std::unordered_map<size_t, ListLine::Kind> kinds;
  std::unordered_map<size_t, u8> ran;                    // çalıştırılmışsa: 1 yürüdü, 2 yürümedi
  u64 version = ~0ull, seen = ~0ull;
  bool bytes = false, dark = true;
  int digits = 9;

  void reset() { rows.clear(), jumps.clear(), kinds.clear(), ran.clear(), version = ~0ull, seen = ~0ull, view.reset(), back = false; }
  // Aynı dosyanın yeni analizi: satır sayıları kayabilir, ekrandaki adres yerinde kalmalı
  void renew() { rows.clear(), jumps.clear(), kinds.clear(), ran.clear(), version = ~0ull, back = true; }
  bool back = false;
  u64 topVa = 0;
  double topOff = 0;

  const Row& row(size_t i) {
    if (auto it = rows.find(i); it != rows.end()) return it->second;
    ListLine l = doc->lst->line(i);
    Row r;
    r.va = l.va;
    const bool body = l.kind == ListLine::Code || l.kind == ListLine::Data;
    std::string pre;
    if (body && cfg.bytes) {
      const u32 n = std::min<u32>(l.size, 8);
      const u8* b = doc->img().at(l.va, n);
      for (u32 k = 0; k < 8; k++) pre += b && k < n ? std::format("{:02X}", b[k]) : "  ";
      pre += l.size > 8 ? "+ " : "  ";
      r.spans.push_back({0, (u32)pre.size(), C.off});
    }
    if (body) pre += "  ";
    r.text = pre + l.text;
    for (auto& t : l.tokens) {
      Span s;
      s.pos = t.pos + (u32)pre.size(), s.len = t.len, s.color = asmColor(t.kind), s.ref = t.ref, s.kind = t.kind == AsmToken::Number ? kNum : (int)t.kind;
      if (l.kind == ListLine::Title) s.color = C.dim;
      r.spans.push_back(s);
      if (l.kind == ListLine::Code && t.kind == AsmToken::Label && !l.tokens.empty() && l.tokens[0].kind == AsmToken::Branch) jumps[i] = {t.ref, l.va};
    }
    kinds[i] = l.kind;
    if (l.kind == ListLine::Code && l.func >= 0 && !doc->s->run->empty())
      for (auto& b : doc->fn((u32)l.func).blocks)
        if (l.va >= b.start && l.va < b.end) ran[i] = doc->s->run->ran(b.start) ? 1 : doc->s->run->full() ? 2 : 0;
    if (body && isPatched(l.va, std::max(1u, l.size))) r.back = C.patched;
    return rows.emplace(i, std::move(r)).first->second;
  }

  // Dallanma okları: görünen satırlardan çıkanlar
  void arrows(ImDrawList* d, ImVec2 a, ImVec2 b, double top, float lh, float right) {
    struct Arrow {
      size_t from, to;
      bool cond;
    };
    std::vector<Arrow> v;
    const size_t first = (size_t)top, last = std::min(doc->lst->size(), first + (size_t)((b.y - a.y) / lh) + 2);
    for (size_t i = first; i < last; i++)
      if (auto it = jumps.find(i); it != jumps.end()) {
        const size_t t = doc->lst->lineOf(it->second[0]);
        v.push_back({i, t, false});
      }
    std::sort(v.begin(), v.end(), [](const Arrow& x, const Arrow& y) { return (x.from > x.to ? x.from - x.to : x.to - x.from) < (y.from > y.to ? y.from - y.to : y.to - y.from); });
    if (v.size() > 60) v.resize(60);
    // Kısa oklar içte, uzunlar dışta; çakışan aralıklar ayrı şeritte
    std::vector<std::vector<std::pair<size_t, size_t>>> lanes;
    const size_t cur = view.cursor();
    for (auto& w : v) {
      const size_t lo = std::min(w.from, w.to), hi = std::max(w.from, w.to);
      size_t k = 0;
      for (; k < lanes.size(); k++)
        if (std::none_of(lanes[k].begin(), lanes[k].end(), [&](auto& q) { return lo <= q.second && q.first <= hi; })) break;
      if (k == lanes.size()) lanes.push_back({});
      lanes[k].push_back({lo, hi});
      const float x = right - px(9) - (float)std::min<size_t>(k, 6) * px(6);
      auto yOf = [&](size_t i) { return std::clamp(a.y + (float)((double)i - top + 0.5) * lh, a.y - px(4), b.y + px(4)); };
      const float y0 = std::floor(yOf(w.from)) + 0.5f, y1 = std::floor(yOf(w.to)) + 0.5f;
      const bool hot = w.from == cur || w.to == cur;
      const ImU32 c = hot ? C.accent : alpha(w.to <= w.from ? C.label : C.dim, w.to <= w.from ? 0.75f : 0.5f);
      const float t = hot ? px(1.6f) : std::max(1.0f, px(1));
      const ImVec2 q[] = {{right - px(2), y0}, {x, y0}, {x, y1}, {right - px(4), y1}};
      d->AddPolyline(q, 4, c, t);
      d->AddTriangleFilled({right, y1}, {right - px(5), y1 - px(3)}, {right - px(5), y1 + px(3)}, c);
    }
  }

  void draw(ImVec2 size, bool main) {
    if (version != doc->s->version() || bytes != cfg.bytes || dark != cfg.dark || rows.size() > 6000) {
      rows.clear(), jumps.clear(), kinds.clear(), ran.clear();
      version = doc->s->version(), bytes = cfg.bytes, dark = cfg.dark;
      digits = (int)std::max<size_t>(8, hex(doc->img().end()).size());
    }
    const auto ov = doc->s->overrides();
    if (back) back = false, view.place(std::max(0.0, (double)doc->lst->lineOf(topVa) + topOff), doc->lst->lineOf(here.va));
    if (seen != jump) seen = jump, view.reveal(doc->lst->lineOf(here.va));
    const float aw = (float)digits * cellW(), arrow = px(60);
    const u64 now = pausedAt();
    const ImVec2 at = ImGui::GetCursorScreenPos();
    LineView::Source s;
    s.count = doc->lst->size();
    s.gutter = arrow + aw + px(14);
    s.row = [this](size_t i) -> const Row& { return row(i); };
    s.paintGutter = [&](ImDrawList* d, size_t i, ImVec2 p, float lh) {
      const Row& r = row(i);
      const ListLine::Kind k = kinds[i];
      if (k == ListLine::Blank || k == ListLine::Section || k == ListLine::Title || k == ListLine::Info || k == ListLine::Name) return;
      const bool mark = r.va && ov->marks.count(r.va);
      if (k == ListLine::Code) paintStop(d, p, lh, stopAt(*ov, r.va), r.va == now);
      if (mark) icon(d, Ico::Flag, {p.x + px(k == ListLine::Code ? 27 : 11), p.y + lh / 2}, 14, C.accent);
      if (const auto q = ran.find(i); q != ran.end() && q->second == 1) d->AddRectFilled({p.x + arrow + aw + px(7), p.y}, {p.x + arrow + aw + px(9), p.y + lh}, alpha(C.good, 0.6f));
      ui::text(d, {p.x + arrow, p.y + (lh - lineOf(Face::Mono)) / 2}, mark ? C.accent : i == view.cursor() ? C.dim : C.off, std::format("{:0{}X}", r.va, digits), Face::Mono);
    };
    s.paintOver = [&](ImDrawList* d, ImVec2 a, ImVec2 b, double top, float lh) { arrows(d, a, b, top, lh, a.x + arrow - px(3)); };
    const LineView::Event e = view.draw("asm", size, s);
    topVa = doc->lst->addressOf((size_t)view.top()), topOff = view.top() - (double)doc->lst->lineOf(topVa);
    if (e.moved || e.clicked) {
      setCursor(doc->lst->addressOf(view.cursor()));
      if (!e.clicked) g_pick = {}, g_pick.va = here.va;
    }
    if (e.clicked || e.context) pick(e, view.word_, doc->lst->addressOf(e.line));
    if (e.clicked && ImGui::GetIO().MousePos.x < at.x + stopWidth() && kinds[e.line] == ListLine::Code) toggleStop(row(e.line).va);
    if ((e.doubled || e.enter || (e.clicked && ImGui::GetIO().KeyCtrl)) && e.span && e.span->ref && e.span->kind != kNum) go(e.span->ref, main ? Page::Asm : here.page);
    if (e.context) ImGui::OpenPopup("sagtik");
    const auto [l0, l1] = view.range();
    const ListLine last = doc->lst->line(std::min(l1, s.count - 1));
    contextMenu(view.hasSelection() ? view.selection(s) : view.cursor() < s.count ? row(view.cursor()).text : "", l1 > l0 ? doc->lst->addressOf(l0) : 0, last.va + last.size);
    hover(e);
  }
};
AsmPane g_asm;

// Dosyanın bütününe tepeden bakış: her sütun bir adres aralığı
struct Band {
  struct Cell {
    ImU32 c;
  };
  std::vector<u8> kind;  // 0 boş, 1 kod, 2 kitaplık kodu, 3 veri, 4 metin, 5 dolgu
  std::vector<std::pair<u64, u64>> spans;  // bölümler, arka arkaya dizilmiş
  u64 total = 0;
  std::vector<std::pair<u64, Finding::Level>> marks;

  void reset() { kind.clear(); }
  u64 addressAt(double t) const {
    u64 k = (u64)(t * (double)total);
    for (auto& [a, n] : spans) {
      if (k < n) return a + k;
      k -= n;
    }
    return spans.empty() ? 0 : spans.back().first + spans.back().second - 1;
  }
  double at(u64 va) const {
    u64 k = 0;
    for (auto& [a, n] : spans) {
      if (va >= a && va < a + n) return (double)(k + va - a) / (double)total;
      k += n;
    }
    return -1;
  }
  void build() {
    const Program& p = doc->p();
    spans.clear(), total = 0, marks.clear();
    for (auto& s : doc->img().sections) {
      const u64 a = doc->img().base + s.rva, n = std::min<u64>(s.vsize, doc->img().end() > a ? doc->img().end() - a : 0);
      if (n) spans.push_back({a, n}), total += n;
    }
    std::sort(spans.begin(), spans.end());
    const size_t N = 1600;
    kind.assign(N, 0);
    if (!total) return;
    std::vector<std::array<u32, 6>> votes(N);
    auto add = [&](u64 a, u64 b, u8 k) {
      const double x = at(a);
      if (x < 0) return;
      const size_t i0 = (size_t)(x * N), i1 = std::min(N - 1, (size_t)((x + (double)(b - a) / (double)total) * N));
      const u32 each = (u32)std::max<u64>(1, (b - a) / (i1 - i0 + 1));
      for (size_t i = i0; i <= i1 && i < N; i++) votes[i][k] += each;
    };
    for (auto& c : doc->lst->chunks()) {
      using K = Listing::Chunk;
      if (c.kind == K::SectionHead) continue;
      add(c.va, c.va + std::max(1u, c.bytes), c.kind == K::Code ? (c.func >= 0 && p.funcs[(size_t)c.func].library ? 2 : 1) : c.kind == K::Text ? 4 : c.kind == K::Align || c.kind == K::Zeros ? 5 : 3);
    }
    for (size_t i = 0; i < N; i++) {
      const auto& v = votes[i];
      u8 best = 0;
      for (u8 k = 1; k < 6; k++)
        if (v[k] > v[best]) best = k;
      kind[i] = best;
    }
    for (auto& f : doc->s->findings)
      if (f.level >= Finding::Warning)
        for (u64 a : f.at) marks.push_back({a, f.level});
  }
  void draw(float w, float h) {
    if (kind.empty()) build();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::InvisibleButton("bant", {std::max(1.0f, w), h});
    ImDrawList* d = ImGui::GetWindowDrawList();
    if (kind.empty() || !total) return;
    const ImU32 col[] = {C.key, mix(C.bg, C.mnem, 0.75f), mix(C.bg, C.type, 0.5f), mix(C.bg, C.number, 0.55f), mix(C.bg, C.string, 0.7f), C.key};
    const size_t N = kind.size();
    for (size_t i = 0; i < N;) {
      size_t k = i;
      while (k < N && kind[k] == kind[i]) k++;
      d->AddRectFilled({p.x + (float)i / (float)N * w, p.y + px(3)}, {p.x + (float)k / (float)N * w, p.y + h - px(3)}, col[kind[i]]);
      i = k;
    }
    for (auto& [a, l] : marks)
      if (const double x = at(a); x >= 0) d->AddTriangleFilled({p.x + (float)x * w - px(3), p.y}, {p.x + (float)x * w + px(3), p.y}, {p.x + (float)x * w, p.y + px(4)}, levelColor(l));
    if (const double x = at(here.va); x >= 0) d->AddRectFilled({p.x + (float)x * w - px(1), p.y}, {p.x + (float)x * w + px(1), p.y + h}, C.text);
    if (ImGui::IsItemHovered() || ImGui::IsItemActive()) {
      const double t = std::clamp((double)((ImGui::GetIO().MousePos.x - p.x) / w), 0.0, 0.99999);
      const u64 va = addressAt(t);
      const Section* s = doc->img().sectionAt(va);
      const int f = doc->p().functionContaining(va);
      static const char* const names[] = {"boş", "kod", "kitaplık kodu", "veri", "metin", "dolgu"};
      const u8 k = kind[std::min(N - 1, (size_t)(t * (double)N))];
      if (!ImGui::IsItemActive()) tip(std::format("{:X}  {}  {}{}", va, s ? s->name : "", f >= 0 ? funcTitle((u32)f) : names[k], "\nTıkla: oraya git").c_str());
      if (ImGui::IsItemActivated()) go(va, Page::Asm);
      else if (ImGui::IsItemActive() && ImGui::GetIO().MouseDelta.x != 0) go(va, Page::Asm, false);
    }
  }
};
Band g_band;

// ---------------------------------------------------------------- C kodu

struct CodePane {
  LineView view;
  std::shared_ptr<const Decompiled> shown;
  int func = -1;
  std::vector<Row> rows;
  u64 seen = ~0ull;
  bool dark = true;
  size_t head = 0;  // fonksiyon imzasının satırı
  std::unordered_map<size_t, int> stops;  // durma noktası olan satırlar
  double wait = 0;
  u64 traced = ~0ull;

  void reset() { shown.reset(), g_shown.reset(), rows.clear(), func = -1, seen = ~0ull, view.reset(); }
  void renew() {  // eski kod, yenisi çevrilene dek ekranda kalır
    if (func >= 0) func = curFunc();
  }

  void take(const std::shared_ptr<const Decompiled>& d) {
    shown = g_shown = d, dark = cfg.dark, head = 0, traced = ~0ull;
    if (g_trace.d && g_trace.d != d) g_trace = {};
    rows.clear(), rows.reserve(d->lines.size());
    for (auto& l : d->lines) {
      // İmza satırı: struct tanımlarından sonra gelen, sütun başındaki "... ad(...) {"
      if (!head && !l.text.empty() && l.text[0] != ' ' && l.text.back() == '{' && l.text.find('(') != l.text.npos) head = rows.size();
      Row r;
      r.text = l.text, r.va = l.va;
      for (auto& t : l.tokens) {
        Span s;
        s.pos = t.pos, s.len = t.len, s.color = tokColor(t.kind), s.kind = (int)t.kind, s.ref = t.kind == Tok::Func || t.kind == Tok::Global || (t.kind == Tok::String && t.var <= 0) ? t.ref : 0, s.var = t.var, s.at = t.at;
        if (t.kind == Tok::Func && t.ref && doc->p().importIndex(t.ref) >= 0) s.color = C.import;
        if (t.var > 0 && t.kind != Tok::Var && t.kind != Tok::Func && t.kind != Tok::Global) {  // sayı, karakter ya da adlı sabit
          s.kind = kNum, s.ref = t.ref;
        } else if (t.kind == Tok::Number) {
          s.var = -1;
          const std::string v = l.text.substr(t.pos, t.len);
          char* e = nullptr;
          const u64 n = strtoull(v.c_str(), &e, 0);
          if (e != v.c_str() && v.find('.') == v.npos) s.kind = kNum, s.ref = n;
        }
        r.spans.push_back(s);
      }
      rows.push_back(std::move(r));
    }
  }

  // Satırdaki durma noktalarını kaldırır, yoksa koyar
  void toggleLine(size_t i) {
    std::vector<u64> on;
    for (auto& [va, t] : doc->s->overrides()->stops)
      if (doc->p().functionContaining(va) == func && lineOf(va) == i) on.push_back(va);
    for (u64 va : on) setStop(va, std::nullopt);
    if (!on.empty()) return;
    while (i < rows.size() && !rows[i].va) i++;  // yalnız süslü ayraç olan satır: altındaki ilk komut
    if (i < rows.size()) toggleStop(rows[i].va);
  }

  // Adresi üreten satır; tam karşılığı yoksa ondan önceki en yakın
  size_t lineOf(u64 va) const {
    size_t best = 0;
    u64 near_ = 0;
    for (size_t i = 0; i < rows.size(); i++)
      if (rows[i].va && rows[i].va <= va && rows[i].va > near_) near_ = rows[i].va, best = i;
    return best;
  }

  void draw(ImVec2 size) {
    const int f = curFunc();
    if (f < 0) {
      ImGui::BeginChild("bos", size);
      emptyState(Ico::Braces, "Burada fonksiyon yok", "Bu adres bir fonksiyonun içinde değil. Soldaki listeden bir fonksiyon seç ya da G ile git.");
      ImGui::EndChild();
      return;
    }
    bool fresh = false;
    const auto d = doc->code((u32)f, &fresh);
    const bool other = f != func;
    if (d && (d != shown || dark != cfg.dark)) {
      const double keep = view.top();
      take(d);
      if (other) view.reset();
      else view.setTop(keep);  // ad değişti: aynı yerde kal
      if (func != f) seen = ~0ull;
      func = f, wait = 0;
    }
    if (!d && other) {  // çevriliyor: kısa sürerse eskisi ekranda kalır
      if (!wait) wait = ImGui::GetTime();
      if (ImGui::GetTime() - wait > 0.15) {
        ImGui::BeginChild("bekle", size);
        const ImVec2 p = ImGui::GetCursorScreenPos(), z = ImGui::GetContentRegionAvail();
        ImDrawList* dl = ImGui::GetWindowDrawList();
        spinner(dl, {p.x + z.x / 2, p.y + z.y / 2 - px(16)}, px(13), C.dim);
        const std::string s = funcTitle((u32)f) + " C'ye çevriliyor";
        ui::text(dl, {p.x + (z.x - ui::width(s)) / 2, p.y + z.y / 2 + px(8)}, C.dim, s);
        ImGui::EndChild();
        return;
      }
      plat::every(30);
    }
    if (!shown) return ImGui::Dummy(size);
    g_shown = shown;
    if (!shown->ok) {
      ImGui::BeginChild("hata", size);
      emptyState(Ico::Warning, "Bu fonksiyon C'ye çevrilemedi", shown->error.c_str());
      ImGui::EndChild();
      return;
    }
    if (seen != jump && func == f) {
      seen = jump;
      if (here.va == doc->fn((u32)f).va) view.openAt(head);
      else view.reveal(lineOf(here.va));
    }
    // İz: ilgili satırlar uzaklığa göre solan zeminle, üstte kısa açıklamasıyla
    if (traced != g_traceSerial) {
      traced = g_traceSerial;
      const bool on = g_trace.d == shown;
      for (size_t i = 0; i < rows.size(); i++) {
        rows[i].marks.clear();
        const int k = on && i < g_trace.depth.size() ? g_trace.depth[i] : -1;
        const size_t a = std::min(rows[i].text.find_first_not_of(' '), rows[i].text.size());
        if (k >= 0) rows[i].marks.push_back({(u32)a, (u32)(rows[i].text.size() - a)}), rows[i].markColor = k ? alpha(C.accent, std::max(0.30f - 0.05f * (float)(k - 1), 0.10f)) : alpha(C.warn, 0.35f);
      }
    }
    if (g_trace.d == shown) {
      const ImVec2 p = ImGui::GetCursorScreenPos();
      const float h = px(34);
      ImDrawList* dl = ImGui::GetWindowDrawList();
      dl->AddRectFilled(p, {p.x + size.x, p.y + h}, alpha(C.accent, 0.12f));
      const std::string t = g_trace.name + (g_trace.forward ? " neyi etkiliyor: " : " nereden geliyor: ") + (g_trace.count ? std::format("{} satır", g_trace.count) : std::string("başka satır yok")) + "   (F3: sonraki, Shift+F3: önceki)";
      textClip(dl, {p.x + px(14), p.y + (h - ui::lineOf(Face::Text, 15)) / 2}, size.x - px(60), C.text, t, Face::Text, 15);
      ImGui::SetCursorScreenPos({p.x + size.x - px(36), p.y + px(3)});
      if (iconButton("izkapat", Ico::Close, "İzi kapat", true, false, 28)) stopTrace();
      if (ImGui::IsKeyPressed(ImGuiKey_F3, false) && !popupOpen() && g_trace.count) {
        const bool up = ImGui::GetIO().KeyShift;
        const size_t N = rows.size();
        for (size_t k = 1; k <= N; k++) {
          const size_t i = (view.cursor() + (up ? N - k : k)) % N;
          if (i < g_trace.depth.size() && g_trace.depth[i] > 0) { view.reveal(i); break; }
        }
      }
      ImGui::SetCursorScreenPos({p.x, p.y + h});
      size.y -= h;
    }
    const auto ov = doc->s->overrides();
    const float nw = (float)std::max<size_t>(3, std::to_string(rows.size()).size()) * cellW();
    stops.clear();
    for (auto& [va, t] : ov->stops)
      if (doc->p().functionContaining(va) == func) stops[lineOf(va)] = t.on ? 1 : 2;
    const u64 paused = pausedAt();
    const size_t now = paused && doc->p().functionContaining(paused) == func ? lineOf(paused) : SIZE_MAX;
    const ImVec2 at = ImGui::GetCursorScreenPos();
    LineView::Source s;
    s.count = rows.size();
    s.gutter = nw + px(36);
    s.row = [this](size_t i) -> const Row& { return rows[i]; };
    s.paintGutter = [&](ImDrawList* dl, size_t i, ImVec2 p, float lh) {
      const std::string n = std::to_string(i + 1);
      const bool mark = rows[i].va && ov->marks.count(rows[i].va);
      const auto t = stops.find(i);
      if (rows[i].va || t != stops.end()) paintStop(dl, p, lh, t == stops.end() ? 0 : t->second, i == now);
      if (mark && t == stops.end() && i != now) icon(dl, Ico::Flag, {p.x + px(11), p.y + lh / 2}, 13, C.accent);
      if (i < shown->lines.size() && shown->lines[i].run == 1) dl->AddRectFilled({p.x + nw + px(30), p.y}, {p.x + nw + px(32), p.y + lh}, alpha(C.good, 0.6f));
      ui::text(dl, {p.x + px(24) + nw - (float)n.size() * cellW(), p.y + (lh - ui::lineOf(Face::Mono)) / 2}, mark ? C.accent : i == view.cursor() ? C.dim : C.off, n, Face::Mono);
    };
    const LineView::Event e = view.draw("kod", size, s);
    if ((e.moved || e.clicked) && view.cursor() < rows.size() && rows[view.cursor()].va && func == f) {
      setCursor(rows[view.cursor()].va);
      if (!e.clicked) g_pick = {}, g_pick.va = here.va;
    }
    if (e.clicked || e.context) pick(e, view.word_, e.line < rows.size() ? rows[e.line].va : 0);
    if (e.clicked && ImGui::GetIO().MousePos.x < at.x + stopWidth()) toggleLine(e.line);
    if (e.doubled || e.enter || (e.clicked && ImGui::GetIO().KeyCtrl)) {
      if (e.span && e.span->ref && e.span->kind != kNum) {
        const u64 to = e.span->ref;
        if (doc->p().importIndex(to) >= 0) askXrefs(to);
        else go(to, here.page == Page::Debug || doc->p().functionIndex(to) >= 0 ? here.page : Page::Asm);
      } else if (e.span && e.span->kind == (int)Tok::Label) {  // goto: etiketin satırına
        const std::string w = rows[e.line].text.substr(e.span->pos, e.span->len) + ":";
        for (size_t i = 0; i < rows.size(); i++)
          if (rows[i].text.compare(std::min(rows[i].text.find_first_not_of(' '), rows[i].text.size()), w.size(), w) == 0) view.reveal(i);
      }
    }
    if (e.context) ImGui::OpenPopup("sagtik");
    contextMenu(view.hasSelection() ? view.selection(s) : view.cursor() < s.count ? rows[view.cursor()].text : "");
    hover(e);
  }
};
CodePane g_code;

// Hata ayıklayıcı sayfasınınkiler: yerleri öteki sayfalardan bağımsızdır
AsmPane g_dasm;
CodePane g_dcode;

// ---------------------------------------------------------------- bilgi paneli

bool section(const char* name, size_t n, bool& open) {
  gap(6);
  const std::string s = n ? std::format("{}  ({})", name, n) : name;
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float w = ImGui::GetContentRegionAvail().x, h = px(24);
  if (ImGui::InvisibleButton(name, {w, h})) open = !open;
  ImDrawList* d = ImGui::GetWindowDrawList();
  const bool hov = ImGui::IsItemHovered();
  icon(d, open ? Ico::Down : Ico::Right, {p.x + px(6), p.y + h / 2}, 14, C.off);
  ui::text(d, {p.x + px(18), p.y + (h - lineOf(Face::Bold, 14)) / 2}, hov ? C.text : C.dim, s, Face::Bold, 14);
  return open;
}

void infoPanel(float w, float h) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(14), px(10)});
  ImGui::BeginChild("bilgi", {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const int f = curFunc();
  if (f < 0) {
    const std::string l = doc->p().label(here.va);
    title("Veri");
    gap(2);
    field("Adres", hex(here.va), 74, true);
    if (const Section* s = doc->img().sectionAt(here.va)) field("Bölüm", s->name, 74);
    if (!l.empty()) field("Ad", l, 74, true);
    const auto x = doc->p().xrefsTo(here.va);
    static bool open = true;
    if (!x.empty() && section("Kullananlar", x.size(), open)) {
      size_t n = 0;
      for (auto& r : x) {
        if (n++ >= 60) {
          dimText("Tümü için X");
          break;
        }
        ImGui::PushID((int)n);
        addrLink(r.from);
        const int k = doc->p().functionContaining(r.from);
        if (k >= 0) ImGui::SameLine(0, px(10)), dimText(funcTitle((u32)k).c_str());
        ImGui::PopID();
      }
    }
    ImGui::EndChild();
    return;
  }
  const u32 u = (u32)f;
  const Function& fn = doc->fn(u);
  const FuncInfo& in = doc->info(u);
  const float iw = ImGui::GetContentRegionAvail().x;
  {
    Use b(Face::Bold, 17);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(funcTitle(u).c_str());
    ImGui::PopTextWrapPos();
    if (ImGui::IsItemClicked()) askRename(fn.va);
    if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  }
  tip("Adını değiştirmek için tıkla (N)");
  if (!in.role.empty()) {
    Use t(Face::Text, 15.5f);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted(in.role.c_str());
    ImGui::PopTextWrapPos();
    if (in.guess) tip("Bu açıklama, kodun biçimine bakılarak tahmin edildi");
  }
  // Konular
  if (!in.tags.empty() || fn.library || in.kind != FuncKind::Normal) {
    gap(2);
    float x = 0;
    auto put = [&](const char* s, ImU32 c, const char* t) {
      const float cw = ui::width(s, Face::Text, 13.5f) + px(14);
      if (x > 0 && x + cw + px(5) <= iw) ImGui::SameLine(0, px(5)), x += px(5);
      else x = 0;
      chip(s, c, t), x += cw;
    };
    if (fn.library) put("kitaplık", C.off, "Derleyicinin ya da standart kitaplığın kodu");
    else if (in.kind != FuncKind::Normal) put(funcKindName(in.kind), C.type, nullptr);
    if (fn.noreturn) put("geri dönmez", C.warn, "Çağrıldıktan sonra çağırana dönmez");
    if (in.xorLoop) put("xor döngüsü", C.bad, "Döngüde xor'layıp yazıyor: veri çözüyor ya da gizliyor olabilir");
    if (in.hashLoop) put("özet döngüsü", C.note, "Döngüde veriyi tek sayıya karıştırıyor: özet ya da sağlama");
    for (size_t k = 0; k < in.tags.size() && k < 8; k++) put(in.tags[k]->title, C.accent, "Kendi çağırdığı API'lerin konusu");
  }
  gap(4);
  field("Adres", hex(fn.va), 88, true);
  field("Boy", std::format("{} bayt, {} komut, {} blok", fn.bytes, fn.insns, fn.blocks.size()), 88);
  if (in.loops) field("Döngü", std::to_string(in.loops), 88);
  std::string proto = in.proto;
  if (const auto d = doc->code(u); d && d->ok)  // tip ya da ad değiştiyse güncel hâli
    for (auto& l : d->lines)
      if (!l.text.empty() && l.text[0] != ' ' && l.text.back() == '{' && l.text.find('(') != l.text.npos) { proto = l.text.substr(0, l.text.size() - 2); break; }
  if (!proto.empty()) field("İmza", proto, 88, true);
  if (in.depth >= 0) field("Uzaklık", in.depth ? std::format("başlangıçtan {} çağrı ötede", in.depth) : "başlangıç noktası", 88);

  static bool oSteps = true, oIn = true, oOut = true, oStr = true, oPath = false;
  if (!in.steps.empty() && section("Ne yapıyor", in.steps.size(), oSteps)) {
    size_t n = 0;
    for (auto& s : in.steps) {
      if (n++ >= 80) break;
      ImGui::PushID((int)n);
      const ImVec2 p = ImGui::GetCursorScreenPos();
      Use t(Face::Text, 15);
      const float tw = iw - px(14);
      const ImVec2 z = ImGui::CalcTextSize(s.text.c_str(), nullptr, false, tw);
      const float rh = z.y + px(5);
      if (ImGui::InvisibleButton("s", {iw, rh})) go(s.at, here.page);
      const bool hov = ImGui::IsItemHovered();
      ImDrawList* d = ImGui::GetWindowDrawList();
      if (hov) d->AddRectFilled({p.x - px(4), p.y}, {p.x + iw + px(4), p.y + rh}, C.hover, px(5)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      d->AddCircleFilled({p.x + px(4), p.y + px(3) + ImGui::GetFontSize() / 2}, px(2.4f), s.weight > 2 ? C.warn : s.weight > 1 ? C.accent : C.off);
      d->AddText(ImGui::GetFont(), ImGui::GetFontSize(), {p.x + px(14), p.y + px(2)}, s.weight ? C.text : C.dim, s.text.c_str(), nullptr, tw);
      if (hov) tip((s.api.empty() ? hex(s.at) : s.api + "  " + hex(s.at)).c_str());
      ImGui::PopID();
    }
  }
  const auto inn = doc->s->map->in(u);
  if (section("Çağıranlar", inn.size(), oIn)) {
    if (inn.empty()) dimText("Doğrudan çağıran bulunamadı");
    std::set<u32> seen;
    for (u32 k : inn) {
      const MapEdge& e = doc->s->map->edges[k];
      if (!seen.insert(e.from).second) continue;
      if (seen.size() > 60) {
        dimText("Tümü için X");
        break;
      }
      ImGui::PushID((int)k);
      funcLink(e.from, iw);
      ImGui::PopID();
    }
  }
  const auto out = doc->s->map->out(u);
  std::vector<const CallUse*> apis;
  for (auto& c : in.calls)
    if (c.import >= 0 && !c.name.empty() && std::none_of(apis.begin(), apis.end(), [&](auto* a) { return a->name == c.name; })) apis.push_back(&c);
  // Nesne dosyasında dışarıdaki fonksiyonun bir de yer tutucusu var: ad bir kez görünsün
  std::vector<u32> own;
  for (auto& e : out)
    if (std::find(own.begin(), own.end(), e.to) == own.end() && std::none_of(apis.begin(), apis.end(), [&](auto* a) { return a->name == funcTitle(e.to); })) own.push_back(e.to);
  if (section("Çağırdıkları", own.size() + apis.size(), oOut)) {
    size_t n = 0;
    for (u32 to : own) {
      if (n++ >= 80) break;
      ImGui::PushID((int)n);
      funcLink(to, iw);
      ImGui::PopID();
    }
    for (auto* a : apis) {
      if (n++ >= 160) break;
      ImGui::PushID((int)n);
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(1)});
      if (ImGui::InvisibleButton("a", {iw, px(24)})) go(a->at, here.page);
      ImGui::PopStyleVar();
      ImDrawList* d = ImGui::GetWindowDrawList();
      if (ImGui::IsItemHovered()) d->AddRectFilled({p.x - px(6), p.y}, {p.x + iw + px(6), p.y + px(24)}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      textClip(d, {p.x, p.y + px(3)}, iw, C.import, a->name, Face::Mono, 14);
      ImGui::PopID();
    }
    if (!n) dimText("Başka bir fonksiyon çağırmıyor");
  }
  if (!in.strings.empty() && section("Metinler", in.strings.size(), oStr)) {
    size_t n = 0;
    for (u32 k : in.strings) {
      if (n++ >= 80) break;
      const StringItem& s = doc->p().strings[k];
      ImGui::PushID((int)k);
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, px(1)});
      if (ImGui::InvisibleButton("m", {iw, px(23)})) go(s.va, Page::Asm);
      ImGui::PopStyleVar();
      ImDrawList* d = ImGui::GetWindowDrawList();
      if (ImGui::IsItemHovered()) d->AddRectFilled({p.x - px(6), p.y}, {p.x + iw + px(6), p.y + px(23)}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
      textClip(d, {p.x, p.y + px(3)}, iw, C.string, "\"" + cEscape(s.text.substr(0, 300)) + "\"", Face::Mono, 14);
      if (ImGui::IsItemHovered(ImGuiHoveredFlags_DelayNormal)) refTip(s.va);
      ImGui::PopID();
    }
  }
  const std::vector<u32> way = doc->s->map->pathTo(u);
  if (!way.empty() && section("Buraya nasıl gelinir", way.size(), oPath)) {
    funcLink(doc->s->map->edges[way[0]].from, iw);
    for (u32 k : way) {
      const MapEdge& e = doc->s->map->edges[k];
      ImGui::PushID((int)k);
      dimText(("   " + std::string(edgeKindName(e.kind)) + (e.via.empty() ? "" : " (" + e.via + ")")).c_str());
      funcLink(e.to, iw);
      ImGui::PopID();
    }
  }
  gap(10);
  ImGui::EndChild();
}

// ---------------------------------------------------------------- üst çubuk

void toolbar() {
  const float h = px(44);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(10), px(7)});
  ImGui::BeginChild("ust", {0, h}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  const ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (iconButton("geri", Ico::Back, "Geri (Esc)", canBack(), false, 30)) back();
  ImGui::SameLine(0, px(2));
  if (iconButton("ileri", Ico::Forward, "İleri (Alt+Sağ)", canForward(), false, 30)) forward();
  ImGui::SameLine(0, px(12));
  // Sağdaki düğmelerin eni
  const float right = px(here.page == Page::Code ? 316 : here.page == Page::Asm ? 146 : 60);
  const int f = curFunc();
  const ImVec2 q = ImGui::GetCursorScreenPos();
  const float room = p.x + z.x - right - q.x - px(10);
  if (f >= 0) {
    const std::string n = funcTitle((u32)f);
    const float nw = std::min(ui::width(n, Face::Bold, 16), room * 0.6f);
    textClip(d, {q.x, q.y + (px(30) - lineOf(Face::Bold, 16)) / 2}, room * 0.6f, C.text, n, Face::Bold, 16);
    textClip(d, {q.x + nw + px(12), q.y + (px(30) - lineOf(Face::Text, 15)) / 2}, room - nw - px(12), C.dim, funcNote((u32)f), Face::Text, 15);
    if (!funcNote((u32)f).empty() && ImGui::IsMouseHoveringRect({q.x + nw + px(12), q.y}, {q.x + room, q.y + px(30)})) {
      ImGui::SetCursorScreenPos({q.x + nw + px(12), q.y});
      ImGui::Dummy({std::max(1.0f, room - nw - px(12)), px(30)});
      tip(funcNote((u32)f).c_str());
    }
  } else {
    const std::string l = doc->p().label(here.va);
    textClip(d, {q.x, q.y + (px(30) - lineOf(Face::Mono, 15)) / 2}, room, C.dim, l.empty() ? hex(here.va) : l, Face::Mono, 15);
  }
  ImGui::SetCursorScreenPos({p.x + z.x - right, p.y + px(7)});
  if (here.page == Page::Code) {
    int engine = doc->s->useSecond();
    if (segmented("motor", engine, {"Neşter", "Ghidra"})) doc->s->setSecond(engine != 0);
    tip("Kodu hangi çözücü üretsin? Ghidra'nınki ikinci görüş içindir.\nBizimki bir fonksiyonda takılırsa kendiliğinden ona geçilir.");
    ImGui::SameLine(0, px(8));
    if (iconButton("kopya", Ico::Copy, "Bütün C kodunu kopyala", f >= 0, false, 30))
      if (const auto c = doc->code((u32)f)) plat::copyText(c->text()), toast("C kodu kopyalandı", Ico::Copy);
    ImGui::SameLine(0, px(4));
    if (iconButton("yan", Ico::Split, "Yanında Assembly göster", true, cfg.split, 30)) cfg.split = !cfg.split, jump++;
    ImGui::SameLine(0, px(4));
  } else if (here.page == Page::Asm) {
    if (iconButton("bayt", Ico::Binary, "Komutların baytlarını göster", true, cfg.bytes, 30)) cfg.bytes = !cfg.bytes;
    ImGui::SameLine(0, px(4));
    if (iconButton("c", Ico::Braces, "C koduna geç (Tab)", f >= 0, false, 30)) go(here.va, Page::Code);
    ImGui::SameLine(0, px(4));
  }
  if (iconButton("bilgi", Ico::Info, "Bilgi panelini göster / gizle", true, cfg.info, 30)) cfg.info = !cfg.info;
  ImGui::EndChild();
  d = ImGui::GetWindowDrawList();
  const ImVec2 b = ImGui::GetCursorScreenPos();
  d->AddRectFilled({b.x, p.y + z.y - 1}, {b.x + z.x, p.y + z.y}, C.border);
}

// Fonksiyon listesi | içerik | bilgi paneli
template <class F>
void layout(F body) {
  codeKeys();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  const float full = ImGui::GetContentRegionAvail().x, h = ImGui::GetContentRegionAvail().y;
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float lw = std::min(px(cfg.listW), full * 0.4f), iw = cfg.info ? std::min(px(cfg.infoW), full * 0.4f) : 0, sw = px(7);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(6), px(6)});
  g_list.draw(lw, h);
  ImGui::PopStyleVar();
  ImGui::SetCursorScreenPos({at.x + lw, at.y});
  splitter("l", cfg.listW, 160, 700);
  ImGui::SetCursorScreenPos({at.x + lw + sw, at.y});
  ImGui::BeginChild("orta", {std::max(px(80), full - lw - sw - (cfg.info ? iw + sw : 0)), h}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  toolbar();
  body(ImGui::GetContentRegionAvail());
  ImGui::EndChild();
  if (cfg.info) {
    ImGui::SetCursorScreenPos({at.x + full - iw - sw, at.y});
    splitter("r", cfg.infoW, 220, 700, -1);
    ImGui::SetCursorScreenPos({at.x + full - iw, at.y});
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(6), px(4)});
    infoPanel(iw, h);
    ImGui::PopStyleVar();
  }
  ImGui::PopStyleVar();
}

const bool g_reg = [] {
  onDocChange([](bool same) {
    g_pick = {}, g_hover = {}, g_band.reset();
    if (same) return void((g_list.version = ~0ull, g_asm.renew(), g_code.renew(), g_dasm.renew(), g_dcode.renew()));
    g_list = {}, g_asm.reset(), g_code.reset(), g_dasm.reset(), g_dcode.reset();
  });
  return true;
}();

}  // namespace

void drawAsm() {
  layout([](ImVec2 z) {
    g_band.draw(z.x, px(20));
    g_asm.draw({z.x, z.y - px(20)}, true);
  });
}

void drawCode() {
  layout([](ImVec2 z) {
    if (!cfg.split) return g_code.draw(z);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const float left = std::floor(z.x * cfg.splitW), sw = px(7);
    g_code.draw({left, z.y});
    ImGui::SetCursorScreenPos({p.x + left, p.y});
    float w = left / scale;
    splitter("b", w, 120, z.x / scale - 160);
    cfg.splitW = std::clamp(w * scale / z.x, 0.15f, 0.85f);
    ImGui::SetCursorScreenPos({p.x + left + sw, p.y});
    // Yandaki Assembly, C satırıyla birlikte ilerler
    static u64 last = 0;
    if (!g_asm.view.focused() && last != here.va) g_asm.view.reveal(doc->lst->lineOf(here.va));
    if (g_asm.view.focused() && last != here.va && !g_code.view.focused()) g_code.view.reveal(g_code.lineOf(here.va));
    last = here.va;
    g_asm.draw({z.x - left - sw, z.y}, false);
  });
}

void drawDebugCode(ImVec2 z, bool c, bool keys) {
  if (keys) codeKeys();
  // Durduğu yer bir fonksiyonun içinde değilse C'si de yoktur
  if (c && curFunc() >= 0) g_dcode.draw(z);
  else g_dasm.draw(z, false);
}
void toggleStopHere() {
  if (inC() && curFunc() >= 0) {
    CodePane& p = here.page == Page::Debug ? g_dcode : g_code;
    if (p.view.cursor() < p.rows.size() && p.func == curFunc()) return p.toggleLine(p.view.cursor());
  }
  toggleStop(here.va);
}

// Grafik sayfası da aynı çerçeveyi kullanır
void drawGraphBody(ImVec2 z);
void drawGraph() {
  layout([](ImVec2 z) { drawGraphBody(z); });
}

}  // namespace app
