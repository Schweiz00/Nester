// İkinci motorun C çıktısını Neşter'in yazım düzenine getirir. Yalnız metin ve parçalar değişir, anlam değişmez:
// gereksiz parantezler, x = x + 1, güvenlik çerezi, __fastfail, kullanılmayan bildirimler, döngü sayaçlarının adları.
#include "polish.h"

namespace nester::motor {
namespace {

struct Edit {
  size_t pos, len;
  std::string text;
};
// Değişiklikleri uygular, parçaların yerlerini kaydırır; silinen yerdeki parçalar düşer
void apply(CodeLine& l, std::vector<Edit>& e) {
  if (e.empty()) return;
  std::stable_sort(e.begin(), e.end(), [](const Edit& a, const Edit& b) { return a.pos < b.pos; });
  std::string s;
  std::vector<CodeToken> tk;
  size_t at = 0, k = 0;
  auto keep = [&](size_t to) {
    for (; k < l.tokens.size() && l.tokens[k].pos + l.tokens[k].len <= to; k++) {
      if (l.tokens[k].pos < at) continue;
      CodeToken t = l.tokens[k];
      t.pos = (u32)(t.pos - at + s.size());
      tk.push_back(t);
    }
    s.append(l.text, at, to - at);
  };
  for (auto& x : e) {
    if (x.pos < at) continue;
    keep(x.pos);
    s += x.text;
    at = x.pos + x.len;
  }
  keep(l.text.size());
  l.text = std::move(s), l.tokens = std::move(tk);
  e.clear();
}
// Bir parçanın metnini değiştirir
void rename(CodeLine& l, size_t i, const std::string& s) {
  CodeToken& t = l.tokens[i];
  l.text.replace(t.pos, t.len, s);
  const int d = (int)s.size() - (int)t.len;
  t.len = (u32)s.size();
  for (size_t k = i + 1; k < l.tokens.size(); k++) l.tokens[k].pos = (u32)((int)l.tokens[k].pos + d);
}
std::string_view textOf(const CodeLine& l, const CodeToken& t) { return std::string_view(l.text).substr(t.pos, t.len); }
bool ident(char c) { return isalnum((u8)c) || c == '_' || (u8)c >= 0x80; }

// ---------------------------------------------------------------- sözcükler

struct Lex {
  enum K : u8 { Id, Num, Str, Op, Open, Close } k = Id;
  u32 pos = 0, len = 0;
  bool type = false;   // tip adı
  int pair = -1;       // parantezin eşi
  bool cast = false;   // tip dönüşümü parantezi
  bool unary = false;  // tek işlenenli işlem
};
std::vector<Lex> lex(const CodeLine& l) {
  std::vector<Lex> r;
  const std::string& s = l.text;
  auto kindAt = [&](size_t p) {
    for (auto& t : l.tokens)
      if (p >= t.pos && p < t.pos + t.len) return t.kind;
    return Tok::Text;
  };
  static const char* const two[] = {"<<=", ">>=", "->", "++", "--", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "+=", "-=", "*=", "/=", "%=", "&=", "|=", "^=", "::"};
  for (size_t i = 0; i < s.size();) {
    const char c = s[i];
    if (c == ' ') { i++; continue; }
    if (s.compare(i, 2, "//") == 0) break;
    Lex x;
    x.pos = (u32)i;
    size_t n = 1;
    if (c == '"' || c == '\'' || ((c == 'L' || c == 'u' || c == 'U') && i + 1 < s.size() && (s[i + 1] == '"' || s[i + 1] == '\''))) {
      size_t j = i + (c != '"' && c != '\'');
      const char q = s[j++];
      while (j < s.size() && s[j] != q) j += s[j] == '\\' ? 2 : 1;
      n = std::min(j + 1, s.size()) - i, x.k = Lex::Str;
    } else if (ident(c)) {
      while (i + n < s.size() && (ident(s[i + n]) || (isdigit((u8)c) && s[i + n] == '.'))) n++;
      x.k = isdigit((u8)c) ? Lex::Num : Lex::Id;
      x.type = kindAt(i) == Tok::Type;
    } else if (c == '(' || c == '[' || c == '{') {
      x.k = Lex::Open;
    } else if (c == ')' || c == ']' || c == '}') {
      x.k = Lex::Close;
    } else {
      x.k = Lex::Op;
      for (const char* t : two)
        if (s.compare(i, strlen(t), t) == 0) { n = strlen(t); break; }
    }
    x.len = (u32)n;
    r.push_back(x);
    i += n;
  }
  std::vector<int> st;
  for (size_t i = 0; i < r.size(); i++) {
    if (r[i].k == Lex::Open) st.push_back((int)i);
    if (r[i].k == Lex::Close && !st.empty()) r[i].pair = st.back(), r[(size_t)st.back()].pair = (int)i, st.pop_back();
  }
  // (tip*)x: içinde yalnız tip ve yıldız var, ardından bir işlenen geliyor
  for (size_t i = 0; i < r.size(); i++) {
    if (r[i].k != Lex::Open || s[r[i].pos] != '(' || r[i].pair < 0) continue;
    const size_t j = (size_t)r[i].pair;
    if (j == i + 1 || !r[i + 1].type) continue;
    bool ok = true;
    for (size_t k = i + 1; k < j; k++) ok &= r[k].type || s[r[k].pos] == '*' || s[r[k].pos] == '[' || s[r[k].pos] == ']' || r[k].k == Lex::Num;
    r[i].cast = r[j].cast = ok;
  }
  for (size_t i = 0; i < r.size(); i++) {
    if (r[i].k != Lex::Op) continue;
    const std::string_view o = std::string_view(s).substr(r[i].pos, r[i].len);
    if (o == "!" || o == "~") { r[i].unary = true; continue; }
    if (o != "-" && o != "+" && o != "*" && o != "&" && o != "++" && o != "--") continue;
    if (!i) { r[i].unary = true; continue; }
    const Lex& p = r[i - 1];
    const std::string_view w = std::string_view(s).substr(p.pos, p.len);
    r[i].unary = (p.k == Lex::Op && w != "++" && w != "--") || p.k == Lex::Open || (p.k == Lex::Close && p.cast) || w == "return" || w == "case";
  }
  return r;
}
int precedence(std::string_view o) {
  static const std::unordered_map<std::string_view, int> m = {{",", 15}, {"=", 14}, {"+=", 14}, {"-=", 14}, {"*=", 14}, {"/=", 14}, {"%=", 14}, {"&=", 14}, {"|=", 14}, {"^=", 14}, {"<<=", 14}, {">>=", 14},
                                                              {"?", 13}, {":", 13}, {"||", 12}, {"&&", 11}, {"|", 10}, {"^", 9}, {"&", 8}, {"==", 7}, {"!=", 7}, {"<", 6}, {"<=", 6}, {">", 6}, {">=", 6},
                                                              {"<<", 5}, {">>", 5}, {"+", 4}, {"-", 4}, {"*", 3}, {"/", 3}, {"%", 3}, {"->", 1}, {".", 1}, {"::", 1}, {"++", 2}, {"--", 2}};
  auto it = m.find(o);
  return it == m.end() ? 16 : it->second;
}

// ---------------------------------------------------------------- parantezler

// a && (b == c) -> a && b == c. Okumayı kolaylaştıranlar kalır: || içindeki &&, bit işlemlerinin içindeki kaydırma gibi
bool dropParens(CodeLine& l) {
  const auto r = lex(l);
  const std::string_view s = l.text;
  auto word = [&](size_t i) { return s.substr(r[i].pos, r[i].len); };
  std::vector<Edit> e;
  for (size_t i = 0; i < r.size(); i++) {
    if (r[i].k != Lex::Open || s[r[i].pos] != '(' || r[i].cast || r[i].pair < 0) continue;
    const size_t j = (size_t)r[i].pair;
    if (j == i + 1) continue;
    int in = 1;
    for (size_t k = i + 1; k < j; k++) {
      if (r[k].k == Lex::Open) {
        if (r[k].pair < 0) { in = 99; break; }
        if (r[k].cast) in = std::max(in, 2);
        k = (size_t)r[k].pair;
      } else if (r[k].k == Lex::Op) {
        in = std::max(in, r[k].unary ? 2 : precedence(word(k)));
      }
    }
    if (in > 14) continue;
    // Soldaki
    bool ok = true;
    if (i) {
      const Lex& p = r[i - 1];
      const std::string_view w = word(i - 1);
      if (p.k == Lex::Id) ok = w == "return";
      else if (p.k == Lex::Num || p.k == Lex::Str) ok = false;
      else if (p.k == Lex::Close) ok = p.cast && in <= 2;
      else if (p.k == Lex::Op) {
        const int q = precedence(w);
        if (p.unary) ok = in <= 2;
        else if (q >= 13) ok = in < q;
        else if (q == 12 || q == 11) ok = in < q ? !(q == 12 && in == 11) : in == q;  // a || (b && c) kalır
        else if (q == 7 || q == 6) ok = in <= 4;
        else ok = in <= 2 || (q == 4 && in == 3);
      }
    }
    if (ok && j + 1 < r.size()) {
      const Lex& p = r[j + 1];
      const std::string_view w = word(j + 1);
      if (p.k == Lex::Open) ok = w == "{" ? false : in <= 1;
      else if (p.k == Lex::Op) {
        const int q = precedence(w);
        if (w == ";") ok = true;
        else if (q <= 2) ok = in <= 1;
        else if (q == 14) ok = in <= 2;
        else if (q >= 13) ok = in < q;
        else if (q == 12 || q == 11) ok = in <= q && !(q == 12 && in == 11);
        else if (q == 7 || q == 6) ok = in <= 4;
        else ok = in <= 2 || (q == 4 && in == 3);
      } else if (p.k != Lex::Close) ok = false;
    }
    // Denetim deyimlerinin kendi parantezi: if (...), while (...)
    if (i && r[i - 1].k == Lex::Id && word(i - 1) != "return") ok = false;
    if (!ok) continue;
    e.push_back({r[i].pos, 1, ""}), e.push_back({r[j].pos, 1, ""});
    i = j;  // içindekilere sonraki turda, değişmiş hâliyle bakılır
  }
  if (e.empty()) return false;
  apply(l, e);
  return true;
}

// x += 1 -> x++; while( true ) -> while (1); switch(x) -> switch (x)
void tidy(CodeLine& l) {
  std::vector<Edit> e;
  const std::string& s = l.text;
  auto swap = [&](std::string_view a, const char* b) {
    for (size_t k = 0; (k = s.find(a, k)) != s.npos; k += a.size()) e.push_back({k, a.size(), b});
    apply(l, e);
  };
  swap("while( true )", "while (1)");
  swap("while( ", "while (");
  swap("switch(", "switch (");
  // p = p + 1 -> p++
  for (const char* o : {" + 1", " - 1"})
    for (size_t k = 0; (k = s.find(o, k)) != s.npos; k++) {
      const size_t e = k + 4;
      if (e < s.size() && s[e] != ';' && s[e] != ')') continue;
      size_t b = k;
      while (b && ident(s[b - 1])) b--;
      const std::string v = s.substr(b, k - b);
      if (v.empty() || b < v.size() + 3 || s.compare(b - 3, 3, " = ") != 0 || s.compare(b - 3 - v.size(), v.size(), v) != 0 || (b > v.size() + 3 && s[b - 4 - v.size()] != ' ')) continue;
      std::vector<Edit> q{{b - 3, e - (b - 3), o[1] == '+' ? "++" : "--"}};
      apply(l, q);
      k = 0;
    }
  for (const auto& [a, b] : {std::pair(" += 1;", "++;"), std::pair(" -= 1;", "--;"), std::pair(" += 1)", "++)"), std::pair(" -= 1)", "--)")})
    if (s.ends_with(a) || s.ends_with(std::string(a) + " {") || s.find(std::string(a) + " {") != s.npos) swap(a, b);
}

bool blank(const CodeLine& l) { return l.text.find_first_not_of(' ') == l.text.npos; }
std::string trimmed(const CodeLine& l) {
  const size_t k = l.text.find_first_not_of(' ');
  return k == l.text.npos ? std::string() : l.text.substr(k);
}
size_t indentOf(const CodeLine& l) { return std::min(l.text.find_first_not_of(' '), l.text.size()); }

}  // namespace

void polish(std::vector<CodeLine>& L, u64 cookie) {
  for (auto& l : L) {
    for (int k = 0; k < 40 && dropParens(l); k++) {}
    tidy(l);
  }
  // v = (code*)swi(0x29); (*v)(5); return;  ->  __fastfail(5);
  for (size_t i = 0; i + 1 < L.size(); i++) {
    const std::string a = trimmed(L[i]);
    const size_t q = a.find(" = (code*)swi(0x29);");
    if (q == a.npos || q + 20 != a.size()) continue;
    const std::string call = "(*" + a.substr(0, q) + ")(";
    size_t k = i + 1;
    while (k < L.size() && k < i + 4 && L[k].text.find(call) == std::string::npos) k++;
    if (k >= L.size() || k >= i + 4) continue;
    std::vector<Edit> e{{indentOf(L[k]), L[k].text.find(call) + call.size() - 1 - indentOf(L[k]), "__fastfail"}};
    apply(L[k], e);
    CodeToken t;
    t.pos = (u32)indentOf(L[k]), t.len = 10, t.kind = Tok::Keyword;
    L[k].tokens.insert(L[k].tokens.begin(), t);
    if (k + 1 < L.size() && trimmed(L[k + 1]).starts_with("return")) L.erase(L.begin() + (ptrdiff_t)k + 1);
    L.erase(L.begin() + (ptrdiff_t)i);
  }
  // Bildirim bölümü: imzadan ilk boş satıra kadar
  size_t head = 0;
  while (head < L.size() && (L[head].text.empty() || L[head].text.back() != '{')) head++;
  size_t body = head + 1;
  while (body < L.size() && !blank(L[body])) body++;
  const bool decls = body < L.size() && head + 1 < body && std::all_of(L.begin() + (ptrdiff_t)head + 1, L.begin() + (ptrdiff_t)body, [](const CodeLine& l) { return !l.tokens.empty() && l.tokens[0].kind == Tok::Type && l.text.back() == ';'; });
  if (!decls) body = head + 1;
  auto uses = [&](int v, size_t skip) {
    int n = 0;
    for (size_t i = decls ? body : head + 1; i < L.size(); i++)
      if (i != skip)
        for (auto& t : L[i].tokens) n += t.kind == Tok::Var && t.var == v;
    return n;
  };
  // Güvenlik çerezi: v = __security_cookie ^ (uint64_t)yer;
  if (cookie)
    for (size_t i = body; i < L.size(); i++) {
      auto& t = L[i].tokens;
      if (t.size() < 2 || t[0].kind != Tok::Var || t[0].pos != indentOf(L[i]) || L[i].text.compare(t[0].pos + t[0].len, 3, " = ") != 0) continue;
      if (std::any_of(t.begin(), t.end(), [&](const CodeToken& x) { return x.kind == Tok::Global && x.ref == cookie; }) && L[i].text.find('^') != std::string::npos && !uses(t[0].var, i)) L.erase(L.begin() + (ptrdiff_t)i--);
    }
  // Sayaçlar: for (v3 = 0; ...) -> for (i = 0; ...)
  std::unordered_set<std::string> names;
  for (auto& l : L)
    for (auto& t : l.tokens)
      if (t.kind == Tok::Var) names.insert(std::string(textOf(l, t)));
  auto numbered = [](std::string_view s) { return s.size() > 1 && s[0] == 'v' && std::all_of(s.begin() + 1, s.end(), [](char c) { return isdigit((u8)c); }); };
  std::map<int, std::string> fresh;
  static const char* const ctr[] = {"i", "j", "k", "m", "n"};
  size_t ci = 0;
  for (size_t i = body; i < L.size(); i++) {
    if (!trimmed(L[i]).starts_with("for (")) continue;
    for (auto& t : L[i].tokens)
      if (t.kind == Tok::Var && numbered(textOf(L[i], t)) && !fresh.count(t.var)) {
        const size_t e = t.pos + t.len;
        const std::string_view after = std::string_view(L[i].text).substr(e, 4);
        const bool stepped = L[i].text.find(std::string(textOf(L[i], t)) + "++)") != std::string::npos || L[i].text.find(std::string(textOf(L[i], t)) + "--)") != std::string::npos || L[i].text.find(std::string(textOf(L[i], t)) + " += ") != std::string::npos;
        if (!after.starts_with(" = ") || !stepped) break;
        while (ci < 5 && names.count(ctr[ci])) ci++;
        if (ci < 5) fresh[t.var] = ctr[ci++];
        break;
      }
  }
  // Kullanılmayan bildirimler gider, kalan numaralar baştan verilir
  if (decls)
    for (size_t i = head + 1; i < body; i++) {
      auto it = std::find_if(L[i].tokens.begin(), L[i].tokens.end(), [](const CodeToken& t) { return t.kind == Tok::Var; });
      if (it != L[i].tokens.end() && !uses(it->var, i)) L.erase(L.begin() + (ptrdiff_t)i--), body--;
    }
  int no = 0;
  for (auto& l : L)
    for (auto& t : l.tokens)
      if (t.kind == Tok::Var && numbered(textOf(l, t)) && !fresh.count(t.var)) {
        std::string s;
        do s = std::format("v{}", ++no);
        while (false);
        fresh[t.var] = s;
      }
  for (auto& l : L)
    for (size_t k = 0; k < l.tokens.size(); k++)
      if (l.tokens[k].kind == Tok::Var)
        if (auto it = fresh.find(l.tokens[k].var); it != fresh.end()) rename(l, k, it->second);
  // Aynı tipteki bildirimler tek satırda; code* v -> void (*v)()
  if (decls) {
    std::map<std::string, size_t> first;
    for (size_t i = head + 1; i < body; i++) {
      CodeLine& l = L[i];
      auto it = std::find_if(l.tokens.begin(), l.tokens.end(), [](const CodeToken& t) { return t.kind == Tok::Var; });
      if (it == l.tokens.end()) continue;
      const size_t p = it->pos, e = p + it->len;
      const std::string type = l.text.substr(0, p);
      if (e + 1 != l.text.size() || type.find('*') != type.npos) continue;  // işaretçi ve diziler ayrı kalır
      auto [f, isNew] = first.try_emplace(type, i);
      if (isNew) continue;
      CodeLine& to = L[f->second];
      if (to.text.size() > 100) { f->second = i; continue; }
      CodeToken t = *it;
      to.text.pop_back();
      to.text += ", ";
      const u32 at = (u32)to.text.size();
      to.text += l.text.substr(p, t.len);
      to.text += ';';
      t.pos = at;
      to.tokens.push_back(t);
      L.erase(L.begin() + (ptrdiff_t)i--), body--;
    }
    if (head + 1 == body && body < L.size() && blank(L[body])) L.erase(L.begin() + (ptrdiff_t)body);
  }
  for (size_t i = 0; i < L.size(); i++) {
    CodeLine& l = L[i];
    const size_t c = l.text.find("code*");
    if (c == l.text.npos) continue;
    std::vector<Edit> e;
    if (decls && i > head && i < body) {
      auto it = std::find_if(l.tokens.begin(), l.tokens.end(), [](const CodeToken& t) { return t.kind == Tok::Var; });
      if (it != l.tokens.end()) {
        std::string stars = l.text.substr(c + 4, it->pos - c - 4);
        while (!stars.empty() && stars.back() == ' ') stars.pop_back();
        e.push_back({c, 4, "void"}), e.push_back({c + 4, it->pos - c - 4, " (" + stars}), e.push_back({it->pos + (size_t)it->len, 0, ")()"});
      }
    } else {
      for (size_t k = c; k != l.text.npos; k = l.text.find("code*", k + 5)) {
        size_t n = 5;
        while (k + n < l.text.size() && l.text[k + n] == '*') n++;
        if (k && l.text[k - 1] == '(' && k + n < l.text.size() && l.text[k + n] == ')') e.push_back({k, n, "void (" + std::string(n - 4, '*') + ")()"});
      }
    }
    apply(l, e);
  }
  // Sondaki "return;" gereksiz
  for (size_t i = L.size(); i-- > head + 1;) {
    const std::string t = trimmed(L[i]);
    if (t == "return;" && indentOf(L[i]) == 2) L.erase(L.begin() + (ptrdiff_t)i);
    else if (t == "}" || t.empty()) {
      if (t == "}" && indentOf(L[i]) == 0) continue;
    }
    break;
  }
}

}  // namespace nester::motor
