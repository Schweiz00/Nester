// Neşter arayüzü - bulgular, metinler, API'ler, sınıflar ve arama
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <numeric>

#include "app.h"
#include "debug.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {

std::string lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return s;
}

// Sayfanın üst şeridi: başlık, sağında isteğe bağlı içerik
struct Head {
  explicit Head(const char* name, const std::string& note = {}) {
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(12)});
    ImGui::BeginChild("bas", {0, px(56)}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    ui::text(d, {p.x, p.y + (px(32) - lineOf(Face::Bold, 20)) / 2}, C.text, name, Face::Bold, 20);
    float w = ui::width(name, Face::Bold, 20) + px(12);
    if (!note.empty()) ui::text(d, {p.x + w, p.y + (px(32) - lineOf(Face::Text, 14.5f)) / 2 + px(2)}, C.off, note, Face::Text, 14.5f), w += ui::width(note, Face::Text, 14.5f) + px(18);
    ImGui::SetCursorScreenPos({p.x + w, p.y});
  }
  ~Head() {
    const ImVec2 p = ImGui::GetWindowPos(), z = ImGui::GetWindowSize();
    ImGui::GetWindowDrawList()->AddRectFilled({p.x, p.y + z.y - 1}, {p.x + z.x, p.y + z.y}, C.border);
    ImGui::EndChild();
  }
};

}  // namespace
void pageHead(const char* name, const std::string& note, const std::function<void()>& right) {
  Head h(name, note);
  right();
}
namespace {

// Solda tablo, sağda seçilenin ayrıntısı
template <class L, class R>
void sideBySide(L left, R right) {
  const ImVec2 z = ImGui::GetContentRegionAvail(), p = ImGui::GetCursorScreenPos();
  const float iw = std::min(px(cfg.infoW + 40), z.x * 0.45f), sw = px(7);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(8), px(4)});
  ImGui::BeginChild("sol", {z.x - iw - sw, z.y}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  left(ImGui::GetContentRegionAvail());
  ImGui::EndChild();
  ImGui::SetCursorScreenPos({p.x + z.x - iw - sw, p.y});
  splitter("r", cfg.infoW, 220, 700, -1);
  ImGui::SetCursorScreenPos({p.x + z.x - iw, p.y});
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(16), px(14)});
  ImGui::BeginChild("sag", {iw, z.y}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  right();
  gap(8);
  ImGui::EndChild();
}

void wrapped(const std::string& s, ImU32 c = 0, Face f = Face::Text, float size = 15.5f) {
  Use u(f, size);
  ImGui::PushStyleColor(ImGuiCol_Text, c ? c : C.text);
  ImGui::PushTextWrapPos(0);
  ImGui::TextUnformatted(s.c_str(), s.c_str() + s.size());
  ImGui::PopTextWrapPos();
  ImGui::PopStyleColor();
}

// Adres bağlantıları, sığdığınca yan yana
void addresses(const std::vector<u64>& at, size_t max) {
  const float full = ImGui::GetContentRegionAvail().x;
  float x = 0;
  size_t n = 0;
  for (u64 a : at) {
    if (n++ >= max) break;
    const int f = doc->p().functionContaining(a);
    std::string t = hex(a);
    if (f >= 0) t = funcTitle((u32)f).substr(0, 50) + (doc->fn((u32)f).va != a ? std::format("+{:X}", a - doc->fn((u32)f).va) : "");
    const float w = ui::width(t, Face::Mono, 14);
    if (x > 0 && x + px(14) + w <= full) ImGui::SameLine(0, px(14)), x += px(14) + w;
    else x = w;
    ImGui::PushID((int)n);
    addrLink(a, f >= 0 ? Page::Code : doc->img().isCode(a) ? Page::Asm : Page::Hex, t.c_str());
    ImGui::PopID();
  }
  if (at.size() > max) {
    if (x > 0) ImGui::SameLine(0, px(14));
    dimText(std::format("ve {} yer daha", at.size() - max).c_str());
  }
}

void users(const std::vector<u32>& fs, const char* none) {
  if (fs.empty()) return dimText(none, true);
  size_t n = 0;
  for (u32 f : fs) {
    if (n++ >= 200) break;
    ImGui::PushID((int)n);
    funcLink(f, 0, true);
    ImGui::PopID();
  }
}

// ---------------------------------------------------------------- bulgular

int g_tab = 0;
Grid g_trick, g_hid, g_hash, g_crypto, g_ind;
std::vector<int> g_trickRows, g_hidRows, g_cryptoRows, g_indRows;
std::string g_indFilter, g_indUsed = "\x01";
bool g_quiet = false;  // bilgi düzeyindekiler gizli

void findingCards() {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(14)});
  ImGui::BeginChild("kartlar", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const auto& v = doc->s->findings;
  const float w = std::min(ImGui::GetContentRegionAvail().x, px(1000));
  ImGui::BeginChild("kol", {w, 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  toggle("Yalnız önemli olanlar", g_quiet, "Bilgi düzeyindeki bulguları gizle");
  gap(2);
  size_t n = 0;
  for (size_t i = 0; i < v.size(); i++) {
    const Finding& f = v[i];
    if (g_quiet && f.level == Finding::Info) continue;
    n++;
    ImGui::PushID((int)i);
    beginCard("b", {0, 0}, 14, ImGuiChildFlags_AutoResizeY);
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    const ImU32 c = levelColor(f.level);
    icon(d, f.level >= Finding::Warning ? Ico::Warning : f.level == Finding::Notice ? Ico::Flag : Ico::Info, {p.x + px(9), p.y + px(11)}, 18, c);
    const float gw = ui::width(f.group, Face::Text, 13.5f) + px(14);
    ImGui::SetCursorScreenPos({p.x + ImGui::GetContentRegionAvail().x - gw, p.y});
    chip(f.group.c_str(), c);
    ImGui::SetCursorScreenPos({p.x + px(30), p.y});
    ImGui::BeginGroup();
    {
      Use u(Face::Bold, 16);
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - gw - px(12));
      ImGui::TextUnformatted(f.title.c_str());
      ImGui::PopTextWrapPos();
    }
    if (!f.detail.empty()) wrapped(f.detail, C.dim, Face::Text, 15);
    if (!f.at.empty()) addresses(f.at, 24);
    ImGui::EndGroup();
    endCard();
    ImGui::PopID();
  }
  if (!n) dimText("Gösterilecek bulgu yok.");
  ImGui::EndChild();
  gap(10);
  ImGui::EndChild();
}

template <class V>
void fill(std::vector<int>& rows, const V& v) {
  if (rows.size() != v.size()) rows.resize(v.size()), std::iota(rows.begin(), rows.end(), 0);
}
// Satırları anahtara göre dizer; eşitlerde özgün sıra kalır
template <class K>
void order(Grid& g, std::vector<int>& rows, K key) {
  if (!g.sortChanged) return;
  std::stable_sort(rows.begin(), rows.end(), [&](int a, int b) { return g.desc ? key(b) < key(a) : key(a) < key(b); });
  g.reset();
}

std::string where(u64 func, u64 at) {
  const int f = doc->p().functionIndex(func) >= 0 ? doc->p().functionIndex(func) : doc->p().functionContaining(at);
  return f >= 0 ? funcTitle((u32)f) : std::string();
}

// Dosyada bulunan numaralar ile çalışırken görülenler
struct TrickRow {
  Trick t;
  bool ran = false, live = false;  // live: dosyada görünmüyordu, çalışırken yakalandı
};
std::vector<TrickRow> g_tricks;
u64 g_trickVersion = ~0ull;  // hiç toplanmadıysa ~0
void gatherTricks() {
  if (g_trickVersion == doc->s->run->version()) return;
  g_trickVersion = doc->s->run->version(), g_tricks.clear();
  for (auto& t : doc->s->tricks) g_tricks.push_back({t});
  if (doc->s->run->empty()) return;
  for (auto& x : doc->s->run->tricks(*doc->s)) {
    if (x.live) { g_tricks.push_back({x.t, true, true}); continue; }
    for (auto& r : g_tricks)
      if (r.t.at == x.t.at && r.t.title == x.t.title) r.ran = true;
  }
}

void trickTab() {
  gatherTricks();
  const auto& v = g_tricks;
  if (v.empty()) return emptyState(Ico::Shield, "İncelemeyi zorlaştıran bir numara bulunamadı", "Hata ayıklayıcı, sanal makine, süre ölçümü ve gizleme izlerine bakıldı. Program çalıştırılırsa o sırada denedikleri de buraya yazılır.");
  fill(g_trickRows, v);
  sideBySide(
      [&](ImVec2 z) {
        const auto e = g_trick.draw("numara", z, {{"Tür", 200}, {"Ne yapıyor", -3}, {"Çalışırken", 150}, {"Fonksiyon", -2}, {"Adres", 110}}, v.size(), [&](size_t i, int c) -> Cell {
          const TrickRow& w = v[(size_t)g_trickRows[i]];
          const Trick& t = w.t;
          if (c == 0) return {trickKindName(t.kind), t.weak ? C.dim : C.warn};
          if (c == 1) return {t.title, t.weak ? C.dim : C.text};
          if (c == 2) return {w.live ? "yalnız çalışırken" : w.ran ? "denedi" : "", w.live ? C.bad : C.warn};
          if (c == 3) return {where(t.func, t.at), C.func, true};
          return {hex(t.at), C.dim, true};
        });
        order(g_trick, g_trickRows, [&](int i) {
          const TrickRow& w = v[(size_t)i];
          const Trick& t = w.t;
          return std::pair(g_trick.sort == 0 ? std::string(trickKindName(t.kind)) : g_trick.sort == 1 ? t.title : g_trick.sort == 2 ? std::string(w.live ? "a" : w.ran ? "b" : "c") : g_trick.sort == 3 ? where(t.func, t.at) : std::string(), t.at);
        });
        if (e.doubled >= 0) go(v[(size_t)g_trickRows[(size_t)e.doubled]].t.at, Page::Code);
      },
      [&] {
        if (g_trick.sel < 0) return dimText("Ayrıntısı için bir satır seç.");
        if ((size_t)g_trick.sel >= v.size()) return;
        const TrickRow& w = v[(size_t)g_trickRows[(size_t)g_trick.sel]];
        const Trick& t = w.t;
        title(t.title.c_str());
        gap(2);
        chip(trickKindName(t.kind), t.weak ? C.off : C.warn);
        if (w.ran) ImGui::SameLine(0, px(6)), chip(w.live ? "çalışırken görüldü" : "çalışırken denedi", C.bad);
        if (t.weak) ImGui::SameLine(0, px(6)), chip("iyi niyetli programlarda da görülür", C.off);
        gap(4);
        wrapped(t.detail, C.dim);
        gap(6);
        caption("YERİ");
        if (const int f = doc->p().functionContaining(t.at); f >= 0) funcLink((u32)f, 0, true);
        addrLink(t.at, Page::Asm);
      });
}

void hiddenTab() {
  const auto& v = doc->s->secrets->strings;
  const auto& hs = doc->s->secrets->hashes;
  if (v.empty() && hs.empty()) return emptyState(Ico::Lock, "Gizlenmiş metin bulunamadı", "Yığında parça parça kurulan, xor'lanmış ya da çözücü fonksiyonla açılan metinlere bakıldı.");
  fill(g_hidRows, v);
  sideBySide(
      [&](ImVec2 z) {
        const float hh = hs.empty() ? 0 : v.empty() ? z.y : std::min(z.y * 0.45f, px(60) + (float)hs.size() * px(27));
        if (!v.empty()) {
          const auto e = g_hid.draw("gizli", {z.x, z.y - hh - (hh > 0 ? px(30) : 0)}, {{"Adres", 110}, {"Nasıl", 160}, {"Metin", -4}, {"Fonksiyon", -2}}, v.size(), [&](size_t i, int c) -> Cell {
            const HiddenString& s = v[(size_t)g_hidRows[i]];
            if (c == 0) return {hex(s.at), C.dim, true};
            if (c == 1) return {hiddenKindName(s.kind), s.weak ? C.off : C.text};
            if (c == 2) return {shown(s.text), C.string, true};
            return {where(s.func, s.at), C.func, true};
          });
          order(g_hid, g_hidRows, [&](int i) {
            const HiddenString& s = v[(size_t)i];
            return std::pair(g_hid.sort == 1 ? std::string(hiddenKindName(s.kind)) : g_hid.sort == 2 ? lower(s.text) : g_hid.sort == 3 ? where(s.func, s.at) : std::string(), s.at);
          });
          if (e.clicked >= 0) g_hash.sel = -1;
          if (e.doubled >= 0) go(v[(size_t)g_hidRows[(size_t)e.doubled]].at);
        }
        if (!hs.empty()) {
          gap(4);
          caption("ÖZETİNDEN TANINAN API ADLARI");
          const auto e = g_hash.draw("ozet", ImGui::GetContentRegionAvail(), {{"Adres", 110}, {"Değer", 110}, {"API", -2}, {"Yöntem", -1}, {"Fonksiyon", -2}}, hs.size(), [&](size_t i, int c) -> Cell {
            const HashedName& s = hs[i];
            if (c == 0) return {hex(s.at), C.dim, true};
            if (c == 1) return {std::format("{:08X}", s.value), C.number, true};
            if (c == 2) return {s.name, C.import, true};
            if (c == 3) return {s.algorithm, C.dim};
            return {where(s.func, s.at), C.func, true};
          });
          if (e.clicked >= 0) g_hid.sel = -1;
          if (e.doubled >= 0) go(hs[(size_t)e.doubled].at);
        }
      },
      [&] {
        if (g_hid.sel >= 0 && !v.empty()) {
          const HiddenString& s = v[(size_t)g_hidRows[(size_t)g_hid.sel]];
          title("Gizlenmiş metin");
          gap(2);
          chip(hiddenKindName(s.kind), C.accent);
          if (s.wide) ImGui::SameLine(0, px(6)), chip("UTF-16", C.off);
          if (s.weak) ImGui::SameLine(0, px(6)), chip("derleyici de böyle yazmış olabilir", C.off);
          gap(4);
          wrapped(s.text, C.string, Face::Mono, 14.5f);
          gap(4);
          if (button("Kopyala", Look::Outline, Ico::Copy)) plat::copyText(s.text);
          gap(4);
          field("Yeri", hex(s.at), 90, true);
          if (!s.key.empty()) field("Anahtar", s.key, 90, true);
          if (const int f = doc->p().functionContaining(s.at); f >= 0) caption("BULUNDUĞU FONKSİYON"), funcLink((u32)f, 0, true);
          if (const int f = s.decoder ? doc->p().functionIndex(s.decoder) : -1; f >= 0) gap(4), caption("ÇÖZEN FONKSİYON"), funcLink((u32)f, 0, true);
        } else if (g_hash.sel >= 0 && g_hash.sel < (int)hs.size()) {
          const HashedName& s = hs[(size_t)g_hash.sel];
          title(s.name.c_str());
          gap(2);
          wrapped("Program bu API'nin adını yazmak yerine özetini saklıyor; böylece metin aramasında görünmüyor.", C.dim);
          gap(4);
          field("Değer", std::format("{:08X}", s.value), 90, true), field("Yöntem", s.algorithm, 90), field("Yeri", hex(s.at), 90, true);
          if (const int f = doc->p().functionContaining(s.at); f >= 0) caption("BULUNDUĞU FONKSİYON"), funcLink((u32)f, 0, true);
        } else {
          dimText("Ayrıntısı için bir satır seç.");
          if (!doc->s->secrets->decoders.empty()) {
            gap(6), caption("ÇÖZÜCÜ FONKSİYONLAR");
            for (auto& q : doc->s->secrets->decoders) {
              const int f = doc->p().functionIndex(q.func);
              if (f < 0) continue;
              funcLink((u32)f, 0, false);
              dimText(std::format("{} yerde çağrılıyor, {} metin çözüldü", q.sites, q.solved).c_str());
            }
          }
        }
      });
}

void cryptoTab() {
  const auto& v = doc->s->crypto;
  if (v.empty()) return emptyState(Ico::Lock, "Bilinen bir algoritma bulunamadı", "Şifreleme, özet, sağlama, kodlama ve sıkıştırma algoritmalarının sabit ve tablolarına bakıldı.");
  fill(g_cryptoRows, v);
  sideBySide(
      [&](ImVec2 z) {
        const auto e = g_crypto.draw("kripto", z, {{"Algoritma", 170}, {"Tür", 130}, {"Neyinden tanındı", -3}, {"Kullanan", 90, true}, {"Adres", 110}}, v.size(), [&](size_t i, int c) -> Cell {
          const CryptoHit& h = v[(size_t)g_cryptoRows[i]];
          if (c == 0) return {h.name, h.weak ? C.dim : C.text};
          if (c == 1) return {h.group, C.dim};
          if (c == 2) return {h.what, C.dim};
          if (c == 3) return {std::to_string(h.funcs.size()), C.dim};
          return {hex(h.va), C.dim, true};
        });
        order(g_crypto, g_cryptoRows, [&](int i) {
          const CryptoHit& h = v[(size_t)i];
          return std::tuple(g_crypto.sort == 0 ? lower(h.name) : g_crypto.sort == 1 ? std::string(h.group) : g_crypto.sort == 2 ? h.what : std::string(), g_crypto.sort == 3 ? h.funcs.size() : 0, h.va);
        });
        if (e.doubled >= 0) go(v[(size_t)g_cryptoRows[(size_t)e.doubled]].va);
      },
      [&] {
        if (g_crypto.sel < 0) return dimText("Kullanan fonksiyonlar için bir satır seç.");
        const CryptoHit& h = v[(size_t)g_cryptoRows[(size_t)g_crypto.sel]];
        title(h.name.c_str());
        gap(2);
        chip(h.group, C.accent);
        if (h.weak) ImGui::SameLine(0, px(6)), chip("başka amaçla da kullanılıyor olabilir", C.off);
        gap(4);
        wrapped("Tanıyan iz: " + h.what, C.dim);
        gap(2);
        addrLink(h.va);
        gap(6);
        caption("KULLANAN FONKSİYONLAR");
        users(h.funcs, "Doğrudan kullanan bir fonksiyon bulunamadı.");
      });
}

void indicatorTab() {
  const auto& v = doc->s->indicators;
  if (v.empty()) return emptyState(Ico::Globe, "Adres, yol ya da anahtar bulunamadı", "Metinlerde URL, IP adresi, e-posta, kayıt defteri anahtarı, dosya yolu ve program adı arandı.");
  if (g_indUsed != g_indFilter) {
    g_indUsed = g_indFilter, g_indRows.clear(), g_ind.reset();
    const std::string q = lower(g_indFilter);
    for (size_t i = 0; i < v.size(); i++)
      if (q.empty() || lower(v[i].text).find(q) != std::string::npos || lower(v[i].kind).find(q) != std::string::npos) g_indRows.push_back((int)i);
    g_ind.sortChanged = true;
  }
  sideBySide(
      [&](ImVec2 z) {
        gap(2);
        search("##iz", "Süz", g_indFilter, px(320));
        gap(2);
        const auto e = g_ind.draw("iz", {z.x, ImGui::GetContentRegionAvail().y}, {{"Tür", 130}, {"Metin", -4}, {"Kullanan", 90, true}, {"Adres", 110}}, g_indRows.size(), [&](size_t i, int c) -> Cell {
          const Indicator& h = v[(size_t)g_indRows[i]];
          if (c == 0) return {h.kind, h.kind == "URL" || h.kind == "IP adresi" ? C.warn : C.dim};
          if (c == 1) return {shown(h.text), C.string, true};
          if (c == 2) return {std::to_string(h.funcs.size()), C.dim};
          return {hex(h.va), C.dim, true};
        });
        order(g_ind, g_indRows, [&](int i) {
          const Indicator& h = v[(size_t)i];
          return std::tuple(g_ind.sort == 0 ? h.kind : g_ind.sort == 1 ? lower(h.text) : std::string(), g_ind.sort == 2 ? h.funcs.size() : 0, h.va);
        });
        if (e.doubled >= 0) go(v[(size_t)g_indRows[(size_t)e.doubled]].va, Page::Asm);
      },
      [&] {
        if (g_ind.sel < 0 || g_ind.sel >= (int)g_indRows.size()) return dimText("Kullanan fonksiyonlar için bir satır seç.");
        const Indicator& h = v[(size_t)g_indRows[(size_t)g_ind.sel]];
        chip(h.kind.c_str(), C.accent);
        gap(4);
        wrapped(h.text, C.string, Face::Mono, 14.5f);
        gap(4);
        if (button("Kopyala", Look::Outline, Ico::Copy)) plat::copyText(h.text);
        gap(6);
        caption("KULLANAN FONKSİYONLAR");
        users(h.funcs, "Metni doğrudan kullanan bir fonksiyon bulunamadı.");
      });
}

void fileTab() {
  const auto& v = doc->s->secrets->files;
  if (v.empty()) return emptyState(Ico::Layers, "İçinde başka bir program yok", "Dosyada açık ya da basit bir anahtarla xor'lanmış EXE / DLL arandı.");
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(14)});
  ImGui::BeginChild("gomulu", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  ImGui::BeginChild("kol", {std::min(ImGui::GetContentRegionAvail().x, px(820)), 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  for (size_t i = 0; i < v.size(); i++) {
    const EmbeddedFile& f = v[i];
    ImGui::PushID((int)i);
    beginCard("g", {0, 0}, 16, ImGuiChildFlags_AutoResizeY);
    title(std::format("Gömülü program {}", i + 1).c_str());
    gap(2);
    field("Boy", human(f.data.size()), 110);
    field("Dosyadaki yeri", hex(f.offset), 110, true);
    field("Anahtar", f.key.empty() ? "yok, açık duruyor" : f.key, 110, !f.key.empty());
    gap(4);
    if (button("Burada incele", Look::Primary, Ico::Search)) {
      std::string err;
      if (const auto img = Image::parse(f.data, std::format("{}-gomulu-{}", doc->name, i + 1), err)) later([img] { openImage(img); });
      else toast(err, Ico::Warning);
    }
    tip("Diske yazılmadan, bellekten açılır. Şu anki dosya kapanır.");
    ImGui::SameLine();
    if (button("Dosyaya kaydet...", Look::Outline, Ico::Save))
      later([d = doc, i] {
        const auto& q = d->s->secrets->files[i];
        const std::wstring p = plat::pickSave(L"Gömülü programı kaydet", std::filesystem::path(toWide(d->name)).stem().wstring() + L"-gomulu-" + std::to_wstring(i + 1) + L".bin", {{L"Ham veri", L"*.bin"}});
        if (p.empty()) return;
        if (writeFile(p, {(const char*)q.data.data(), q.data.size()})) toast("Kaydedildi", Ico::Save), plat::showInFolder(p);
        else toast("Dosya yazılamadı", Ico::Warning);
      });
    if (f.va) {
      ImGui::SameLine();
      if (button("Yerini göster", Look::Plain, Ico::Binary)) go(f.va, Page::Hex);
    }
    endCard();
    ImGui::PopID();
  }
  ImGui::EndChild();
  ImGui::EndChild();
}

}  // namespace

void drawFindings() {
  const Session& s = *doc->s;
  gatherTricks();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(8), 0});
  {
    Head h("Bulgular");
    static const char* const names[] = {"Bulgular", "Numaralar", "Gizli metinler", "Algoritmalar", "İzler", "Gömülü dosyalar"};
    const size_t n[] = {s.findings.size(), g_tricks.size(), s.secrets->strings.size() + s.secrets->hashes.size(), s.crypto.size(), s.indicators.size(), s.secrets->files.size()};
    std::string t[6];
    for (int i = 0; i < 6; i++) t[i] = n[i] && i ? std::format("{}  {}", names[i], n[i]) : names[i];
    segmented("sekme", g_tab, {t[0].c_str(), t[1].c_str(), t[2].c_str(), t[3].c_str(), t[4].c_str(), t[5].c_str()});
  }
  ImGui::PopStyleVar();
  switch (g_tab) {
    case 0: findingCards(); break;
    case 1: trickTab(); break;
    case 2: hiddenTab(); break;
    case 3: cryptoTab(); break;
    case 4: indicatorTab(); break;
    default: fileTab(); break;
  }
}

// ---------------------------------------------------------------- metinler

namespace {
struct StringPage {
  Grid g;
  std::vector<u32> rows, uses;   // uses: metnin kaç yerden kullanıldığı
  std::vector<std::vector<u32>> by;  // metni kullanan fonksiyonlar
  std::string filter, used = "\x01";
  bool only = false, usedOnly = false;

  void build() {
    const Program& p = doc->p();
    if (uses.size() != p.strings.size()) {
      uses.resize(p.strings.size()), by.assign(p.strings.size(), {});
      for (size_t i = 0; i < uses.size(); i++) uses[i] = (u32)p.xrefsTo(p.strings[i].va).size();
      for (u32 f = 0; f < doc->s->map->info.size(); f++)
        for (u32 k : doc->info(f).strings)
          if (k < by.size()) by[k].push_back(f);
    }
    used = filter, usedOnly = only, rows.clear();
    const std::string q = lower(filter);
    for (u32 i = 0; i < p.strings.size(); i++)
      if ((!only || uses[i]) && (q.empty() || lower(p.strings[i].text).find(q) != std::string::npos)) rows.push_back(i);
    g.sortChanged = true;
  }
  void sort() {
    const Program& p = doc->p();
    std::stable_sort(rows.begin(), rows.end(), [&](u32 a, u32 b) {
      if (g.desc) std::swap(a, b);
      const StringItem &x = p.strings[a], &y = p.strings[b];
      switch (g.sort) {
        case 1: return x.wide < y.wide;
        case 2: return x.bytes < y.bytes;
        case 3: return uses[a] < uses[b];
        case 4: return _stricmp(x.text.c_str(), y.text.c_str()) < 0;
        default: return x.va < y.va;
      }
    });
    g.reset();
  }
};
StringPage g_str;
}  // namespace

void drawStrings() {
  StringPage& P = g_str;
  if (P.used != P.filter || P.usedOnly != P.only) P.build(), P.sort();
  {
    Head h("Metinler", std::format("{} / {}", P.rows.size(), doc->p().strings.size()));
    search("##metin", "Metinlerde ara", P.filter, px(340), ImGui::IsWindowAppearing());
    ImGui::SameLine(0, px(14));
    ImGui::SetCursorPosY(ImGui::GetCursorPosY() + px(2));
    toggle("Yalnız kullanılanlar", P.only, "Kodda başvurulan metinler");
  }
  sideBySide(
      [&](ImVec2 z) {
        const auto& v = doc->p().strings;
        const auto e = P.g.draw("metinler", z, {{"Adres", 110}, {"Tür", 76}, {"Boy", 64, true}, {"Kullanım", 82, true}, {"Metin", -1}}, P.rows.size(), [&](size_t i, int c) -> Cell {
          const StringItem& s = v[P.rows[i]];
          if (c == 0) return {hex(s.va), C.dim, true};
          if (c == 1) return {s.wide ? "UTF-16" : "8 bit", C.off};
          if (c == 2) return {std::to_string(s.bytes / (s.wide ? 2 : 1)), C.dim};
          if (c == 3) return {P.uses[P.rows[i]] ? std::to_string(P.uses[P.rows[i]]) : "", C.dim};
          return {shown(s.text.substr(0, 400)), C.string, true};
        });
        if (P.g.sortChanged) P.sort();
        if (e.clicked >= 0) setCursor(v[P.rows[(size_t)e.clicked]].va);
        if (e.doubled >= 0) go(v[P.rows[(size_t)e.doubled]].va, Page::Asm);
        if (e.context >= 0) askXrefs(v[P.rows[(size_t)e.context]].va);
      },
      [&] {
        if (P.g.sel < 0 || P.g.sel >= (int)P.rows.size()) return dimText("Tamamını ve kullanan fonksiyonları görmek için bir metin seç.", true);
        const u32 k = P.rows[(size_t)P.g.sel];
        const StringItem& s = doc->p().strings[k];
        wrapped(s.text.substr(0, 6000), C.string, Face::Mono, 14.5f);
        gap(4);
        if (button("Kopyala", Look::Outline, Ico::Copy)) plat::copyText(s.text);
        ImGui::SameLine();
        if (button("Hex", Look::Plain, Ico::Binary)) go(s.va, Page::Hex);
        gap(4);
        field("Adres", hex(s.va), 80, true);
        if (const Section* q = doc->img().sectionAt(s.va)) field("Bölüm", q->name, 80);
        gap(4);
        caption("KULLANAN FONKSİYONLAR");
        users(P.by[k], P.uses[k] ? "Bir fonksiyonun içinden değil, veriden gösteriliyor (X ile yerlerine bak)." : "Kodda doğrudan kullanılmıyor.");
      });
}

// ---------------------------------------------------------------- API'ler

namespace {
struct ApiPage {
  Grid g, ge;
  int tab = 0;
  std::vector<u32> rows, erows;
  std::vector<std::vector<std::pair<u32, u32>>> by;  // içe aktarma -> (fonksiyon, çağrı)
  std::vector<const ApiTag*> tag;
  std::string filter, used = "\x01";

  void build() {
    const Image& I = doc->img();
    if (by.size() != I.imports.size()) {
      by.assign(I.imports.size(), {}), tag.resize(I.imports.size());
      for (size_t i = 0; i < tag.size(); i++) tag[i] = apiTag(I.imports[i].name);
      for (u32 f = 0; f < doc->s->map->info.size(); f++)
        for (u32 k = 0; k < doc->info(f).calls.size(); k++)
          if (const i32 m = doc->info(f).calls[k].import; m >= 0 && (size_t)m < by.size()) by[(size_t)m].push_back({f, k});
    }
    used = filter, rows.clear(), erows.clear();
    const std::string q = lower(filter);
    auto has = [&](const std::string& s) { return lower(s).find(q) != std::string::npos; };
    for (u32 i = 0; i < I.imports.size(); i++)
      if (q.empty() || has(I.imports[i].name) || has(I.imports[i].dll) || (tag[i] && has(tag[i]->title))) rows.push_back(i);
    for (u32 i = 0; i < I.exports.size(); i++)
      if (q.empty() || has(I.exports[i].name) || has(demangle(I.exports[i].name))) erows.push_back(i);
    sort(), sortE();
  }
  void sort() {
    const auto& v = doc->img().imports;
    std::stable_sort(rows.begin(), rows.end(), [&](u32 a, u32 b) {
      if (g.desc) std::swap(a, b);
      switch (g.sort) {
        case 1: return _stricmp(v[a].dll.c_str(), v[b].dll.c_str()) < 0;
        case 2: return std::string_view(tag[a] ? tag[a]->title : "~") < std::string_view(tag[b] ? tag[b]->title : "~");
        case 3: return by[a].size() < by[b].size();
        default: return _stricmp(v[a].name.c_str(), v[b].name.c_str()) < 0;
      }
    });
    g.reset();
  }
  void sortE() {
    const auto& v = doc->img().exports;
    std::stable_sort(erows.begin(), erows.end(), [&](u32 a, u32 b) {
      if (ge.desc) std::swap(a, b);
      if (ge.sort == 1) return v[a].ordinal < v[b].ordinal;
      if (ge.sort == 2) return v[a].va < v[b].va;
      return _stricmp(v[a].name.c_str(), v[b].name.c_str()) < 0;
    });
    ge.reset();
  }
};
ApiPage g_api;

std::string protoText(const ApiProto& a) {
  std::string t = a.ret.type + " " + a.name + "(";
  for (size_t k = 0; k < a.params.size(); k++) t += (k ? ",\n    " : "\n    ") + a.params[k].type + (a.params[k].name.empty() ? "" : " " + a.params[k].name);
  return t + (a.params.empty() ? "void)" : ")");
}
}  // namespace

void drawApis() {
  ApiPage& P = g_api;
  if (P.used != P.filter) P.build();
  const Image& I = doc->img();
  {
    Head h("API'ler", std::format("{} / {}", P.tab ? P.erows.size() : P.rows.size(), P.tab ? I.exports.size() : I.imports.size()));
    search("##api", "Ad, DLL ya da konu", P.filter, px(300), ImGui::IsWindowAppearing());
    ImGui::SameLine(0, px(14));
    const std::string a = std::format("Kullandığı  {}", I.imports.size()), b = std::format("Dışarı verdiği  {}", I.exports.size());
    segmented("yon", P.tab, {a.c_str(), b.c_str()});
  }
  if (P.tab) {
    if (I.exports.empty()) return emptyState(Ico::Plug, "Dışarı verdiği fonksiyon yok", "Genelde yalnız DLL'ler dışarı fonksiyon verir.");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(8), px(4)});
    ImGui::BeginChild("disa", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    const auto e = P.ge.draw("disalar", ImGui::GetContentRegionAvail(), {{"Ad", -3}, {"Sıra", 70}, {"Adres", 120}, {"Görevi", -3}}, P.erows.size(), [&](size_t i, int c) -> Cell {
      const Export& x = I.exports[P.erows[i]];
      const int f = doc->p().functionIndex(x.va);
      if (c == 0) return {x.name.empty() ? std::format("#{}", x.ordinal) : demangle(x.name), f >= 0 ? C.func : C.global, true};
      if (c == 1) return {std::to_string(x.ordinal), C.dim};
      if (c == 2) return {x.forwarder.empty() ? hex(x.va) : "", C.dim, true};
      return {!x.forwarder.empty() ? "yönlendiriyor: " + x.forwarder : f >= 0 ? funcNote((u32)f) : "veri", C.dim};
    });
    if (P.ge.sortChanged) P.sortE();
    if (e.doubled >= 0 && I.exports[P.erows[(size_t)e.doubled]].forwarder.empty()) go(I.exports[P.erows[(size_t)e.doubled]].va, doc->p().functionIndex(I.exports[P.erows[(size_t)e.doubled]].va) >= 0 ? Page::Code : Page::Asm);
    ImGui::EndChild();
    return;
  }
  if (I.imports.empty()) return emptyState(Ico::Plug, "İçe aktarılan API yok", "Program API'lerini çalışırken buluyor olabilir; Bulgular sayfasındaki numaralara bak.");
  sideBySide(
      [&](ImVec2 z) {
        const auto e = P.g.draw("apiler", z, {{"Ad", -3}, {"DLL", -2}, {"Konu", -2}, {"Çağrı", 76, true}}, P.rows.size(), [&](size_t i, int c) -> Cell {
          const u32 k = P.rows[i];
          const Import& m = I.imports[k];
          if (c == 0) return {demangle(m.name), C.import, true};
          if (c == 1) return {m.dll + (m.delay ? "  (gecikmeli)" : ""), C.dim};
          if (c == 2) return {P.tag[k] ? P.tag[k]->title : "", C.dim};
          return {P.by[k].empty() ? "" : std::to_string(P.by[k].size()), C.dim};
        });
        if (P.g.sortChanged) P.sort();
        if (e.clicked >= 0) setCursor(I.imports[P.rows[(size_t)e.clicked]].iat);
        if (e.doubled >= 0) askXrefs(I.imports[P.rows[(size_t)e.doubled]].iat);
      },
      [&] {
        if (P.g.sel < 0 || P.g.sel >= (int)P.rows.size()) return dimText("Nerede, hangi değerlerle çağrıldığını görmek için bir API seç.", true);
        const u32 k = P.rows[(size_t)P.g.sel];
        const Import& m = I.imports[k];
        title(demangle(m.name).c_str());
        dimText((m.dll + (P.tag[k] ? std::string("   ") + P.tag[k]->title : "")).c_str());
        if (const ApiProto* a = findApi(m.name)) gap(4), wrapped(protoText(*a), C.dim, Face::Mono, 13.5f);
        gap(4);
        if (button(hasStop(m.iat) ? "Artık durma" : "Çağrılınca dur", Look::Outline, Ico::Bug)) toggleStop(m.iat);
        tip("Program çalışırken bu API'ye girildiği anda durur");
        gap(6);
        const auto& u = P.by[k];
        caption(std::format("ÇAĞRILDIĞI YERLER  ({})", u.size()).c_str());
        if (u.empty()) dimText("Doğrudan çağıran bulunamadı; adresi veri olarak alınıyor olabilir.", true);
        size_t n = 0;
        for (auto& [f, c] : u) {
          if (n++ >= 150) {
            dimText(std::format("ve {} yer daha", u.size() - 150).c_str());
            break;
          }
          const CallUse& q = doc->info(f).calls[c];
          ImGui::PushID((int)n);
          const float w = ImGui::GetContentRegionAvail().x;
          std::string args;
          for (size_t j = 0; j < q.args.size(); j++) args += (j ? ", " : "") + q.args[j].text;
          if (!args.empty()) args = "(" + args + ")";
          const float ah = args.empty() ? 0 : F.mono->CalcTextSizeA(13.5f * scale, FLT_MAX, w - px(12), args.c_str()).y, hh = px(24) + ah + px(args.empty() ? 2 : 8);
          const ImVec2 p = ImGui::GetCursorScreenPos();
          if (ImGui::InvisibleButton("c", {w, hh})) go(q.at, Page::Code);
          const bool hov = ImGui::IsItemHovered();
          ImDrawList* d = ImGui::GetWindowDrawList();
          if (hov) d->AddRectFilled({p.x - px(6), p.y}, {p.x + w + px(6), p.y + hh}, C.hover, px(6)), ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
          textClip(d, {p.x, p.y + px(3)}, w - px(100), C.func, funcTitle(f), Face::Mono, 14);
          const std::string at = hex(q.at);
          ui::text(d, {p.x + w - ui::width(at, Face::Mono, 13), p.y + px(4)}, C.off, at, Face::Mono, 13);
          d->AddText(F.mono, 13.5f * scale, {p.x + px(10), p.y + px(24)}, C.dim, args.c_str(), nullptr, w - px(12));
          ImGui::PopID();
        }
      });
}

// ---------------------------------------------------------------- sınıflar

namespace {
struct ClassPage {
  Grid g;
  std::vector<int> rows;
  std::string filter, used = "\x01";
};
ClassPage g_cls;
}  // namespace

void drawClasses() {
  ClassPage& P = g_cls;
  const auto& v = doc->s->classes->classes;
  if (v.empty()) return emptyState(Ico::Cube, "C++ sınıfı bulunamadı", "Sınıflar RTTI bilgisinden ve sanal tablolardan çıkarılır. Program C ile yazılmış ya da RTTI kapatılmış olabilir.");
  if (P.used != P.filter) {
    P.used = P.filter, P.rows.clear();
    const std::string q = lower(P.filter);
    for (size_t i = 0; i < v.size(); i++)
      if (q.empty() || lower(v[i].name).find(q) != std::string::npos) P.rows.push_back((int)i);
    P.g.sortChanged = true;
  }
  auto methods = [&](int i) {
    size_t n = 0;
    for (auto& t : v[(size_t)i].vtables) n += t.methods.size();
    return n;
  };
  {
    Head h("Sınıflar", std::format("{} / {}", P.rows.size(), v.size()));
    search("##sinif", "Sınıf ara", P.filter, px(320), ImGui::IsWindowAppearing());
  }
  sideBySide(
      [&](ImVec2 z) {
        const auto e = P.g.draw("siniflar", z, {{"Ad", -4}, {"Tabanı", -3}, {"Metot", 70, true}, {"Boy", 70, true}}, P.rows.size(), [&](size_t i, int c) -> Cell {
          const ClassInfo& k = v[(size_t)P.rows[i]];
          if (c == 0) return {k.name, k.hasRtti ? C.type : C.dim, true};
          if (c == 1) {
            std::string b;
            for (auto& x : k.bases) b += (b.empty() ? "" : ", ") + x.name;
            return {b, C.dim, true};
          }
          if (c == 2) return {std::to_string(methods(P.rows[i])), C.dim};
          return {k.size ? std::to_string(k.size) : "", C.dim};
        });
        order(P.g, P.rows, [&](int i) { return std::tuple(P.g.sort == 1 && !v[(size_t)i].bases.empty() ? lower(v[(size_t)i].bases[0].name) : std::string(), P.g.sort == 2 ? methods(i) : 0, P.g.sort == 3 ? v[(size_t)i].size : 0, lower(v[(size_t)i].name)); });
        if (e.doubled >= 0 && !v[(size_t)P.rows[(size_t)e.doubled]].vtables.empty()) go(v[(size_t)P.rows[(size_t)e.doubled]].vtables[0].va, Page::Asm);
      },
      [&] {
        if (P.g.sel < 0 || P.g.sel >= (int)P.rows.size()) return dimText("Metotlarını ve alanlarını görmek için bir sınıf seç.", true);
        const ClassInfo& k = v[(size_t)P.rows[(size_t)P.g.sel]];
        {
          Use u(Face::Bold, 17);
          ImGui::PushTextWrapPos(0);
          ImGui::TextUnformatted(k.name.c_str());
          ImGui::PopTextWrapPos();
        }
        if (!k.hasRtti) dimText("Adı dosyada yok; yalnız sanal tablosundan bulundu.", true);
        gap(2);
        if (k.size) field("Boy", std::format("{} bayt", k.size), 90);
        if (!k.bases.empty()) {
          gap(4), caption("TABAN SINIFLAR");
          for (auto& b : k.bases) {
            ImGui::PushID(&b);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            if (ImGui::InvisibleButton("t", {w, px(22)}))
              for (size_t i = 0; i < P.rows.size(); i++)
                if (v[(size_t)P.rows[i]].name == b.name) P.g.reveal((int)i);
            if (ImGui::IsItemHovered()) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            textClip(ImGui::GetWindowDrawList(), {p.x, p.y + px(3)}, w, C.type, b.name + (b.isVirtual ? "  (sanal)" : b.offset ? std::format("  +{:#x}", b.offset) : ""), Face::Mono, 14);
            ImGui::PopID();
          }
        }
        auto list = [&](const char* name, const std::vector<u64>& at) {
          if (at.empty()) return;
          gap(4), caption(name);
          for (u64 a : at)
            if (const int f = doc->p().functionIndex(a); f >= 0) funcLink((u32)f, 0, false);
        };
        list("KURUCULAR", k.ctors), list("YIKICILAR", k.dtors);
        for (auto& t : k.vtables) {
          gap(4);
          caption(t.offset ? std::format("SANAL TABLO  (nesnede +{:#x})", t.offset).c_str() : "SANAL TABLO");
          ImGui::PushID((const void*)(uintptr_t)t.va);
          addrLink(t.va, Page::Asm);
          for (size_t i = 0; i < t.methods.size() && i < 300; i++) {
            const int f = doc->p().functionIndex(t.methods[i]);
            ImGui::PushID((int)i);
            const ImVec2 p = ImGui::GetCursorScreenPos();
            ui::text(ImGui::GetWindowDrawList(), {p.x, p.y + px(4)}, C.off, std::format("{:>3}", i), Face::Mono, 13);
            ImGui::SetCursorScreenPos({p.x + px(34), p.y});
            if (f >= 0) funcLink((u32)f, 0, false);
            else addrLink(t.methods[i]);
            ImGui::PopID();
          }
          ImGui::PopID();
        }
        if (!k.fields.empty()) {
          gap(4), caption("ALANLAR");
          for (auto& f : k.fields) {
            const ImVec2 p = ImGui::GetCursorScreenPos();
            const float w = ImGui::GetContentRegionAvail().x;
            ImDrawList* d = ImGui::GetWindowDrawList();
            ui::text(d, {p.x, p.y + px(2)}, C.off, std::format("+{:X}", f.offset), Face::Mono, 13.5f);
            textClip(d, {p.x + px(60), p.y + px(2)}, w - px(150), C.type, f.type.empty() ? "?" : f.type, Face::Mono, 13.5f);
            const std::string n = std::format("{} kullanım", f.uses);
            ui::text(d, {p.x + w - ui::width(n, Face::Text, 13.5f), p.y + px(2)}, C.off, n, Face::Text, 13.5f);
            ImGui::Dummy({w, px(19)});
          }
        }
      });
}

// ---------------------------------------------------------------- arama

namespace {
struct SearchPage {
  Grid g;
  std::string text, asked;
  SearchOptions o, askedO;
  std::vector<SearchHit> hits;
  std::vector<int> rows;
  std::shared_ptr<std::atomic<bool>> cancel;
  bool running = false;
  double typed = 0, took = 0;
  u64 serial = 0;

  bool same() const {
    return asked == text && o.names == askedO.names && o.strings == askedO.strings && o.comments == askedO.comments && o.numbers == askedO.numbers && o.bytes == askedO.bytes && o.code == askedO.code && o.regex == askedO.regex && o.matchCase == askedO.matchCase;
  }
  void start() {
    if (cancel) *cancel = true;
    cancel = std::make_shared<std::atomic<bool>>(false);
    asked = text, askedO = o, serial++;
    if (text.empty()) return hits.clear(), rows.clear(), running = false, void();
    running = true;
    slowWork.post("ara", [this, d = doc, q = text, op = o, c = cancel, n = serial] {
      const auto t0 = std::chrono::steady_clock::now();
      auto r = std::make_shared<std::vector<SearchHit>>(d->s->search(q, op, c.get()));
      const double dt = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
      later([this, r, n, dt, d] {
        if (n != serial || d != doc) return;
        hits = std::move(*r), took = dt, running = false;
        rows.resize(hits.size()), std::iota(rows.begin(), rows.end(), 0);
        g.reset(), g.sortChanged = false;
      });
    });
  }
};
SearchPage g_find;

ImU32 hitColor(SearchHit::Kind k) {
  switch (k) {
    case SearchHit::Function: return C.func;
    case SearchHit::String: return C.string;
    case SearchHit::Import: case SearchHit::Export: return C.import;
    case SearchHit::Class: return C.type;
    case SearchHit::Comment: return C.good;
    case SearchHit::Insn: return C.mnem;
    case SearchHit::Number: case SearchHit::Bytes: return C.number;
    default: return C.text;
  }
}
}  // namespace

void searchFor(const std::string& what) {
  g_find.text = what, g_find.typed = 0, g_find.o.regex = false, g_find.o.bytes = true;
  go(Page::Search);
}

void drawSearch() {
  SearchPage& P = g_find;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(14)});
  ImGui::BeginChild("arama", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const float w = std::min(px(760), ImGui::GetContentRegionAvail().x);
  static u64 seen = ~0ull;
  const bool focus = seen != jump;
  seen = jump;
  const std::string before = P.text;
  if (search("##ne", "Ad, metin, sayı (0x1F4), baytlar (48 8B ?? 05), komutlar (xor *, *; ret) ya da C kodu", P.text, w, focus)) P.typed = ImGui::GetTime();
  const bool enter = ImGui::IsItemDeactivated() && ImGui::IsKeyPressed(ImGuiKey_Enter, false);
  gap(2);
  toggle("Adlar", P.o.names), ImGui::SameLine(0, px(18));
  toggle("Metinler", P.o.strings), ImGui::SameLine(0, px(18));
  toggle("Yorumlar", P.o.comments), ImGui::SameLine(0, px(18));
  toggle("Sayılar", P.o.numbers), ImGui::SameLine(0, px(18));
  toggle("Baytlar", P.o.bytes), ImGui::SameLine(0, px(18));
  toggle("C kodunun içi", P.o.code, "Bütün fonksiyonlar C'ye çevrilip içinde aranır; büyük dosyalarda sürer"), ImGui::SameLine(0, px(34));
  toggle("Düzenli ifade", P.o.regex), ImGui::SameLine(0, px(18));
  toggle("Büyük/küçük harf", P.o.matchCase);
  // C kodunda arama uzun sürer: yazmayı bitirmesi beklenir
  const double wait = P.o.code ? 0.9 : 0.2;
  if (!P.same()) {
    if (enter || ImGui::GetTime() - P.typed > wait) P.start();
    else plat::every((int)(wait * 1000));
  }
  gap(2);
  if (P.running) {
    const ImVec2 p = ImGui::GetCursorScreenPos();
    spinner(ImGui::GetWindowDrawList(), {p.x + px(8), p.y + px(10)}, px(6), C.dim);
    ImGui::SetCursorScreenPos({p.x + px(24), p.y});
    dimText("Aranıyor");
  } else if (!P.text.empty() && !P.same()) {
    dimText("Aranıyor");
  } else if (!P.asked.empty()) {
    dimText(P.hits.empty() ? "Eşleşen bir şey yok" : std::format("{} sonuç{}, {:.2f} sn", P.hits.size(), P.hits.size() >= P.o.max ? " (ilk bu kadarı gösteriliyor)" : "", hidden ? 0.0 : P.took).c_str());
  } else {
    dimText("Yazmaya başla.");
  }
  gap(2);
  if (!P.hits.empty()) {
    const auto e = P.g.draw("sonuclar", ImGui::GetContentRegionAvail(), {{"Tür", 110}, {"Adres", 120}, {"Fonksiyon", -2}, {"Eşleşen", -5}}, P.rows.size(), [&](size_t i, int c) -> Cell {
      const SearchHit& h = P.hits[(size_t)P.rows[i]];
      if (c == 0) return {searchKindName(h.kind), C.dim};
      if (c == 1) return {h.va ? hex(h.va) : "", C.dim, true};
      if (c == 2) return {h.func && doc->p().functionIndex(h.func) >= 0 ? funcTitle((u32)doc->p().functionIndex(h.func)) : "", C.func, true};
      return {h.text.substr(0, 500), hitColor(h.kind), true};
    });
    order(P.g, P.rows, [&](int i) {
      const SearchHit& h = P.hits[(size_t)i];
      return std::tuple(P.g.sort == 0 ? (int)h.kind : 0, P.g.sort == 2 ? h.func : 0, P.g.sort == 3 ? lower(h.text) : std::string(), P.g.sort ? h.va : 0, i);
    });
    if (e.doubled >= 0) {
      const SearchHit& h = P.hits[(size_t)P.rows[(size_t)e.doubled]];
      if (h.kind == SearchHit::Import) askXrefs(h.va);
      else if (h.va) go(h.va, h.kind == SearchHit::Function || h.kind == SearchHit::Code ? Page::Code : h.kind == SearchHit::Bytes ? Page::Hex : Page::Asm);
    }
  }
  ImGui::EndChild();
}

namespace {
const bool g_reg = [] {
  onDocChange([](bool) {
    for (Grid* g : {&g_trick, &g_hid, &g_hash, &g_crypto, &g_ind}) *g = {};
    g_trickRows.clear(), g_tricks.clear(), g_trickVersion = ~0ull, g_hidRows.clear(), g_cryptoRows.clear(), g_indRows.clear();
    g_indFilter.clear(), g_indUsed = "\x01", g_tab = 0;
    g_str = {}, g_api = {}, g_cls = {};
    if (g_find.cancel) *g_find.cancel = true;
    const u64 n = g_find.serial + 1;
    g_find = {}, g_find.serial = n;
  });
  return true;
}();
}  // namespace

}  // namespace app
