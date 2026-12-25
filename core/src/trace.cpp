// İz, yazılmış C kodunun üzerinden sürülür: her satırın yazdığı ve okuduğu yerler (değişken, alan, genel veri) çıkarılır;
// bir yazmanın bir okumaya ulaşıp ulaşmadığına bloklara ve döngülere bakılarak karar verilir.
#include "nester/trace.h"

namespace nester {
namespace {

struct Line {
  std::set<std::string> defs, uses;
  int indent = 0;
  int parent = -1;  // içinde bulunduğu bloğu açan satır
  bool loop = false;
  size_t end = 0;   // açtığı bloğun son satırı
};

// "v3", "a1->field_8", "g_140001000", "buf[]": aynı yeri gösteren yazımlar aynı ada iner
struct Reader {
  const Decompiled& d;
  std::unordered_set<int> objects;  // dizi ve yapılar: adı verilince içi de değişebilir

  explicit Reader(const Decompiled& x) : d(x) {
    for (auto& v : d.vars)
      if (v.id < -1 && (v.type.find('[') != v.type.npos || (v.type.find('*') == v.type.npos && !v.type.empty() && isupper((u8)v.type[0])))) objects.insert(v.id);
  }
  // t. parçadan başlayan yer: değişken + ardındaki alanlar. e: yerin bittiği metin konumu
  std::string place(const CodeLine& l, size_t t, size_t& e) const {
    const CodeToken& k = l.tokens[t];
    std::string s = k.kind == Tok::Global ? std::format("g{:X}", k.ref) : std::format("v{}", k.var);
    e = k.pos + k.len;
    for (;;) {
      if (e < l.text.size() && l.text[e] == '[') {
        int n = 0;
        size_t q = e;
        for (; q < l.text.size(); q++)
          if ((n += l.text[q] == '[' ? 1 : l.text[q] == ']' ? -1 : 0) == 0) break;
        if (q >= l.text.size()) break;
        s += "[]", e = q + 1;
        continue;
      }
      const size_t w = l.text.compare(e, 2, "->") == 0 ? 2 : e < l.text.size() && l.text[e] == '.' ? 1 : 0;
      if (!w) break;
      size_t q = e + w;
      while (q < l.text.size() && (isalnum((u8)l.text[q]) || l.text[q] == '_')) q++;
      if (q == e + w) break;
      s += "." + l.text.substr(e + w, q - e - w), e = q;
    }
    return s;
  }
  static std::string baseOf(const std::string& s) { return s.substr(0, s.find_first_of(".[")); }

  // [a, b) arasındaki tek ifade ya da atama
  void piece(const CodeLine& l, size_t a, size_t b, Line& r) const {
    // Parantez dışındaki atama işareti
    size_t eq = b;
    int n = 0;
    for (size_t i = a; i < b && eq == b; i++) {
      const char c = l.text[i];
      if (c == '"' || c == '\'') {
        for (i++; i < b && l.text[i] != c; i++) i += l.text[i] == '\\';
        continue;
      }
      n += c == '(' || c == '[' ? 1 : c == ')' || c == ']' ? -1 : 0;
      if (n || c != '=' || i + 1 >= b || l.text[i + 1] == '=' || (i && strchr("=!<>", l.text[i - 1]) && !(i > 1 && (l.text.compare(i - 2, 2, "<<") == 0 || l.text.compare(i - 2, 2, ">>") == 0)))) continue;
      eq = i;
    }
    const bool compound = eq < b && eq && strchr("+-*/%&|^<>", l.text[eq - 1]);
    bool first = true;
    for (size_t t = 0; t < l.tokens.size(); t++) {
      const CodeToken& k = l.tokens[t];
      if (k.pos < a || k.pos >= b || (k.kind != Tok::Var && k.kind != Tok::Global)) continue;
      size_t e = 0;
      const std::string s = place(l, t, e);
      const std::string before = l.text.substr(a, k.pos - a);
      const bool star = before.find('*') != before.npos && k.pos < eq && before.find_first_not_of(" *(") == before.npos;
      const bool step = l.text.compare(e, 2, "++") == 0 || l.text.compare(e, 2, "--") == 0;
      if (eq < b && k.pos < eq && first) {  // yazılan yer
        r.defs.insert(star ? s + "[]" : s);
        if (s != baseOf(s) || star) r.uses.insert(baseOf(s));
        if (compound) r.uses.insert(star ? s + "[]" : s);
        first = false;
        continue;
      }
      first = false;
      r.uses.insert(s);
      if (s != baseOf(s)) r.uses.insert(baseOf(s));
      const bool address = k.pos && l.text[k.pos - 1] == '&' && !(k.pos > 1 && (l.text[k.pos - 2] == ' ' && k.pos > 2 && (isalnum((u8)l.text[k.pos - 3]) || l.text[k.pos - 3] == ')')));
      if (step || address || (k.kind == Tok::Var && objects.count(k.var) && s == baseOf(s))) r.defs.insert(s);
    }
  }
  std::vector<Line> read() const {
    std::vector<Line> r(d.lines.size());
    std::vector<size_t> open;
    for (size_t i = 0; i < d.lines.size(); i++) {
      const std::string& s = d.lines[i].text;
      const size_t k = s.find_first_not_of(' ');
      r[i].indent = k == s.npos ? 0 : (int)k;
      if (k == s.npos) continue;
      if (s[k] == '}' && !open.empty()) r[open.back()].end = i, open.pop_back();
      r[i].parent = open.empty() ? -1 : (int)open.back();
      r[i].end = i;
      r[i].loop = s.compare(k, 4, "for ") == 0 || s.compare(k, 6, "while ") == 0 || s.compare(k, 3, "do ") == 0;
      const size_t p = s.find("for (", k);
      if (p == k) {  // for (başlangıç; koşul; adım) gövde
        size_t from = k + 5;
        int n = 1;
        for (size_t q = from; q < s.size(); q++) {
          n += s[q] == '(' ? 1 : s[q] == ')' ? -1 : 0;
          if ((s[q] == ';' && n == 1) || !n) piece(d.lines[i], from, q, r[i]), from = q + 1;
          if (!n) break;
        }
        if (from < s.size()) piece(d.lines[i], from, s.size(), r[i]);
      } else {
        // if (koşul) atama;
        size_t from = k;
        if (s.compare(k, 4, "if (") == 0 || s.compare(k, 7, "while (") == 0) {
          int n = 0;
          size_t q = s.find('(', k);
          for (; q < s.size(); q++)
            if ((n += s[q] == '(' ? 1 : s[q] == ')' ? -1 : 0) == 0) break;
          piece(d.lines[i], k, std::min(q + 1, s.size()), r[i]), from = std::min(q + 1, s.size());
        }
        if (from < s.size()) piece(d.lines[i], from, s.size(), r[i]);
      }
      if (s.back() == '{') open.push_back(i);
    }
    return r;
  }
};

bool inside(const std::vector<Line>& L, size_t block, size_t line) { return block < line && line <= L[block].end; }
// j satırının bloğu i satırını da kapsıyor mu: j çalıştıysa ve sıra i'ye geldiyse j kesinlikle çalışmıştır
bool dominates(const std::vector<Line>& L, size_t j, size_t i) { return j < i && (L[j].parent < 0 || inside(L, (size_t)L[j].parent, i)); }

bool same(const std::string& def, const std::string& use) {  // yazılan yer okunanı etkiler mi
  return def == use || use.starts_with(def + ".") || use.starts_with(def + "[") || def.starts_with(use + ".") || def.starts_with(use + "[");
}

}  // namespace

std::vector<int> traceVariable(const Decompiled& d, int var, size_t line, bool forward) {
  std::vector<int> r(d.lines.size(), -1);
  if (line >= d.lines.size()) return r;
  const std::vector<Line> L = Reader(d).read();
  auto any = [](const std::set<std::string>& s, const std::string& p, bool defs) {
    return std::any_of(s.begin(), s.end(), [&](const std::string& x) { return defs ? same(x, p) : same(p, x); });
  };
  struct Work {
    std::string place;
    size_t line;
    int depth;
  };
  std::vector<Work> w{{std::format("v{}", var), line, 0}};
  std::set<std::pair<std::string, size_t>> seen;
  r[line] = 0;
  for (size_t at = 0; at < w.size() && at < 20000; at++) {
    const Work k = w[at];
    if (!seen.insert({k.place, k.line}).second) continue;
    auto hit = [&](size_t j) {
      if (r[j] < 0) r[j] = k.depth + 1;
      for (const std::string& s : forward ? L[j].defs : L[j].uses) w.push_back({s, j, k.depth + 1});
    };
    if (!forward) {
      if (at == 0 && any(L[line].defs, k.place, true))  // imlecin satırı değişkeni yazıyorsa oradan sürülür
        for (const std::string& s : L[line].uses) w.push_back({s, line, 0});
      size_t j = k.line;
      while (j-- > 0)
        if (any(L[j].defs, k.place, true)) {
          hit(j);
          if (L[j].defs.count(k.place) && dominates(L, j, k.line)) break;  // öncekileri ezer
        }
      // Döngünün sonraki satırlarında yazılan değer, dönünce yine buraya gelir
      for (int b = L[k.line].parent; b >= 0; b = L[(size_t)b].parent)
        if (L[(size_t)b].loop) {
          for (size_t q = k.line; q <= L[(size_t)b].end && q < L.size(); q++)
            if (any(L[q].defs, k.place, true)) hit(q);
          if (any(L[(size_t)b].defs, k.place, true)) hit((size_t)b);
        }
    } else {
      if (at == 0 && !any(L[line].defs, k.place, true))
        for (const std::string& s : L[line].defs) w.push_back({s, line, 0});
      bool dead = false;
      for (size_t j = k.line + 1; j < L.size() && !dead; j++) {
        if (any(L[j].uses, k.place, false)) hit(j);
        if (L[j].defs.count(k.place) && !L[j].uses.count(k.place)) {  // üzerine yazıldı: aynı bloktaysa burada biter
          dead = L[j].parent == L[k.line].parent;
        }
      }
      for (int b = L[k.line].parent; b >= 0 && !dead; b = L[(size_t)b].parent)
        if (L[(size_t)b].loop)
          for (size_t q = (size_t)b; q < k.line; q++)
            if (any(L[q].uses, k.place, false)) hit(q);
    }
  }
  return r;
}

}  // namespace nester
