// Neşter arayüzü - ham bayt görünümü
#include <algorithm>
#include <cmath>
#include <ctime>

#include "app.h"
#include "platform.h"

using namespace ui;

namespace app {

namespace {

struct HexPane {
  double top = 0, goal = -1;
  u64 seen = ~0ull;
  u64 anchor = 0;         // seçimin öteki ucu
  bool drag = false, ascii = false;
  int cols = 16;
  std::vector<std::pair<u64, u64>> parts;  // başlık ve bölümler: adres, boy
  std::vector<u64> before;                 // bölümden önceki satır sayısı
  u64 total = 0;

  void reset() { parts.clear(), top = 0, goal = -1, seen = ~0ull, anchor = 0; }
  void build() {
    const Image& I = doc->img();
    parts.clear(), before.clear(), total = 0;
    parts.push_back({I.base, std::max<u64>(1, std::min<u64>(I.sizeOfHeaders, I.mem.size()))});
    for (auto& s : I.sections)
      if (const u64 a = I.base + s.rva; a < I.end() && s.vsize) parts.push_back({a, std::min<u64>(s.vsize, I.end() - a)});
    std::sort(parts.begin(), parts.end());
    for (auto& [a, n] : parts) before.push_back(total), total += (n + (a & 15) + 15) / 16 + 1;  // +1: bölüm başlığı
  }
  // Satır -> bölüm ve satırın ilk adresi (başlık satırında at = 0)
  bool line(u64 l, size_t& part, u64& at) const {
    if (l >= total) return false;
    part = (size_t)(std::upper_bound(before.begin(), before.end(), l) - before.begin()) - 1;
    const u64 k = l - before[part];
    at = k ? (parts[part].first & ~15ull) + (k - 1) * 16 : 0;
    return true;
  }
  u64 lineOf(u64 va) const {
    for (size_t i = parts.size(); i--;)
      if (va >= parts[i].first && va < parts[i].first + parts[i].second) return before[i] + 1 + ((va - (parts[i].first & ~15ull)) >> 4);
    return 0;
  }
  bool inside(u64 va) const {
    for (auto& [a, n] : parts)
      if (va >= a && va < a + n) return true;
    return false;
  }
  std::pair<u64, u64> range() const {
    const u64 a = anchor ? anchor : here.va;
    return {std::min(a, here.va), std::max(a, here.va)};
  }

  void draw(ImVec2 z) {
    if (parts.empty()) build();
    const Image& I = doc->img();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
    ImGui::BeginChild("hex", z, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
    ImGui::PopStyleVar();
    const ImVec2 p = ImGui::GetWindowPos();
    ImDrawList* d = ImGui::GetWindowDrawList();
    ImGuiIO& io = ImGui::GetIO();
    const float cw = cellW(), fh = codeSize * scale, lh = std::floor(fh * 1.36f), sb = px(13);
    const double page = std::max(1.0, (double)(z.y / lh));
    const double maxTop = std::max(0.0, (double)total - page + 2);
    const int digits = (int)std::max<size_t>(8, app::hex(I.end()).size());
    const float x0 = p.x + px(14), xh = x0 + cw * (float)(digits + 3), xa = xh + cw * (16 * 3 + 2);
    if (seen != jump) {
      seen = jump, anchor = 0;
      const double l = (double)lineOf(here.va);
      if (l < top + 1 || l > top + page - 3) goal = std::clamp(std::floor(l - page * 0.35), 0.0, maxTop);
    }
    ImGui::SetCursorScreenPos(p);
    ImGui::InvisibleButton("alan", {std::max(1.0f, z.x - sb), std::max(1.0f, z.y)}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hov = ImGui::IsItemHovered();
    if (hov && io.MouseWheel != 0 && !io.KeyCtrl) goal = std::clamp((goal >= 0 ? goal : top) - (double)io.MouseWheel * 3, 0.0, maxTop);
    if (goal >= 0) {
      const double diff = goal - top;
      if (std::abs(diff) > page * 3) top = goal - (diff > 0 ? 1 : -1) * std::min(page * 0.4, std::abs(diff));
      top += (goal - top) * std::min(1.0, (double)io.DeltaTime * 22);
      if (std::abs(goal - top) < 0.02) top = goal, goal = -1;
      else plat::animate(2);
    }
    top = std::clamp(top, 0.0, maxTop);

    // Fare: hangi bayt
    auto byteAtMouse = [&](u64& va, bool& text) {
      size_t part;
      u64 at;
      const double l = top + (double)((io.MousePos.y - p.y) / lh);
      if (l < 0 || !line((u64)l, part, at) || !at) return false;
      text = io.MousePos.x >= xa - cw;
      int c = text ? (int)std::floor((io.MousePos.x - xa) / cw) : (int)std::floor((io.MousePos.x - xh + cw * 0.5f) / (cw * 3));
      if (!text && io.MousePos.x > xh + cw * 24) c = (int)std::floor((io.MousePos.x - xh - cw * 0.5f) / (cw * 3));
      c = std::clamp(c, 0, 15);
      va = std::clamp(at + (u64)c, parts[part].first, parts[part].first + parts[part].second - 1);
      return true;
    };
    u64 mva = 0;
    bool mtext = false;
    if (hov && ImGui::IsMouseClicked(0) && byteAtMouse(mva, mtext)) {
      ImGui::SetWindowFocus();
      if (io.KeyShift) anchor = anchor ? anchor : here.va, setCursor(mva);
      else setCursor(mva), anchor = mva;
      ascii = mtext, drag = true;
    }
    if (drag) {
      if (!ImGui::IsMouseDown(0)) drag = false;
      else if (byteAtMouse(mva, mtext)) setCursor(mva);
      if (io.MousePos.y < p.y) top = std::max(0.0, top - 0.6), plat::animate(2);
      if (io.MousePos.y > p.y + z.y) top = std::min(maxTop, top + 0.6), plat::animate(2);
    }
    if (hov && ImGui::IsMouseReleased(1) && byteAtMouse(mva, mtext)) {
      const auto [a, b] = range();
      if (mva < a || mva > b) setCursor(mva), anchor = mva;
      ImGui::OpenPopup("hexsag");
    }
    if (ImGui::IsWindowFocused() && !io.WantTextInput && !popupOpen()) {
      auto step = [&](i64 n) {
        const u64 to = here.va + (u64)n;
        if (!inside(to)) return;
        if (io.KeyShift) anchor = anchor ? anchor : here.va;
        else anchor = to;
        setCursor(to);
        const double l = (double)lineOf(to), base = goal >= 0 ? goal : top;
        if (l < base) goal = l;
        else if (l > base + page - 2) goal = std::min(maxTop, l - page + 2);
      };
      if (!io.KeyAlt && !io.KeyCtrl) {
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) step(-1);
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) step(1);
        if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) step(-16);
        if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) step(16);
        if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) step(-16 * (i64)(page - 1));
        if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) step(16 * (i64)(page - 1));
      }
      if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) copy(ascii ? 1 : 0);
    }

    const auto [sa, sz] = range();
    // Referans verilen başlangıçlar hafifçe işaretlenir
    for (u64 l = (u64)top; l < total && (double)l < top + page + 1; l++) {
      size_t part;
      u64 at;
      if (!line(l, part, at)) break;
      const float y = std::floor(p.y + (float)((double)l - top) * lh), ty = std::floor(y + (lh - fh) / 2);
      if (!at) {
        const Section* s = I.sectionAt(parts[part].first);
        d->AddRectFilled({p.x, y + lh / 2}, {p.x + z.x - sb, y + lh / 2 + 1}, C.border);
        const std::string n = part || s ? std::format(" {}  {:X}  {}{}{} ", s ? s->name : "?", parts[part].first, !s || s->read() ? "okunur" : "", s && s->write() ? ", yazılır" : "", s && s->exec() ? ", çalıştırılır" : "") : " Dosya başlığı ";
        d->AddRectFilled({x0 - px(4), y}, {x0 + ui::width(n, Face::Bold, 14) + px(4), y + lh}, C.bg);
        ui::text(d, {x0, y + (lh - ui::lineOf(Face::Bold, 14)) / 2}, C.dim, n, Face::Bold, 14);
        continue;
      }
      ui::text(d, {x0, ty}, here.va >= at && here.va < at + 16 ? C.dim : C.off, std::format("{:0{}X}", at, digits), Face::Mono);
      const u64 lo = parts[part].first, hi = lo + parts[part].second;
      for (int c = 0; c < 16; c++) {
        const u64 va = at + (u64)c;
        if (va < lo || va >= hi) continue;
        const u8 v = *I.at(va);
        const float hx = xh + cw * (float)(c * 3) + (c > 7 ? cw : 0), ax = xa + cw * (float)c;
        if (va >= sa && va <= sz) {
          const bool more = va < sz && c < 15;
          d->AddRectFilled({hx - cw * 0.4f, y}, {hx + cw * (more ? (c == 7 ? 3.7f : 2.7f) : 2.4f), y + lh}, C.pick);
          d->AddRectFilled({ax, y}, {ax + cw, y + lh}, C.pick);
        }
        if (va == here.va) d->AddRect({hx - cw * 0.4f, y}, {hx + cw * 2.4f, y + lh}, C.accent, px(3), std::max(1.0f, px(1)));
        const bool changed = isPatched(va);
        if (changed && !(va >= sa && va <= sz)) d->AddRectFilled({hx - cw * 0.4f, y}, {hx + cw * 2.4f, y + lh}, C.patched);
        const ImU32 col = changed ? C.warn : !v ? alpha(C.off, 0.6f) : v >= 0x20 && v < 0x7F ? C.string : v == 0xFF ? C.number : C.text;
        static const char* const dig = "0123456789ABCDEF";
        const char h2[2] = {dig[v >> 4], dig[v & 15]};
        d->AddText(F.mono, fh, {hx, ty}, col, h2, h2 + 2);
        const char ch = v >= 0x20 && v < 0x7F ? (char)v : '.';
        d->AddText(F.mono, fh, {ax, ty}, v >= 0x20 && v < 0x7F ? C.text : alpha(C.off, 0.6f), &ch, &ch + 1);
      }
      // Satırda başlayan ad
      const float nx = xa + cw * 18;
      if (nx < p.x + z.x - px(80))
        for (u64 va = std::max(at, lo); va < std::min(at + 16, hi); va++) {
          std::string s = doc->p().symbol(va);
          if (s.empty() && doc->p().functionIndex(va) >= 0) s = funcTitle((u32)doc->p().functionIndex(va));
          if (s.empty()) continue;
          textClip(d, {nx, ty}, p.x + z.x - sb - nx - px(8), doc->p().functionIndex(va) >= 0 ? C.func : C.global, s, Face::Mono, codeSize * 0.92f);
          break;
        }
    }
    if (beginMenu("hexsag")) {
      dimText(std::format("{:X}, {} bayt", sa, sz - sa + 1).c_str());
      ImGui::Separator();
      if (ImGui::MenuItem("Kopyala: 48 8B 05", "Ctrl+C")) copy(0);
      if (ImGui::MenuItem("Kopyala: metin")) copy(1);
      if (ImGui::MenuItem("Kopyala: C dizisi")) copy(2);
      if (ImGui::MenuItem("Kopyala: Python bytes")) copy(3);
      ImGui::Separator();
      if (ImGui::MenuItem("Baytları değiştir...", "E")) askBytes(sa, (size_t)(sz - sa + 1));
      if (isPatched(sa, (size_t)(sz - sa + 1)) && ImGui::MenuItem("Özgün hâline döndür")) {
        Patches v = doc->s->patches();
        revertPatch(*doc->s->original, v, sa, (size_t)(sz - sa + 1));
        doc->s->setPatches(std::move(v)), touched();
      }
      ImGui::Separator();
      if (ImGui::MenuItem("Assembly'de göster", "Tab")) go(sa, Page::Asm);
      if (ImGui::MenuItem("Seçimi ham kod olarak aç...", nullptr, false, sz > sa)) askRaw(sa, sz + 1);
      if (ImGui::MenuItem("Kullanıldığı yerler...", "X")) askXrefs(sa);
      if (ImGui::MenuItem("Ad ver...", "N")) askRename(sa);
      endMenu();
    }
    if (scrollBar("kaydir", {p.x + z.x - sb, p.y}, {sb, z.y}, top, (double)total + 2, page)) goal = -1;
    ImGui::EndChild();
  }

  void copy(int how) {
    const auto [a, b] = range();
    const size_t n = (size_t)std::min<u64>(b - a + 1, 1u << 20);
    const u8* q = doc->img().at(a, n);
    if (!q) return;
    std::string s;
    if (how == 1) {
      for (size_t i = 0; i < n; i++) s += q[i] >= 0x20 && q[i] < 0x7F ? (char)q[i] : '.';
    } else if (how == 2) {
      s = std::format("const unsigned char data[{}] = {{", n);
      for (size_t i = 0; i < n; i++) s += (i % 16 ? " " : "\r\n  ") + std::format("0x{:02X},", q[i]);
      s += "\r\n};";
    } else if (how == 3) {
      s = "b\"";
      for (size_t i = 0; i < n; i++) s += std::format("\\x{:02x}", q[i]);
      s += "\"";
    } else {
      for (size_t i = 0; i < n; i++) s += (i ? " " : "") + std::format("{:02X}", q[i]);
    }
    plat::copyText(s);
    toast(std::format("{} bayt kopyalandı", n), Ico::Copy);
  }
};
HexPane g_hex;

// Üstünde durulan baytların bütün yorumları
void inspector(float w, float h) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(14), px(12)});
  ImGui::BeginChild("yorumla", {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const Image& I = doc->img();
  const u64 at = g_hex.range().first;
  title("Baytların anlamı");
  gap(2);
  const float nw = 96;
  field("Adres", app::hex(at), nw, true);
  if (const auto o = I.fileOffset(at)) field("Dosyada", app::hex(*o), nw, true);
  if (const Section* s = I.sectionAt(at)) field("Bölüm", s->name, nw);
  const std::string l = doc->p().label(at);
  if (!l.empty()) field("Ad", l.substr(0, 200), nw, true);
  gap(4), line(), gap(4);
  auto get = [&]<class T>(T& v) { return I.read(at, v); };
  u8 b = 0;
  u16 s = 0;
  u32 n = 0;
  u64 q = 0;
  if (get(b)) field("8 bit", std::format("{}  ({})", b, (int)(i8)b), nw, true);
  if (get(s)) field("16 bit", std::format("{}  ({})", s, (int)(i16)s), nw, true);
  if (get(n)) field("32 bit", std::format("{}  ({})", n, (i32)n), nw, true);
  if (get(q)) field("64 bit", (i64)q < 0 ? std::format("{}  ({})", q, (i64)q) : std::to_string(q), nw, true);
  if (get(n)) {
    float f;
    memcpy(&f, &n, 4);
    if (std::isfinite(f)) field("float", std::format("{:g}", f), nw, true);
  }
  if (get(q)) {
    double f;
    memcpy(&f, &q, 8);
    if (std::isfinite(f)) field("double", std::format("{:g}", f), nw, true);
  }
  // Tarih: Unix saniyesi ya da FILETIME
  auto date = [](i64 t) {
    std::tm m{};
    if (t < 0 || t > 4102444800ll || gmtime_s(&m, &t)) return std::string();
    return std::format("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", m.tm_year + 1900, m.tm_mon + 1, m.tm_mday, m.tm_hour, m.tm_min, m.tm_sec);
  };
  if (get(n) && n > 315532800)
    if (const std::string t = date(n); !t.empty()) field("Unix tarihi", t, nw, true);
  if (get(q) && q > 119600064000000000ull && q < 157766880000000000ull) field("FILETIME", date((i64)(q / 10000000 - 11644473600ull)), nw, true);
  u64 ptr = 0;
  if (I.readPtr(at, ptr) && I.contains(ptr)) {
    gap(4);
    dimText("İşaretçi olarak");
    addrLink(ptr, Page::Hex);
    const std::string t = doc->p().label(ptr);
    if (!t.empty()) ImGui::SameLine(0, px(10)), dimText(t.substr(0, 120).c_str());
  }
  if (const u8* g = I.at(at, 16)) {
    u32 d1;
    u16 d2, d3;
    memcpy(&d1, g, 4), memcpy(&d2, g + 4, 2), memcpy(&d3, g + 6, 2);
    field("GUID", std::format("{{{:08X}-{:04X}-{:04X}-{:02X}{:02X}-{:02X}{:02X}{:02X}{:02X}{:02X}{:02X}}}", d1, d2, d3, g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]), nw, true);
  }
  // Metin olarak
  std::string t;
  for (u64 a = at; t.size() < 200; a++) {
    u8 c = 0;
    if (!I.read(a, c) || !c) break;
    t += (char)c;
  }
  t = cleanUtf8(t);
  if (t.size() > 2) field("Metin", t, nw, true);
  std::wstring ws;
  for (u64 a = at; ws.size() < 200; a += 2) {
    u16 c = 0;
    if (!I.read(a, c) || c < 0x20 || (c > 0x24F && c < 0x370)) break;
    ws += (wchar_t)c;
  }
  if (ws.size() > 2) field("UTF-16", toUtf8(ws), nw, true);
  // Komut olarak
  x86::Insn in;
  if (I.isCode(at) && doc->p().decode(at, in)) field("Komut", x86::format(in, doc->p().formatOptions()), nw, true);
  const auto x = doc->p().xrefsTo(at);
  if (!x.empty()) {
    gap(4), line(), gap(4);
    dimText(std::format("{} yerden kullanılıyor", x.size()).c_str());
    for (size_t i = 0; i < x.size() && i < 12; i++) {
      ImGui::PushID((int)i);
      addrLink(x[i].from, Page::Asm);
      if (const int f = doc->p().functionContaining(x[i].from); f >= 0) ImGui::SameLine(0, px(10)), dimText(funcTitle((u32)f).c_str());
      ImGui::PopID();
    }
  }
  ImGui::EndChild();
}

const bool g_reg = [] {
  onDocChange([](bool same) { same ? g_hex.parts.clear() : g_hex.reset(); });
  return true;
}();

}  // namespace

void drawHex() {
  ImGuiIO& io = ImGui::GetIO();
  if (!popupOpen() && !io.WantTextInput && !io.KeyCtrl && !io.KeyAlt) {
    if (ImGui::IsKeyPressed(ImGuiKey_Tab, false)) return go(here.va, Page::Asm);
    if (ImGui::IsKeyPressed(ImGuiKey_X, false)) askXrefs(here.va);
    if (ImGui::IsKeyPressed(ImGuiKey_N, false)) askRename(here.va);
    if (ImGui::IsKeyPressed(ImGuiKey_E, false)) askBytes(g_hex.range().first, (size_t)(g_hex.range().second - g_hex.range().first + 1));
  }
  const ImVec2 z = ImGui::GetContentRegionAvail(), p = ImGui::GetCursorScreenPos();
  const float iw = std::min(px(cfg.infoW), z.x * 0.4f), sw = px(7);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  g_hex.draw({z.x - iw - sw, z.y});
  ImGui::SetCursorScreenPos({p.x + z.x - iw - sw, p.y});
  splitter("r", cfg.infoW, 220, 700, -1);
  ImGui::PopStyleVar();
  ImGui::SetCursorScreenPos({p.x + z.x - iw, p.y});
  inspector(iw, z.y);
}

}  // namespace app
