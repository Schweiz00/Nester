// Bir fonksiyonu istenen değerlerle çağırma: değerlerin yazılışı, yazmaçlara ve yığına yerleştirilmesi, sonucun okunması
#include <windows.h>

#include <chrono>

#include "live.h"

namespace nester {
namespace {

constexpr size_t kMostCalls = 1000;

std::string trim(std::string s) {
  while (!s.empty() && isspace((u8)s.back())) s.pop_back();
  size_t i = 0;
  while (i < s.size() && isspace((u8)s[i])) i++;
  return s.substr(i);
}
std::string clip(std::string s, size_t n) {
  if (s.size() <= n) return s;
  while (n && ((u8)s[n] & 0xC0) == 0x80) n--;
  return s.substr(0, n) + "…";
}
bool has(const std::string& s, std::string_view w) { return s.find(w) != s.npos; }
bool digits(std::string_view s) { return !s.empty() && s.find_first_not_of("0123456789") == s.npos; }

// Değerleri ayırır: virgülle, spaces ise boşlukla da; tırnak ve ayraç içindekiler bölünmez
std::vector<std::string> splitValues(const std::string& s, bool spaces) {
  std::vector<std::string> v;
  std::string t;
  int depth = 0;
  char quote = 0;
  bool comma = false;
  auto done = [&](bool force) {
    t = trim(t);
    if (!t.empty() || force) v.push_back(t);
    t.clear();
  };
  for (size_t i = 0; i < s.size(); i++) {
    const char c = s[i];
    if (quote) {
      t += c;
      if (c == '\\' && i + 1 < s.size()) t += s[++i];
      else if (c == quote) quote = 0;
      continue;
    }
    if (c == '"' || c == '\'') quote = c;
    else if (strchr("([{", c)) depth++;
    else if (strchr(")]}", c)) depth--;
    else if (!depth && (c == ',' || (spaces && isspace((u8)c)))) {
      done(c == ','), comma = c == ',';
      continue;
    }
    t += c;
  }
  done(comma && !spaces);
  return v;
}

// Tırnak içi -> metin. Kaçışlar C'deki gibi; "C:\klasör\a.txt" gibi tek ters bölülü yol olduğu gibi alınır
std::string unquoted(const std::string& s) {
  const bool path = s.size() > 3 && isalpha((u8)s[0]) && s[1] == ':' && s[2] == '\\' && s[3] != '\\';
  std::string r;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '\\' || path || i + 1 >= s.size()) { r += s[i]; continue; }
    const char c = s[++i];
    if (c == 'x' || c == 'u') {
      size_t n = 0;
      u32 x = 0;
      while (n < (c == 'x' ? 2u : 4u) && i + 1 < s.size() && isxdigit((u8)s[i + 1])) x = x << 4 | (u32)strtoul(std::string(1, s[++i]).c_str(), nullptr, 16), n++;
      if (c == 'x') r += (char)x;
      else r += toUtf8(std::wstring(1, (wchar_t)x));
    } else {
      static const std::pair<char, char> k[] = {{'n', '\n'}, {'r', '\r'}, {'t', '\t'}, {'0', '\0'}, {'\\', '\\'}, {'"', '"'}, {'\'', '\''}, {'a', '\a'}, {'b', '\b'}, {'f', '\f'}, {'v', '\v'}};
      const auto f = std::find_if(std::begin(k), std::end(k), [&](auto& x) { return x.first == c; });
      if (f != std::end(k)) r += f->second;
      else r += '\\', r += c;
    }
  }
  return r;
}

struct Number { u64 v = 0; double d = 0; bool real = false; };
std::optional<Number> number(std::string t) {
  Number n;
  if (t.empty()) return {};
  const bool neg = t[0] == '-';
  if (neg || t[0] == '+') t.erase(0, 1);
  if (t.empty()) return {};
  char* e = nullptr;
  if (t.size() > 2 && t[0] == '0' && (t[1] == 'x' || t[1] == 'X')) {
    if (t.size() > 18 || t.find_first_not_of("0123456789abcdefABCDEF", 2) != t.npos) return {};
    n.v = strtoull(t.c_str() + 2, nullptr, 16);
  } else if (digits(t)) {
    if (t.size() > 20) return {};
    n.v = strtoull(t.c_str(), nullptr, 10);
  } else {
    if (!isdigit((u8)t[0]) && t[0] != '.') return {};
    n.real = true, n.d = strtod(t.c_str(), &e);
    if (e == t.c_str() || (*e && !((*e == 'f' || *e == 'F') && !e[1]))) return {};
    if (neg) n.d = -n.d;
    return n;
  }
  if (neg) n.v = 0 - n.v;
  n.d = neg ? (double)(i64)n.v : (double)n.v;
  return n;
}

// ---------------------------------------------------------------- değerler

struct Elem { int size = 0; bool real = false, sign = true, ptr = false; };  // göstergenin gösterdiği
Elem elemOf(const std::string& code, bool x64, const std::string& type = {}) {
  Elem e;
  if (const size_t k = type.find("__m128"); k != type.npos && (code == "z16" || code == "pz16" || code == "pv")) {  // vektörün elemanları
    const char c = k + 6 < type.size() ? type[k + 6] : 0;
    return e.size = c == 'd' ? 8 : 4, e.real = c != 'i', e.sign = c != 'i', e;
  }
  if (code.size() < 2 || code[0] != 'p') return e;
  const char c = code[1];
  if (c == 'p' || c == 'h') return e.size = x64 ? 8 : 4, e.sign = false, e.ptr = true, e;
  if (strchr("iucwbf", c) && code.size() > 2 && isdigit((u8)code[2])) e.size = code[2] - '0', e.real = c == 'f', e.sign = c == 'i' || c == 'c';
  return e;
}

struct Value {
  std::string text;             // yazıldığı gibi
  u64 v = 0;
  double d = 0;
  bool real = false, whole = false;  // real: ondalık yazıldı; whole: baytları doğrudan verilen yapı
  std::vector<u8> data;         // programda açılacak yer
  char kind = 0;                // m metin, w geniş metin, b baytlar, d dizi, n sayı, s std::string, S std::wstring
  Elem elem;
  struct Part { size_t cell = 0; std::vector<u8> data; u64 at = 0; };
  std::vector<Part> inner;      // data'daki şu hücre bunların adresini taşır
  u64 count = 0;                // metnin ya da dizinin uzunluğu (Go)
  std::optional<std::pair<i64, i64>> range;
  u64 at = 0;
};

struct Maker {
  Session& s;
  Debugger& D;
  std::string err;
  const bool x64;
  const size_t ptr;
  Maker(Session& a, Debugger& d) : s(a), D(d), x64(a.img->x64), ptr(a.img->x64 ? 8 : 4) {}
  bool fail(std::string e) { return err = std::move(e), false; }

  std::vector<u8> chars(const std::string& t, bool wide, bool utf8) const {
    std::vector<u8> r;
    if (wide) {
      const std::wstring w = toWide(t);
      r.assign((const u8*)w.data(), (const u8*)(w.data() + w.size()));
    } else if (utf8 || std::all_of(t.begin(), t.end(), [](char c) { return (u8)c < 0x80; })) {
      r.assign(t.begin(), t.end());
    } else {
      const std::wstring w = toWide(t);
      r.resize(w.size() * 4);
      r.resize((size_t)WideCharToMultiByte(CP_ACP, 0, w.data(), (int)w.size(), (char*)r.data(), (int)r.size(), nullptr, nullptr));
    }
    return r;
  }
  void word(std::vector<u8>& b, u64 v, size_t n) const {
    for (size_t i = 0; i < n; i++) b.push_back((u8)(v >> i * 8));
  }
  // Metin, parametrenin tipi ne bekliyorsa öyle kurulur
  void text(const std::string& t, char pre, const ParamInfo* p, Value& v) const {
    const std::string type = p ? p->type : std::string(), code = p ? p->code : std::string();
    const bool view = has(type, "string_view"), wideObj = has(type, "wstring") || has(type, "basic_string<wchar_t"), native = has(type, "UNICODE_STRING");
    const bool object = !view && (wideObj || has(type, "std::string") || has(type, "basic_string<char"));
    const bool wide = pre == 'L' || (!pre && (elemOf(code, x64).size == 2 || wideObj || native));
    const bool utf8 = pre == 'u' || has(s.compiler, "Go") || has(s.compiler, "Rust");
    std::vector<u8> b = chars(t, wide, utf8);
    const size_t unit = wide ? 2 : 1, n = b.size() / unit;
    v.count = n;
    b.insert(b.end(), 2, 0);
    if (!view && !object && !native) return v.data = std::move(b), v.kind = wide ? 'w' : 'm', void();
    auto& o = v.data;
    if (native) {
      word(o, n * 2, 2), word(o, n * 2 + 2, 2);
      if (x64) word(o, 0, 4);
      v.inner.push_back({o.size(), std::move(b)}), word(o, 0, ptr);
    } else if (view) {
      v.inner.push_back({0, std::move(b)}), word(o, 0, ptr), word(o, n, ptr);
    } else if (has(s.compiler, "GCC") || has(s.compiler, "MinGW")) {
      v.inner.push_back({0, std::move(b)}), word(o, 0, ptr), word(o, n, ptr), word(o, n, ptr), word(o, 0, 8);
    } else {  // MSVC: kısa metin nesnenin içinde durur
      const size_t room = 16 / unit;
      if (n < room) o = b, o.resize(16);
      else v.inner.push_back({0, std::move(b)}), o.resize(16);
      word(o, n, ptr), word(o, n < room ? room - 1 : n, ptr);
      v.kind = wide ? 'S' : 's';
      return;
    }
    v.kind = 'b';
  }

  bool named(const std::string& t, u64& v) {  // ad ya da dosyadaki adres -> çalışan adres
    u64 va = 0;
    if (!s.program->find(t, va) || !s.img->contains(va)) return false;
    return v = D.data().toLive(va) ? D.data().toLive(va) : va, true;
  }
  // Sayı isteyen parametreye verilen değişken adı, C'deki gibi değişkenin değeridir
  bool variable(const std::string& t, const ParamInfo* p, Value& v) {
    u64 va = 0;
    if (!p || !p->size || p->size > 8 || p->code.empty() || strchr("ph", p->code[0]) || (p->size == ptr && !strchr("iuf", p->code[0]))) return false;
    if (isdigit((u8)t[0]) || !s.program->find(t, va) || !s.img->contains(va) || s.img->isCode(va) || s.program->importIndex(va) >= 0) return false;
    const auto b = D.read(D.data().toLive(va), p->size);
    if (b.size() != p->size) return false;
    std::memcpy(&v.v, b.data(), b.size());
    v.real = p->isFloat;
    v.d = p->isFloat ? p->size == 4 ? std::bit_cast<float>((u32)v.v) : std::bit_cast<double>(v.v) : (double)(i64)v.v;
    v.text += v.real ? std::format(" ({})", v.d) : std::format(" ({})", (i64)v.v);
    return true;
  }

  bool make(const std::string& t, const ParamInfo* p, Value& v) {
    const std::string code = p ? p->code : std::string();
    const bool pointer = !code.empty() && code[0] == 'p', loose = !p || code.empty();
    v.text = t;
    if (t.empty()) return fail("boş değer; hiçbir şey vermek istemiyorsan 0 yaz");
    static const std::pair<const char*, u64> words[] = {{"null", 0}, {"NULL", 0}, {"nullptr", 0}, {"nil", 0}, {"true", 1}, {"TRUE", 1}, {"false", 0}, {"FALSE", 0}};
    for (auto& [k, x] : words)
      if (t == k) return v.v = x, v.d = (double)x, true;
    const size_t q = t.find_first_of("\"'");
    if (q != t.npos && t.size() > q + 1 && t.back() == t[q] && (!q || t.substr(0, q) == "L" || t.substr(0, q) == "u8")) {
      const std::string in = unquoted(t.substr(q + 1, t.size() - q - 2));
      const char pre = q ? t[0] : 0;
      if (t[q] == '"') return text(in, pre, p, v), true;
      const auto b = chars(in, pre == 'L' || code == "w2", pre == 'u');
      if (b.empty() || b.size() > 2) return fail("tek harf bekleniyor: " + t);
      return v.v = b[0] | (b.size() > 1 ? (u64)b[1] << 8 : 0), v.d = (double)v.v, true;
    }
    if (t[0] == '[' && t.back() == ']')
      if (const auto n = number(trim(t.substr(1, t.size() - 2))); n && !n->real) {
        if (!n->v || n->v > 64u << 20) return fail("boş yerin boyu 1 ile 64 MB arasında olmalı: " + t);
        v.data.resize((size_t)n->v), v.kind = 'b';
        if (const Elem e = elemOf(code, x64, p ? p->type : std::string()); e.size > 1 && code != "pw2") v.kind = 'e', v.elem = e;
        return true;
      }
    // std::string("..."): nesnenin kendisi kurulur, adresi verilir
    if (const size_t k = t.find('('); k != t.npos && t.back() == ')') {
      static const char* const kinds[] = {"std::string", "std::wstring", "std::string_view", "std::wstring_view", "UNICODE_STRING"};
      const std::string kind = trim(t.substr(0, k)), in = trim(t.substr(k + 1, t.size() - k - 2));
      if (std::any_of(std::begin(kinds), std::end(kinds), [&](const char* x) { return kind == x; })) {
        ParamInfo one;
        one.type = kind;
        const size_t from = in.find('"');
        if (!in.empty() && (from > 1 || in.back() != '"' || in.size() < from + 2)) return fail("içine metin yazılır: " + kind + "(\"...\")");
        if (!make(in.empty() ? "\"\"" : in, &one, v)) return false;
        return v.text = t, true;
      }
    }
    if (t[0] == '{' && t.back() == '}') return list(trim(t.substr(1, t.size() - 2)), p, v);
    if (t[0] == '&') {
      const std::string in = trim(t.substr(1));
      Elem e = elemOf(code, x64);
      if (const auto n = number(in)) {
        if (!e.size) e = {8, n->real, true, false};  // boyu bilinmiyor: 4 baytı okunsa da aynı sayı görünür
        v.elem = e, v.kind = 'n';
        return bits(v.data, *n, e), true;
      }
      if (!in.empty() && (in[0] == '"' || in.starts_with("L\""))) {
        Value c;
        ParamInfo one;
        if (code.size() > 2) one.code = code.substr(1);
        if (!make(in, &one, c)) return false;
        return v.inner.push_back({0, std::move(c.data)}), v.data.resize(ptr), v.kind = 'n', v.elem = {(int)ptr, false, false, true}, true;
      }
      if (u64 a = 0; named(in, a)) return v.v = a, true;
      return fail("anlaşılmadı: " + t);
    }
    if (const size_t k = t.find(".."); k != t.npos && k) {
      const auto a = number(trim(t.substr(0, k))), b = number(trim(t.substr(k + 2)));
      if (a && b && !a->real && !b->real) {
        if ((i64)b->v < (i64)a->v) return fail("aralığın başı sonundan büyük: " + t);
        return v.range = std::pair((i64)a->v, (i64)b->v), true;
      }
    }
    if (const auto n = number(t)) {
      v.v = n->v, v.d = n->d, v.real = n->real;
      if (v.real && p && !p->isFloat && !code.empty() && code[0] != 'f') return fail("bu parametre tam sayı: " + t);
      // Dosyadaki bir adres yazılmışsa çalışan karşılığı verilir. Yalnız rakamsa onluk sayıdır, göstergede adres olarak denenir
      const bool hex = has(t, "x") || has(t, "X");
      if (!v.real && (hex ? s.img->contains(v.v) && (pointer || (loose && (!p || p->size == ptr || !p->size))) : pointer && digits(t) && t.size() > 5)) {
        if (u64 a = 0; named(t, a)) v.v = a;
      }
      return true;
    }
    if (variable(t, p, v) || named(t, v.v)) return true;
    if (const auto x = D.evaluate(t, &s)) return v.v = *x, v.d = (double)*x, true;
    return fail("anlaşılmadı: " + t + (pointer || loose ? "; metinse tırnak içinde yaz: \"" + t + "\"" : ""));
  }
  void bits(std::vector<u8>& b, const Number& n, const Elem& e) const {
    if (!e.real) return word(b, n.real ? (u64)(i64)n.d : n.v, (size_t)e.size);
    if (e.size == 4) word(b, std::bit_cast<u32>((float)n.d), 4);
    else word(b, std::bit_cast<u64>(n.d), 8);
  }
  // {01 02 FF}: baytlar; {5, 3, 9} ya da {"a", "b"}: tipine göre dizi
  bool list(const std::string& in, const ParamInfo* p, Value& v) {
    const std::string code = p ? p->code : std::string();
    if (!has(in, ",")) {
      std::string h;
      for (char c : in)
        if (isxdigit((u8)c)) h += c;
        else if (!isspace((u8)c)) return fail("baytlar onaltılık yazılır, sayı dizisi virgülle: {01 02 FF} ya da {5, 3, 9}");
      if (h.empty() || h.size() % 2) return fail("baytlar iki haneli yazılır: {01 02 FF}");
      for (size_t i = 0; i < h.size(); i += 2) v.data.push_back((u8)strtoul(h.substr(i, 2).c_str(), nullptr, 16));
      v.count = v.data.size(), v.kind = 'b';
      if (p && p->size > ptr) v.whole = true;                                      // değer olarak verilen yapı
      if (p && p->size && p->size <= ptr && !code.empty() && code[0] == 'z') {
        for (size_t i = 0; i < std::min<size_t>(v.data.size(), 8); i++) v.v |= (u64)v.data[i] << i * 8;
        v.data.clear();
      }
      return true;
    }
    Elem e = elemOf(code, x64, p ? p->type : std::string());
    const auto items = splitValues(in, false);
    const bool whole = p && p->kind == ParamInfo::Xmm && p->size == 16;  // değeri xmm'nin tamamı
    if (!e.size && whole) e = {items.size() == 2 ? 8 : 4, true, true, false};
    if (!e.size) {
      const bool anyReal = std::any_of(items.begin(), items.end(), [](const std::string& x) { const auto n = number(x); return n && n->real; });
      const bool anyText = std::any_of(items.begin(), items.end(), [](const std::string& x) { return has(x, "\""); });
      e = anyText ? Elem{(int)ptr, false, false, true} : Elem{anyReal ? 8 : 4, anyReal, true, false};
    }
    for (size_t i = 0; i < items.size(); i++) {
      if (items[i].empty() && i + 1 == items.size()) break;
      ParamInfo one;
      one.code = code.size() > 2 && e.ptr ? code.substr(1) : e.real ? (e.size == 4 ? "f4" : "f8") : e.ptr ? "" : std::format("{}{}", e.sign ? 'i' : 'u', e.size);
      one.size = (u8)e.size, one.isFloat = e.real;
      Value c;
      if (!make(items[i], &one, c)) return false;
      if (c.range) return fail("dizinin içinde aralık olmaz");
      if (!c.data.empty()) v.inner.push_back({v.data.size(), std::move(c.data)}), word(v.data, 0, ptr);
      else bits(v.data, {c.v, c.real ? c.d : (double)(i64)c.v, c.real}, e);
      v.count++;
    }
    if (whole) return v.data.resize(16), v.whole = true, v.kind = 'b', true;
    return v.kind = 'd', v.elem = e, true;
  }

  bool place(Value& v) {  // verilerini programın belleğine yazar; ikinci kez çağrılırsa aynı yerlere yeniden
    if (v.data.empty() || v.whole) return true;
    const bool again = v.at != 0;
    for (auto& p : v.inner) {
      if (!p.at && !(p.at = D.allocate(p.data.size(), err))) return false;
      if (!D.write(p.at, p.data, err)) return false;
      for (size_t i = 0; i < ptr; i++) v.data[p.cell + i] = (u8)(p.at >> i * 8);
    }
    if (!again && !(v.at = D.allocate(v.data.size(), err))) return false;
    if ((again || std::any_of(v.data.begin(), v.data.end(), [](u8 x) { return x != 0; })) && !D.write(v.at, v.data, err)) return false;
    return v.v = v.at, true;
  }
};

// Parametreyi yerine koyar
void put(DebugCall& c, const ParamInfo& p, const Value& v, bool x64) {
  const size_t ptr = x64 ? 8 : 4;
  const bool real = p.isFloat || (!p.code.empty() && p.code[0] == 'f') || (p.code.empty() && v.real);
  u64 b = v.v;
  if (real) b = p.size == 4 ? (u64)std::bit_cast<u32>((float)v.d) : std::bit_cast<u64>(v.d);
  else if (p.size == 4) b = (u32)b;
  else if (p.size && p.size < 4) b = p.code.starts_with('i') || p.code == "c1" ? (u32)(p.size == 1 ? (i32)(i8)b : (i32)(i16)b) : p.size == 1 ? (u8)b : (u16)b;
  if (p.kind == ParamInfo::Gpr) return c.gpr.push_back({p.where, b}), void();
  if (p.kind == ParamInfo::Xmm) {
    std::array<u8, 16> x{};
    std::memcpy(x.data(), &b, 8);
    if (v.whole) std::memcpy(x.data(), v.data.data(), std::min<size_t>(16, v.data.size()));
    return c.xmm.push_back({p.where, x}), void();
  }
  const i32 n = p.where / (i32)ptr - 1;
  if (n < 0 || n > 100) return;
  auto word = [&](size_t i, u64 x) {
    if (c.stack.size() <= i) c.stack.resize(i + 1);
    c.stack[i] = x64 ? x : (u32)x;
  };
  if (v.whole) {
    for (size_t i = 0; i < v.data.size(); i += ptr) {
      u64 x = 0;
      std::memcpy(&x, v.data.data() + i, std::min(ptr, v.data.size() - i));
      word((size_t)n + i / ptr, x);
    }
    return;
  }
  word((size_t)n, b);
  if (!x64 && (p.size == 8 || (real && p.size != 4))) word((size_t)n + 1, b >> 32);
}
// İmzada olmayan değer: çağrı kuralına göre sıradaki yere
void putNext(DebugCall& c, size_t index, const Value& v, bool x64) {
  ParamInfo p;
  p.size = v.real || x64 ? 8 : 4, p.isFloat = v.real;
  if (!x64) {
    p.kind = ParamInfo::Stack, p.where = (i32)(c.stack.size() + 1) * 4;
    return put(c, p, v, x64);
  }
  static const int regs[] = {1, 2, 8, 9};
  if (index >= 4) return p.kind = ParamInfo::Stack, p.where = (i32)(index + 1) * 8, put(c, p, v, x64);
  if (v.real) p.kind = ParamInfo::Xmm, p.where = (i32)index, put(c, p, v, x64);  // değişken argümanda ikisine de bakılır
  const u64 b = v.real ? std::bit_cast<u64>(v.d) : v.v;
  c.gpr.push_back({regs[index], b});
}

std::string typeText(const ParamInfo& p) {
  if (!p.type.empty()) return p.type;
  if (p.isFloat) return p.size == 4 ? "float" : "double";
  if (!p.code.empty() && p.code[0] == 'p') return "void*";
  if (!p.code.empty() && p.code[0] == 'h') return "HANDLE";
  const bool u = !p.code.empty() && p.code[0] == 'u';
  return (u ? "unsigned " : "") + std::string(p.size == 1 ? "char" : p.size == 2 ? "short" : p.size == 8 ? "long long" : "int");
}

struct Target {
  u64 va = 0;               // dosyadaki adresi; dışındaysa 0
  int func = -1, import = -1;
  std::string name, api, proto;
  Signature sig;
  bool known = false;       // parametreleri biliniyor
};
// Gövdeden çözülen tipler çağrı imzasındakilerden zengindir: boş kalanlar onlardan dolar
void enrich(const Session& s, u32 f, Target& t) {
  const auto o = s.program->overrides();
  const UserTypes none(s.img->x64);
  const UserTypes& u = o->types ? *o->types : none;
  const TypeScope scope(o->types.get(), s.program->debug.get());
  const UserTypes::Opaque any = [](const std::string&) { return true; };
  std::string e;
  for (auto& v : s.code(f)->vars) {
    if (v.param < 0 || (size_t)v.param >= t.sig.params.size()) continue;
    ParamInfo& p = t.sig.params[(size_t)v.param];
    UserTypes::Type y;
    if ((p.code.empty() || p.code == "pv") && u.parseType(v.type, y, e, any)) p.code = y.code, p.type = v.type;
    if (p.name.empty() && !(v.name.size() > 1 && v.name[0] == 'a' && digits(v.name.substr(1)))) p.name = v.name;  // kullanıcının verdiği ad
  }
  ApiProto a;
  if ((t.sig.retCode.empty() || t.sig.retCode == "pv") && t.sig.retSize && u.parseProto(t.proto, a, e, any)) t.sig.retCode = a.ret.code, t.sig.retType = a.ret.type;
}
bool findTarget(const Session& s, const std::string& w, Target& t, std::string& err) {
  const Program& P = *s.program;
  u64 va = 0;
  auto import = [&](int i) { t.import = i, t.api = s.img->imports[(size_t)i].name, t.sig = s.sigs->forImport((u32)i), t.known = t.sig.known; };
  if (P.find(w, va) && s.img->contains(va)) {
    t.va = va;
    if (const int i = P.importIndex(va); i >= 0) {
      import(i), t.name = t.api;
    } else if (t.func = P.functionIndex(va); t.func >= 0) {
      const Function& f = P.funcs[(size_t)t.func];
      t.name = s.functionName((u32)t.func);
      if (f.thunkImport >= 0) import(f.thunkImport), t.va = s.img->imports[(size_t)f.thunkImport].iat;
      else t.sig = s.sigs->of(va), t.known = true, t.proto = s.protoText((u32)t.func), enrich(s, (u32)t.func, t);
    } else {
      return err = std::format("{:X} adresinde fonksiyon başlamıyor", va), false;
    }
  } else {
    const size_t k = w.find_last_of(".!:");
    t.name = w;
    if (const ApiProto* a = findApi(k == w.npos ? w : w.substr(k + 1))) t.sig = Signatures::forApi(*a, s.img->x64), t.api = a->name, t.known = true;
    else if (k == w.npos && (w.size() < 5 || w.find_first_not_of("0123456789abcdefABCDEFx") != w.npos)) return err = "bulunamadı: " + w, false;  // değilse çalışan bir adres
  }
  if (t.proto.empty() && t.known) {
    t.proto = (t.sig.retType.empty() ? t.sig.retCode == "v" ? "void" : "int" : t.sig.retType) + " " + t.name + "(";
    for (size_t i = 0; i < t.sig.params.size(); i++) t.proto += (i ? ", " : "") + typeText(t.sig.params[i]) + (t.sig.params[i].name.empty() ? "" : " " + t.sig.params[i].name);
    t.proto += t.sig.varargs ? ", ...)" : ")";
  }
  return true;
}

// Go'da bir metin iki, dilim üç parametre yeri kaplar: tek değer hepsini doldurur. Dönen: ilk parametre, kaç parçası
std::vector<std::pair<size_t, size_t>> slotsOf(const std::vector<ParamInfo>& p) {
  std::vector<std::pair<size_t, size_t>> v;
  for (size_t i = 0, n; i < p.size(); i += n) {
    n = 1;
    if (p[i].parts > 1 && !p[i].part)
      while (i + n < p.size() && p[i + n].no == p[i].no) n++;
    v.push_back({i, n});
  }
  return v;
}
bool fixedCount(const Signature& g) { return !g.varargs && (g.known || g.user || g.exact || g.conv == 'g'); }

// ---------------------------------------------------------------- sonuç

std::string real(double d, bool narrow) { return narrow ? std::format("{}", (float)d) : std::format("{}", d); }
std::string intText(u64 v, int size, bool sign) {
  if (size > 0 && size < 8) v &= (1ull << size * 8) - 1;
  const i64 x = size <= 0 || size >= 8 ? (i64)v : (i64)(v << (64 - size * 8)) >> (64 - size * 8);
  std::string r = sign ? std::to_string(x) : std::to_string(v);
  if (v > 9) r += std::format(" (0x{:X})", v);
  return r;
}
std::string elemText(const Elem& e, const u8* b) {
  u64 v = 0;
  std::memcpy(&v, b, (size_t)std::min(e.size, 8));
  if (e.real) return e.size == 4 ? std::format("{}", std::bit_cast<float>((u32)v)) : std::format("{}", std::bit_cast<double>(v));
  if (e.ptr) return v ? std::format("0x{:X}", v) : "NULL";
  const i64 x = e.size >= 8 ? (i64)v : (i64)(v << (64 - e.size * 8)) >> (64 - e.size * 8);
  return e.sign ? std::to_string(x) : std::to_string(v);
}

// Boyu bilinen bir yerin başında, sıfırla biten metin: tek harf de olabilir
std::string shortText(std::span<const u8> b) {
  auto good = [](u8 c) { return (c >= 0x20 && c < 0x7F) || c == '\t' || c == '\n' || c == '\r'; };
  std::string t;
  size_t i = 0;
  for (; i + 1 < b.size() && good(b[i]) && !b[i + 1]; i += 2) t += (char)b[i];
  if (t.size() > 1 && i + 1 < b.size() && !b[i] && !b[i + 1]) return "L\"" + cEscape(t) + "\"";
  t.clear();
  for (i = 0; i < b.size() && good(b[i]); i++) t += (char)b[i];
  return !t.empty() && i < b.size() && !b[i] ? "\"" + cEscape(t) + "\"" : std::string();
}
std::string bytesText(std::span<const u8> b, size_t most) {
  std::string h;
  for (size_t i = 0; i < std::min(b.size(), most); i++) h += std::format("{}{:02X}", i ? " " : "", b[i]);
  return "{" + h + (b.size() > most ? " …}" : "}");
}
// Tipi bilinen göstergenin gösterdiği: metin, yoksa ilk değer
std::string pointee(const Session& s, Debugger& D, const std::string& code, u64 at) {
  const Elem e = elemOf(code, s.img->x64);
  if (!e.size || !at) return {};
  const auto b = D.read(at, (size_t)std::min<u64>(256, 0x1000 - (at & 0xFFF)));
  if (b.size() < (size_t)e.size) return {};
  if (e.size <= 2) {
    std::string t = quotedText(b);
    if (t.empty()) t = shortText(b);
    if (!t.empty() && (t[0] == 'L') == (e.size == 2)) return clip(t, 1000);
    if (e.size == 1) return bytesText(b, 16);
  }
  return elemText(e, b.data());
}

// Çağrıdan sonra içeriği değişen yerin yeni hâli
std::string placeText(const Session& s, Debugger& D, const DebugCall::Place& p, const std::vector<u8>& now) {
  const size_t ptr = s.img->x64 ? 8 : 4;
  const Elem e{p.size, p.real, p.sign, p.ptr};
  if ((p.kind == 's' || p.kind == 'S') && now.size() >= 16 + ptr * 2) {  // MSVC'nin std::string'i
    u64 n = 0, room = 0, at = 0;
    const size_t unit = p.kind == 'S' ? 2 : 1;
    std::memcpy(&n, &now[16], ptr), std::memcpy(&room, &now[16 + ptr], ptr), std::memcpy(&at, now.data(), ptr);
    if (n > 1 << 20) return "bozulmuş metin nesnesi";
    std::vector<u8> t = room < 16 / unit ? std::vector<u8>(now.begin(), now.begin() + (ptrdiff_t)std::min<u64>(16, n * unit)) : D.read(at, (size_t)n * unit);
    t.insert(t.end(), 2, 0);
    return unit == 2 ? "L\"" + cEscape(toUtf8(std::wstring((const wchar_t*)t.data()))) + "\"" : "\"" + cEscape(std::string((const char*)t.data())) + "\"";
  }
  if (p.kind == 'n' && e.size && now.size() >= (size_t)e.size) return elemText(e, now.data());
  if (p.kind == 'e' && e.size == 2)
    if (std::string t = quotedText(now); !t.empty() || !(t = shortText(now)).empty())
      if (t[0] == 'L') return clip(t, 1000);
  if ((p.kind == 'd' || p.kind == 'e') && e.size) {
    const size_t all = now.size() / (size_t)e.size;
    size_t n = all;
    if (p.kind == 'e')  // istenen boş yerin dolmamış sonu yazılmaz
      while (n > 1 && std::all_of(&now[(n - 1) * e.size], &now[(n - 1) * e.size] + e.size, [](u8 x) { return !x; })) n--;
    std::string r = "{";
    for (size_t i = 0; i < std::min<size_t>(n, 64); i++) r += (i ? ", " : "") + elemText(e, &now[i * e.size]);
    return r + (n > 64 || n < all ? ", …}" : "}");
  }
  if (const std::string t = quotedText(now); !t.empty()) return clip(t, 1000);
  if (const std::string t = shortText(now); !t.empty()) return t;
  size_t n = now.size();
  while (n > 16 && !now[n - 1]) n--;
  return bytesText({now.data(), n}, 64);
}

std::string resultText(const Session& s, Debugger& D, const DebugCall& c, const DebugCalled& r) {
  const bool x64 = s.img->x64;
  auto reg = [&](size_t i) { return i < r.gpr.size() ? r.gpr[i] : 0; };
  auto low = [&](size_t i) { u64 v = 0; if (i < r.xmm.size()) std::memcpy(&v, r.xmm[i].data(), 8); return v; };
  const char k = returnOf(c.sig, x64);
  auto one = [&](char type, const std::string& code, const std::string& name, int size, u64 v, const std::string& raw) -> std::string {
    if (type == 'f') return std::format("{}", std::bit_cast<float>((u32)v));
    if (type == 'd') return std::format("{}", std::bit_cast<double>(v));
    RunValue x = s.run->value(raw.empty() ? std::format("{:X}", v) : raw, 0, type);
    ParamInfo q;
    q.code = code, q.type = name, q.size = (u8)size;
    std::string t = s.run->show(s, x, &q, c.api, -1);
    if (!x.inside && (digits(t) || (t.size() > 1 && t[0] == '-' && digits(t.substr(1))) || (t.starts_with("0x") && t.find_first_not_of("0123456789ABCDEF", 2) == t.npos)))
      if (code.empty() || !strchr("ph", code[0])) t = intText(v, size, code.empty() || strchr("ic", code[0]));
    if ((type == 'p' || type == '?') && t[0] != '"' && !t.starts_with("L\""))
      if (const std::string in = pointee(s, D, code, v); !in.empty()) t = (x.inside ? t : std::format("0x{:X}", v)) + " -> " + in;
    return t;
  };
  if (k == 'v') return std::string(" döndü (dönüş değeri yok") + (reg(0) ? std::format("; {} = 0x{:X})", x64 ? "rax" : "eax", reg(0)) : ")");
  if (k == 'g') {  // Go metni: adres ve uzunluk
    const auto b = D.read(reg(0), (size_t)std::min<u64>(reg(3), 4096));
    return " = \"" + cEscape(std::string(b.begin(), b.end())) + "\"";
  }
  std::string t;
  if (k == 'm') {
    std::string all;
    if (!r.xmm.empty())
      for (const u8 x : r.xmm[0]) all += std::format("{:02X}", x);
    t = one('m', c.sig.retCode, c.sig.retType, 16, 0, "0;b;" + all);
  } else if (k == 'f' || k == 'd' || k == 'x' || k == 'y') {
    const bool narrow = c.sig.retSize == 4;
    if (!x64 && k != 'x' && k != 'y') t = r.st0 ? real(*r.st0, narrow) : "yok (st0 boş)";
    else t = one(narrow ? 'f' : 'd', "", "", 0, low(0), "");
  } else if (k == 'q' && !x64) {
    t = intText((reg(2) << 32) | (u32)reg(0), 8, !c.sig.retCode.starts_with('u'));
  } else {
    t = one(k, c.sig.retCode, c.sig.retType, c.sig.retSize, reg(0), r.value);
  }
  for (auto& m : c.sig.more) t += ", " + (m.isFloat ? one(m.size == 4 ? 'f' : 'd', "", "", 0, low(m.where), "") : one('?', m.code, m.type, m.size, reg(m.where), ""));
  return " = " + t;
}

}  // namespace

std::string faultText(u64 code, u64 a, u64 b) {
  std::string t;
  switch ((u32)code) {
    case 0xC0000005: t = std::format("bellek hatası: {:X} adresi {}", b, a == 1 ? "yazılamadı" : a == 8 ? "çalıştırılamadı" : "okunamadı"); break;
    case 0xC0000094: t = "tam sayı sıfıra bölündü"; break;
    case 0xC0000095: t = "bölmenin sonucu sığmadı"; break;
    case 0xC000008E: t = "ondalık sayı sıfıra bölündü"; break;
    case 0xC00000FD: t = "yığın taştı"; break;
    case 0xC000001D: t = "geçersiz komut"; break;
    case 0xC0000096: t = "ayrıcalıklı komut"; break;
    case 0xC0000409: t = "program kendini durdurdu (__fastfail)"; break;
    case 0xC0000374: t = "ayrılan bellek (heap) bozulmuş"; break;
    case 0xC0000008: t = "geçersiz tutamaç"; break;
    case 0xC0000417: t = "C kitaplığına geçersiz parametre verildi"; break;
    case 0x80000003: t = "durma komutu (int3)"; break;
    case 0xE06D7363: t = "C++ istisnası (throw)"; break;
    case 0xE0434352: t = ".NET istisnası"; break;
    default: t = resultName((u32)code); break;
  }
  return std::format("{:X}", code) + (t.empty() ? "" : " " + t);
}

std::string liveName(const Session& s, Debugger& D, u64 at) {
  const Program& P = *s.program;
  if (const u64 va = D.data().toFile(at)) {
    const int f = P.functionContaining(va);
    return std::format("{:X} {}", va, f < 0 ? P.label(va) : s.functionName((u32)f) + (va == P.funcs[(size_t)f].va ? "" : std::format("+0x{:X}", va - P.funcs[(size_t)f].va)));
  }
  const std::string n = D.addressName(at);
  return std::format("{:X}{}", at, n.empty() ? "" : " " + n);
}

std::string callText(const Session& s, Debugger& D, bool brief) {
  const DebugCall c = D.lastCall();
  const DebugCalled r = D.called();
  if (c.title.empty()) return {};
  std::string t = c.title;
  if (r.kind == DebugCalled::None) {
    if (D.alive()) return t + ": daha bitmedi\n";
    const auto e = D.exitCode();
    return t + ": geri dönmedi, program kapandı" + (e ? std::format(" (çıkış kodu {})", *e > 0xFFFF ? std::format("0x{:X}", *e) : std::to_string(*e)) : "") + "\n";
  }
  if (r.kind == DebugCalled::Returned) t += resultText(s, D, c, r);
  if (r.kind == DebugCalled::Fault) {
    // Hata Windows'un ya da C kitaplığının içinde çıktıysa asıl aranan, programın kendi kodunda oraya gidilen yerdir
    std::string own;
    for (const u64 a : r.from) {
      const u64 va = D.data().toFile(a);
      const int f = s.program->functionContaining(va - 1);  // geri dönmeyen çağrı fonksiyonun son komutu olabilir
      if (!va || f < 0 || s.program->funcs[(size_t)f].library || s.program->funcs[(size_t)f].noreturn) continue;
      own = std::format("{:X} {}+0x{:X}", va, s.functionName((u32)f), va - s.program->funcs[(size_t)f].va);
      break;
    }
    const bool thrown = (u32)r.code == 0xE06D7363 && !own.empty();
    t += ": yarıda kesildi, " + faultText(r.code, r.a, r.b) + "  [" + (own.empty() ? "" : own + (thrown ? "" : " içinden, ")) + (thrown ? "" : liveName(s, D, r.at)) + "]";
  }
  if (r.kind == DebugCalled::Ended) t += ": geri dönmedi, iş parçacığını kapattı";
  if (r.kind == DebugCalled::Dropped) t += ": vazgeçildi; o sırada " + liveName(s, D, r.at) + (r.waits ? " içinde bekliyordu, bekleyişi bitince iş parçacığı eski yerine döner" : " adresindeydi");
  if (!brief) t += "\n";
  if (D.paused())
    for (auto& p : c.places)
      if (const auto now = D.read(p.at, p.was.size()); now.size() == p.was.size() && now != p.was) t += (brief ? "   " : "  ") + p.name + " -> " + placeText(s, D, p, now) + (brief ? "" : "\n");
  if (brief) return t + "\n";
  size_t n = 0;
  for (auto& e : s.run->events(c.events)) {
    if (e.kind != RunEvent::Call || e.tid != r.tid) continue;
    const auto v = s.run->callsAt(e.at);
    if (e.sample >= v.size() || ++n > 15) continue;
    t += (n == 1 ? "  içinde çağrılanlar:\n" : "") + std::string("    ") + clip(s.run->showCall(s, e.at, v[e.sample]), 200) + "\n";
  }
  if (n > 15) t += std::format("    ... {} çağrı daha\n", n - 15);
  if (r.kind == DebugCalled::Returned && r.error) t += std::format("  GetLastError: {} {}\n", r.error, errorText(r.error));
  return t;
}

bool callShape(const Session& s, const std::string& target, CallShape& c, std::string& err) {
  Target t;
  if (!findTarget(s, target, t, err)) return false;
  c = {t.name, t.proto, {}, !t.known || t.sig.varargs};
  for (auto& [i, n] : slotsOf(t.sig.params)) {
    const ParamInfo& p = t.sig.params[i];
    const Elem e = elemOf(p.code, s.img->x64, p.type);
    CallShape::Field f{p.name, typeText(p), "", 0};
    f.text = p.code == "pc1" || e.size == 2 || has(p.type, "string") || has(p.type, "UNICODE_STRING") ? 't' : e.size == 1 || p.code == "pv" ? 'b' : 0;
    if (has(p.type, "__m128")) f.text = 0;
    f.hint = has(p.type, "__m128") ? (e.size == 8 ? "{1.5, 2}" : e.real ? "{1, 2, 3, 4}" : "{1, 2, 3, 4} ya da {01 02 …}")
             : f.text == 't'     ? "merhaba"
             : p.isFloat         ? "2.5"
             : e.ptr             ? "{\"a\", \"b\"} ya da [8]"
             : e.size == 1       ? "metin, {01 02 FF} ya da [64]"
             : e.real            ? "{1.5, 2} ya da [8]"
             : e.size            ? "&5, {5, 3, 9} ya da [64]"
             : p.code == "pf"    ? "bir fonksiyonun adı"
             : p.code[0] == 'p'  ? "{01 02 FF}, [64] ya da bir ad"
             : p.code[0] == 'h'  ? "0x1F4"
             : p.size > (s.img->x64 ? 8 : 4) && p.code[0] == 'z' ? "{01 02 FF}"
                                 : "5 ya da 0x1F";
    c.fields.push_back(std::move(f));
  }
  return true;
}

bool callCommand(Session& s, std::string a, std::string& out, bool& stopped) {
  using clock = std::chrono::steady_clock;
  Debugger& D = s.debugger();
  const bool x64 = s.img->x64;
  std::string err;
  auto fail = [&](const std::string& e) { return out = e, false; };
  auto wait = [&](long long ms) {
    const auto end = clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - clock::now()).count();
      if (D.wait((int)std::clamp<long long>(left, 0, 200))) return true;
      if (left <= 0 || s.interrupt) return false;
    }
  };

  // Seçenekler, fonksiyon, değerler
  int limit = 10000;
  bool inside = false, fresh = false;
  a = trim(a);
  for (;;) {
    const size_t e = a.find_first_of(" \t");
    const std::string w = a.substr(0, e);
    if (w == "gir") inside = true;
    else if (w == "yeni") fresh = true;
    else if (w.size() > 2 && w.ends_with("sn") && digits(w.substr(0, w.size() - 2))) limit = std::clamp(atoi(w.c_str()), 1, 3600) * 1000;
    else break;
    if (e == a.npos) return fail("fonksiyon gerekli: cagir topla(3, 4)");
    a = trim(a.substr(e));
  }
  if (a.empty()) return fail("fonksiyon gerekli: cagir topla(3, 4)");
  std::string name = a, rest;
  bool paren = false;
  if (a.back() == ')')  // adında boşluk ya da ayraç olan C++ fonksiyonları: ayraçtan öncesi bilinen bir adsa orada biter
    for (size_t k = a.find('('), first = k; k != a.npos; k = a.find('(', k + 1)) {
      const std::string w = trim(a.substr(0, k));
      u64 va = 0;
      const bool known = s.program->find(w, va);
      if (w.empty() || (!known && (k != first || w.find_first_of(" \t\"") != w.npos))) continue;
      name = w, rest = a.substr(k + 1, a.size() - k - 2), paren = true;
      if (known) break;
    }
  if (const size_t e = a.find_first_of(" \t"); !paren && e != a.npos) name = a.substr(0, e), rest = trim(a.substr(e));
  Target t;
  if (!findTarget(s, name, t, err)) return fail(err);
  const auto texts = splitValues(rest, !paren);
  const auto& params = t.sig.params;

  const auto slots = slotsOf(params);
  if (t.known && texts.size() < slots.size()) return fail(std::format("{} değer gerekli: {}", slots.size(), t.proto));
  if (t.known && texts.size() > slots.size() && fixedCount(t.sig)) return fail(slots.empty() ? "bu fonksiyon değer almaz: " + t.proto : std::format("yalnız {} değer alır: {}", slots.size(), t.proto));

  // Program durmuyorsa başlatılır: çalıştırılabilir dosya main'in başına, DLL yüklendiği yere kadar
  if (D.state() == Debugger::State::Running || D.state() == Debugger::State::Starting) return fail("program çalışıyor; önce dur");
  std::string note;
  if (!D.alive()) {
    RunOptions o;
    if (s.prepareRun) s.prepareRun(o);
    o.stopAtEntry = o.aside = true, o.pid = 0, o.host.clear();
    if (s.img->dll) o.call = L"*dur", o.args.clear();
    if (!D.start(s, o, err)) return fail(err);
    auto died = [&] {
      std::string why;
      for (auto& e : s.run->events())
        if (e.kind == RunEvent::Debug && e.text.starts_with("nester: yuklenemedi ")) why = ": " + e.text.substr(20);
      while (!why.empty() && isspace((u8)why.back())) why.pop_back();
      D.stop();
      return fail(s.img->dll ? "DLL yüklenemedi" + why : "program çağrıya sıra gelmeden bitti");
    };
    if (!wait(20000)) return D.stop(), fail("program giriş noktasına gelmedi");
    if (!D.alive()) return died();
    const u64 to = s.img->dll ? D.evaluate("nester_hazir").value_or(0) : s.program->mainVa ? D.data().toLive(s.program->mainVa) : 0;
    for (int i = 0; to && D.where().at != to; i++) {
      if (i > 20 || !D.runTo(to, err)) return D.stop(), fail(err.empty() ? "program main'e gelmedi" : err);
      if (!wait(20000)) return D.stop(), fail("program 20 saniyede main'e gelmedi");
      if (!D.alive()) return died();
    }
    note = s.img->dll ? "DLL yüklendi ve duruyor" : to ? "Program main'in başında duruyor" : "main bulunamadı, program giriş noktasında duruyor (C kitaplığı daha hazır değil)";
    note += "; sonraki çağrılar hemen yapılır, bitir kapatır.\n";
  }
  u64 fn = 0;
  if (t.va) {
    fn = D.data().toLive(t.va);
    if (!fn) return fail(s.img->dll ? "DLL daha yüklenmedi; bitir de, sonra yeniden çağır" : "dosya daha yüklenmedi");
    if (t.import >= 0) {
      const auto b = D.read(fn, x64 ? 8 : 4);
      fn = 0;
      std::memcpy(&fn, b.data(), b.size());
    }
  } else {
    fn = D.evaluate(name, &s).value_or(0);
  }
  if (!fn) return fail("bulunamadı: " + name);

  // Değerler programa yazılır
  Maker M{s, D};
  std::vector<Value> values(texts.size());
  size_t calls = 1;
  for (size_t i = 0; i < texts.size(); i++) {
    const ParamInfo* p = i < slots.size() ? &params[slots[i].first] : nullptr;
    if (!M.make(texts[i], p, values[i]) || !M.place(values[i])) return fail(M.err);
    if (auto& r = values[i].range) {
      const u64 n = (u64)(r->second - r->first) + 1;
      if (n > kMostCalls || calls * n > kMostCalls) return fail(std::format("en çok {} çağrı yapılır", kMostCalls));
      calls *= (size_t)n;
    }
  }

  DebugCall base;
  base.fn = fn, base.sig = t.sig, base.api = t.api, base.inside = inside, base.fresh = fresh, base.quiet = calls > 1;
  for (size_t i = 0; i < values.size(); i++) {
    const ParamInfo* p = i < slots.size() ? &params[slots[i].first] : nullptr;
    const Value& v = values[i];
    if (v.at) base.places.push_back({p && !p->name.empty() ? p->name : std::format("{}. değer", i + 1), v.at, v.data, v.kind, v.elem.size, v.elem.real, v.elem.sign, v.elem.ptr});
  }
  for (size_t k = 0; k < calls; k++) {
    DebugCall c = base;
    std::string title = t.name + "(";
    size_t left = k, period = calls;
    for (size_t i = 0; i < values.size(); i++) {
      Value v = values[i];
      if (v.range) {
        period /= (size_t)(v.range->second - v.range->first) + 1;
        v.v = (u64)(v.range->first + (i64)(left / period)), v.d = (double)(i64)v.v, left %= period;
        v.text = std::to_string((i64)v.v);
      }
      const bool named = i < slots.size() && !params[slots[i].first].name.empty();
      title += (i ? ", " : "") + (named ? params[slots[i].first].name + " = " : std::string()) + clip(v.text, 80);
      if (i >= slots.size()) { putNext(c, params.size() + (i - slots.size()), v, x64); continue; }
      put(c, params[slots[i].first], v, x64);
      for (size_t j = 1; j < slots[i].second; j++) {
        Value n;
        n.v = v.count;
        put(c, params[slots[i].first + j], n, x64);
      }
    }
    if (x64 && t.sig.conv != 'g' && c.stack.size() < 4) c.stack.resize(4);
    if (k)  // önceki çağrı bu yerleri değiştirmiş olabilir
      for (auto& v : values)
        if (!M.place(v)) return fail(out + M.err);
    c.title = title + ")", c.events = s.run->eventCount();
    if (!D.call(c, err)) return fail(out + err);

    // Öteki iş parçacıkları kısa bir süre bekletilir: fonksiyon onlardan birini bekliyorsa bırakılırlar
    const auto t0 = clock::now();
    bool free = false, done = false;
    for (;;) {
      const long long gone = std::chrono::duration_cast<std::chrono::milliseconds>(clock::now() - t0).count();
      if ((done = D.wait((int)std::clamp<long long>(limit - gone, 0, free ? 200 : 100)))) break;
      if (!free && gone >= 1500) D.releaseThreads(), free = true;
      if (gone >= limit || s.interrupt || D.called().kind == DebugCalled::Ended) break;
    }
    const bool timeUp = !done;
    if (timeUp) {
      D.pause(err), D.wait(8000);
      if (D.paused() && D.called().kind == DebugCalled::None && !D.dropCall(err)) return fail(out + err);
      if (!D.paused() && D.alive()) return fail(out + c.title + ": bitmedi ve program duraklatılamadı");
    }
    const DebugCalled::Kind kind = D.called().kind;
    if (timeUp && kind == DebugCalled::Dropped && !s.interrupt) out += std::format("{} saniyede dönmedi.\n", limit / 1000);
    if (D.paused() && kind == DebugCalled::None) {
      out += c.title + (inside && D.where().at == fn ? ": fonksiyonun ilk komutunda duruyor.\n" : ": fonksiyonun içinde durdu.\n") + "devam ile sürer, dönünce sonucu yazılır; cagir-birak vazgeçer.\n";
      return stopped = true;
    }
    out += callText(s, D, calls > 1);
    if (!D.alive() || timeUp || kind == DebugCalled::Ended) break;
  }
  if (D.alive()) out += note;
  return true;
}

}  // namespace nester
