// Neşter arayüzü - biçimli uzun yazı. Yapay zekâların kullandığı kadar Markdown: başlık, kalın, `kod`, liste, tablo, kod bölümü
#include "rich.h"

#include <cmath>

#include "platform.h"

using namespace ui;

namespace app {
namespace {

constexpr float kText = 15.5f, kMono = 14;

void open(u64 va) {
  for (auto& m : doc->img().imports)
    if (m.iat == va) return askXrefs(va);
  const bool code = doc->img().isCode(va) && doc->p().functionContaining(va) >= 0;
  go(va, code ? Page::Code : doc->img().isCode(va) ? Page::Asm : Page::Hex);
}

}  // namespace

Face Rich::faceOf(Style s) { return s == Code ? Face::Mono : s == Strong || s == Head ? Face::Bold : Face::Text; }
float Rich::sizeOf(Style s) { return s == Code ? kMono : s == Head ? 17.0f : kText; }

void Rich::set(const std::string& t, bool plain) {
  if (ready_ && t == text_ && plain == plain_) return;
  text_ = t, plain_ = plain, ready_ = false;
}

float Rich::height(float w) {
  if (!ready_ || w != w_ || z_ != scale || doc_ != doc.get()) build(w), ready_ = true, w_ = w, z_ = scale, doc_ = doc.get();
  return h_;
}

// Yazıda geçen adres ya da ad açık dosyada var mı. code: kod gibi yazılmış, her ad aranır; değilse yalnız adres ya da
// alt çizgili ad: "open", "read" gibi sözcükler bağlantı olmasın
u64 placeOf(std::string_view s, bool code) {
  static std::unordered_map<std::string, u64> names, other;  // fonksiyonlar ve API'ler; tek tek sorulanlar
  static const void *of = nullptr, *notes = nullptr;
  if (!doc) return 0;
  if (const void* n = doc->s->overrides().get(); of != doc.get() || notes != n) {
    names.clear(), other.clear(), of = doc.get(), notes = n;
    for (auto& m : doc->img().imports) names.try_emplace(m.name, m.iat);
    for (u32 f = 0; f < doc->p().funcs.size(); f++) names[funcTitle(f)] = doc->fn(f).va;
  }
  auto edge = [](char c) { return strchr("()[]{}<>,.;:'\"`*!?=", c) != nullptr; };
  while (!s.empty() && edge(s.back())) s.remove_suffix(1);
  while (!s.empty() && edge(s.front())) s.remove_prefix(1);
  if (s.size() < 3 || s.size() > 160) return 0;
  if (const size_t plus = s.find("+0x"); plus != s.npos && plus) {
    const u64 va = placeOf(s.substr(0, plus), true), to = va + strtoull(std::string(s.substr(plus + 3)).c_str(), nullptr, 16);
    return va && doc->img().contains(to) ? to : 0;
  }
  std::string_view h = s;
  if (h.starts_with("0x") || h.starts_with("0X")) h.remove_prefix(2);
  const bool number = h.size() >= 5 && h.size() <= 16 && std::all_of(h.begin(), h.end(), [](char c) { return isxdigit((u8)c); }) && std::any_of(h.begin(), h.end(), [](char c) { return isdigit((u8)c); });
  if (!number && !code && s.find('_') == s.npos && s.find("::") == s.npos) return 0;
  if (!number && !isalpha((u8)s[0]) && s[0] != '_' && s[0] != '?' && s[0] != '~') return 0;
  const std::string key(number ? h : s);
  if (number) {
    const u64 va = strtoull(key.c_str(), nullptr, 16);
    return doc->img().contains(va) ? va : 0;
  }
  if (auto it = names.find(key); it != names.end()) return it->second;
  auto [it, fresh] = other.try_emplace(key, 0);
  if (u64 va = 0; fresh && doc->p().find(key, va) && doc->img().contains(va)) it->second = va;
  return it->second;
}

void Rich::build(float w) {
  pieces_.clear(), boxes_.clear();
  const std::string_view T = text_;
  float y = 0;
  struct Word {
    u32 at, len;
    Style style;
    bool space;  // önünde boşluk var
  };
  // Bir satırı kelimelere böler: **kalın**, `kod`, [yazı](adres)
  auto words = [&](size_t a, size_t b, Style base) {
    std::vector<Word> v;
    const Style usual = base;
    Style now = base;
    bool space = false;
    size_t from = a;
    auto flush = [&](size_t to) {
      if (to > from) v.push_back({(u32)from, (u32)(to - from), now, space}), space = false;
    };
    for (size_t i = a; i < b;) {
      const char c = T[i];
      if (now == Code) {
        if (c == '`') {
          flush(i), now = base, from = ++i;
        } else if (c == ' ') {
          flush(i), space = true, from = ++i;
        } else {
          i++;
        }
        continue;
      }
      if (c == ' ' || c == '\t') {
        flush(i), space = true, from = ++i;
      } else if (c == '`' && T.substr(i + 1, b - i - 1).find('`') != T.npos) {
        flush(i), now = Code, from = ++i;
      } else if (c == '*' && i + 1 < b && T[i + 1] == '*') {
        flush(i), now = base = usual != Normal ? usual : base == Strong ? Normal : Strong, i += 2, from = i;
      } else if (c == '[' && T.substr(i, b - i).find("](") != T.npos) {
        const size_t mid = i + T.substr(i, b - i).find("]("), end = T.find(')', mid);
        if (end == T.npos || end >= b || T.substr(i, mid - i).find(' ') != T.npos) { i++; continue; }
        flush(i), from = i + 1, flush(mid), from = i = end + 1;
      } else {
        i++;
      }
    }
    flush(b);
    return v;
  };
  auto widthOf = [&](const Word& q) { return ui::width(T.substr(q.at, q.len), faceOf(q.style), sizeOf(q.style)); };
  // Kelimeleri [x0, w) arasına dizer
  auto flow = [&](const std::vector<Word>& v, float x0, float x, Style base) {
    const float gapW = ui::width(" ", faceOf(base), sizeOf(base)), line = px(sizeOf(base) + 6.5f);
    for (size_t i = 0, j; i < v.size(); i = j) {
      float all = 0;  // aralarında boşluk olmayanlar birlikte taşınır
      std::vector<float> ws;
      for (j = i; j < v.size() && (j == i || !v[j].space); j++) ws.push_back(widthOf(v[j])), all += ws.back();
      if (v[i].space && x > x0) x += gapW;
      if (x + all > w && x > x0) x = x0, y += line;
      for (size_t k = i; k < j; k++) {
        const Word& q = v[k];
        const u64 va = placeOf(T.substr(q.at, q.len), q.style == Code);
        u32 at = q.at, len = q.len;
        float ww = ws[k - i];
        while (x + ww > w && len > 1) {  // tek başına sığmayan uzun yazı harf harf bölünür
          u32 n = (u32)fitting(T.substr(at, len), w - x, faceOf(q.style), sizeOf(q.style));
          if (x > x0 && !n) { x = x0, y += line; continue; }
          if (!n) n = (u32)std::max<size_t>(1, utf8Length(T, at));
          if (n >= len) break;
          pieces_.push_back({x, y, at, n, q.style, va});
          at += n, len -= n, x = x0, y += line;
          ww = ui::width(T.substr(at, len), faceOf(q.style), sizeOf(q.style));
        }
        pieces_.push_back({x, y, at, len, q.style, va});
        x += ww;
      }
    }
    y += line;
  };
  // Sabit genişlikli bölüm: sütunlar korunur, uzun satır hücreye göre kırılır
  auto mono = [&](size_t a, size_t b, float x0, bool links) {
    const float cell = ui::width("0", Face::Mono, kMono), line = px(kMono + 5);
    const int most = std::max(8, (int)((w - x0 * 2) / cell));
    for (size_t i = a, e; i <= b; i = e + 1) {
      e = std::min(T.find('\n', i), b);
      size_t end = e;
      if (end > i && T[end - 1] == '\r') end--;
      std::string_view row = T.substr(i, end - i);
      size_t at = i;
      do {
        const size_t n = std::max<size_t>(row.empty() ? 0 : 1, byteAt(row, most));
        // Bağlantılar ayrı parça olur
        size_t p = 0;
        float x = x0;
        auto put = [&](size_t f, size_t t, u64 va) {
          if (t <= f) return;
          pieces_.push_back({x, y, (u32)(at + f), (u32)(t - f), Code, va});
          x += cell * (float)cells(row.substr(f, t - f));
        };
        for (size_t k = 0; links && k < n;) {
          if (!isalnum((u8)row[k]) && row[k] != '_') { k++; continue; }
          size_t t = k;
          while (t < n && (isalnum((u8)row[t]) || row[t] == '_' || (row[t] == ':' && t + 2 < n && row[t + 1] == ':') || (row[t] == ':' && t && row[t - 1] == ':'))) t++;
          const bool offset = row.substr(t, 3) == "+0x";
          if (offset)
            for (t += 3; t < n && isxdigit((u8)row[t]);) t++;
          if (offset || t - k >= 5)
            if (const u64 va = placeOf(row.substr(k, t - k), offset)) put(p, k, 0), put(k, t, va), p = t;
          k = t;
        }
        put(p, n, 0);
        row.remove_prefix(n), at += n, y += line;
      } while (!row.empty());
      if (e >= b) break;
    }
  };
  if (plain_) {
    size_t b = T.size();
    while (b && isspace((u8)T[b - 1])) b--;
    mono(0, b, 0, true);
    h_ = y;
    return;
  }
  bool gapBefore = false;
  for (size_t i = 0, e; i < T.size(); i = e + 1) {
    e = std::min(T.find('\n', i), T.size());
    size_t a = i, b = e;
    while (b > a && isspace((u8)T[b - 1])) b--;
    while (a < b && (T[a] == ' ' || T[a] == '\t')) a++;
    const std::string_view L = T.substr(a, b - a);
    if (L.empty()) {
      gapBefore = true;
      continue;
    }
    if (gapBefore && y > 0) y += px(8);
    gapBefore = false;
    if (L.starts_with("```")) {
      size_t end = T.find("\n```", i);
      const size_t from = std::min(e + 1, T.size());
      if (end == T.npos) end = T.size();
      const float top = y += px(4);
      y += px(8);
      if (end > from) mono(from, end, px(12), true);
      y += px(8);
      boxes_.push_back({top, y - top, false});
      y += px(6);
      e = end < T.size() ? std::min(T.find('\n', end + 1), T.size()) : T.size();
      continue;
    }
    if (L[0] == '#') {
      size_t k = a;
      while (k < b && T[k] == '#') k++;
      while (k < b && T[k] == ' ') k++;
      if (y > 0) y += px(4);
      flow(words(k, b, Head), 0, 0, Head);
      y += px(2);
      continue;
    }
    if (L[0] == '|' && std::count(L.begin(), L.end(), '|') > 1) {  // tablo: sütunlar en uzun hücreye göre, sığmazsa orantılı daralır
      std::vector<std::vector<std::pair<size_t, size_t>>> rows;
      size_t p = i, q = 0;
      for (; p < T.size(); p = q + 1) {
        q = std::min(T.find('\n', p), T.size());
        size_t s = p, t = q;
        while (t > s && isspace((u8)T[t - 1])) t--;
        while (s < t && T[s] == ' ') s++;
        if (s >= t || T[s] != '|') break;
        e = q;
        if (T.substr(s, t - s).find_first_not_of("|-: ") == T.npos) continue;
        auto& r = rows.emplace_back();
        for (size_t c = s + 1; c < t;) {
          size_t d = std::min(T.find('|', c), t), f = c, g = d;
          while (f < g && T[f] == ' ') f++;
          while (g > f && T[g - 1] == ' ') g--;
          r.push_back({f, g}), c = d + 1;
        }
      }
      std::vector<float> col;
      for (auto& r : rows)
        for (size_t c = 0; c < r.size(); c++) {
          if (col.size() <= c) col.push_back(0);
          float all = 0;
          for (auto& x : words(r[c].first, r[c].second, Normal)) all += widthOf(x) + (x.space ? px(4) : 0);
          col[c] = std::max(col[c], all + px(18));
        }
      float sum = 0;
      for (float c : col) sum += c;
      if (sum > w)
        for (float& c : col) c *= w / sum;
      for (size_t r = 0; r < rows.size(); r++) {
        const float top = y;
        float x = 0, low = y;
        const float keep = w;
        for (size_t c = 0; c < rows[r].size() && c < col.size(); c++) {
          y = top + px(3), w = x + col[c] - px(10);
          flow(words(rows[r][c].first, rows[r][c].second, r ? Normal : Strong), x, x, Normal);
          low = std::max(low, y), x += col[c];
        }
        w = keep, y = low + px(3);
        boxes_.push_back({y, 0, true});
      }
      y += px(4);
      continue;
    }
    float x0 = 0;
    size_t text = a;
    if (L.size() > 1 && (L[0] == '-' || L[0] == '*' || L[0] == '+') && L[1] == ' ') text = a + 2;
    else if (size_t k = L.find_first_not_of("0123456789"); k && k != L.npos && k < 4 && L[k] == '.' && k + 1 < L.size() && L[k + 1] == ' ') text = a + k + 2;
    if (text != a) {
      const float in = px(8) * (float)std::min<size_t>((a - i) / 2, 4);
      const bool dot = !isdigit((u8)T[a]);
      if (dot) pieces_.push_back({in + px(4), y, (u32)a, 0, Dim, 0});
      else pieces_.push_back({in, y, (u32)a, (u32)(text - a - 1), Dim, 0});
      x0 = in + (dot ? px(18) : px(8) + ui::width(T.substr(a, text - a - 1), Face::Text, kText));
    }
    flow(words(text, b, Normal), x0, x0, Normal);
  }
  h_ = y;
}

void Rich::draw(ImVec2 at) {
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float top = d->GetClipRectMin().y - px(30), low = d->GetClipRectMax().y;
  const bool over = ImGui::IsWindowHovered(ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
  for (auto& b : boxes_) {
    const float y = at.y + b.y;
    if (y > low || y + b.h < top) continue;
    if (b.line) d->AddRectFilled({at.x, y}, {at.x + w_, y + std::max(1.0f, px(1))}, C.border);
    else d->AddRectFilled({at.x, y}, {at.x + w_, y + b.h}, C.key, px(8));
  }
  for (auto& p : pieces_) {
    const ImVec2 q{at.x + p.x, at.y + p.y};
    if (q.y > low || q.y < top) continue;
    if (!p.len) {  // liste imi
      d->AddCircleFilled({q.x + px(2), q.y + px(11)}, px(2.4f), C.dim);
      continue;
    }
    const std::string_view s = std::string_view(text_).substr(p.at, p.len);
    const Face f = faceOf(p.style);
    const float z = sizeOf(p.style), dy = p.style == Code && !plain_ ? px(1) : 0;
    ImU32 c = p.va ? C.accent : p.style == Code ? (plain_ ? C.text : mix(C.text, C.func, 0.35f)) : p.style == Dim ? C.dim : C.text;
    if (p.va) {
      const float w = ui::width(s, f, z), h = lineOf(f, z) + px(2);
      if (over && ImGui::IsMouseHoveringRect(q, {q.x + w, q.y + h + px(2)})) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        c = C.text;
        d->AddRectFilled({q.x, q.y + h + dy}, {q.x + w, q.y + h + dy + std::max(1.0f, px(1))}, c);
        if (ImGui::IsMouseClicked(0)) later([va = p.va] { if (doc && doc->img().contains(va)) open(va); });
      }
    }
    ui::text(d, {q.x, q.y + dy}, c, s, f, z);
  }
  ImGui::SetCursorScreenPos(at);
  ImGui::Dummy({w_, std::max(1.0f, h_)});
}

}  // namespace app
