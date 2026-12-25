// Neşter - MSVC'nin süslü C++ adlarından imza: "?topla@Hesap@@QEAAHHN@Z" -> int topla(Hesap* this, int, double)
// Ad, parametrelerin ve sonucun tipini taşır; DLL'lerin C++ fonksiyonlarında ve nesne dosyalarında tahmine gerek bırakmaz.
#include <windows.h>

#include <dbghelp.h>

#include "ir.h"
#include "nester/api.h"
#include "nester/pe.h"

namespace nester {
namespace {

void drop(std::string& s, std::string_view w) {
  for (size_t k; (k = s.find(w)) != s.npos;) s.erase(k, w.size());
}
void trim(std::string& s) {
  while (!s.empty() && s.back() == ' ') s.pop_back();
  while (!s.empty() && s[0] == ' ') s.erase(0, 1);
}

// Yazılışı bilinen tipler. Yapının boyu adından anlaşılmaz: code boş kalır
bool typeOf(std::string t, ApiParam& p) {
  trim(t);
  if (t.empty()) return false;
  if (t.find("(__") != t.npos || t.find("(*") != t.npos || t.find("(&") != t.npos) return p.code = t.find("(__") != t.npos ? "pf" : "pv", p.type = "void*", true;  // fonksiyon ya da dizi göstericisi
  std::string stars;
  bool fixed = false;
  auto ends = [&](std::string_view w) { return t.size() > w.size() && t.ends_with(w) ? (t.resize(t.size() - w.size()), trim(t), true) : false; };
  for (;;) {
    if (t.back() == '*' || t.back() == '&') {
      if (!(t.back() == '&' && !stars.empty() && stars.back() == '&')) stars += t.back() == '&' ? '&' : '*';
      t.pop_back(), trim(t), fixed = false;
      if (t.empty()) return false;
    } else if (ends(" const")) {
      fixed = true;
    } else if (!ends(" volatile")) {
      break;
    }
  }
  if (t.starts_with("const ")) t.erase(0, 6), fixed = true;
  const bool en = t.starts_with("enum "), agg = t.starts_with("class ") || t.starts_with("struct ") || t.starts_with("union ");
  for (const char* w : {"class ", "struct ", "union ", "enum "}) drop(t, w);
  static const std::unordered_map<std::string_view, const char*> plain = {
      {"void", "v"}, {"bool", "b1"}, {"char", "c1"}, {"signed char", "i1"}, {"unsigned char", "u1"}, {"wchar_t", "w2"}, {"char16_t", "w2"}, {"char8_t", "c1"}, {"char32_t", "u4"},
      {"short", "i2"}, {"unsigned short", "u2"}, {"int", "i4"}, {"unsigned int", "u4"}, {"long", "i4"}, {"unsigned long", "u4"}, {"__int64", "i8"}, {"unsigned __int64", "u8"},
      {"float", "f4"}, {"double", "f8"}, {"long double", "f8"}, {"__m128", "z16"}, {"__m128d", "z16"}, {"__m128i", "z16"}};
  const auto it = plain.find(t);
  std::string code = it != plain.end() ? it->second : en ? "i4" : agg ? "z" : "";
  if (code.empty()) return false;
  if (it == plain.end()) t = prettyName(t);
  if (stars.empty()) return p.code = code == "z" ? "" : code, p.type = t, true;
  p.code = std::string(stars.size(), 'p') + code, p.type = (fixed ? "const " : "") + t + std::string(stars.size(), '*');
  return true;
}

// Virgülle ayrılmış parametreler; ayraçların içindekiler bölünmez
std::vector<std::string> pieces(std::string_view s) {
  std::vector<std::string> v;
  int d = 0;
  size_t from = 0;
  for (size_t i = 0; i <= s.size(); i++) {
    if (i < s.size()) d += s[i] == '(' || s[i] == '<' || s[i] == '[', d -= s[i] == ')' || s[i] == '>' || s[i] == ']';
    if (i == s.size() || (s[i] == ',' && !d)) v.emplace_back(s.substr(from, i - from)), from = i + 1;
  }
  return v;
}

bool build(std::string s, bool x64, ApiProto& a) {
  drop(s, " __ptr64"), drop(s, " __restrict"), drop(s, " __unaligned"), drop(s, "`anonymous namespace'::");
  if (s.find('`') != s.npos) return false;  // derleyicinin kendi ürettikleri: sanal tablo, köprü
  bool member = false, fixed = false;
  for (const char* w : {"public: ", "protected: ", "private: "})
    if (s.starts_with(w)) s.erase(0, strlen(w)), member = true;
  if (s.starts_with("static ")) s.erase(0, 7), fixed = true;
  if (s.starts_with("virtual ")) s.erase(0, 8);
  // Parametreler: sondaki ayraç ve eşi
  const size_t close = s.rfind(')');
  if (close == s.npos) return false;
  size_t open = close;
  for (int d = 0;; open--) {
    d += s[open] == ')', d -= s[open] == '(';
    if (!d) break;
    if (!open) return false;
  }
  const std::string args = s.substr(open + 1, close - open - 1);
  s.resize(open);
  static const std::pair<const char*, char> convs[] = {{"__cdecl ", 'c'}, {"__thiscall ", 't'}, {"__stdcall ", 's'}, {"__fastcall ", 'f'}, {"__vectorcall ", 'x'}};
  size_t k = s.npos;
  for (auto& [w, c] : convs)
    if (const size_t q = s.find(w); q != s.npos && q < k && (!q || s[q - 1] == ' ')) k = q, a.conv = c;
  if (k == s.npos || s.find("(__") < k) return false;
  std::string ret = s.substr(0, k), full = s.substr(k);
  full.erase(0, full.find(' ') + 1), trim(ret);
  for (const char* w : {"class ", "struct ", "union ", "enum "}) drop(full, w);  // sınıf adları RTTI'dakilerle aynı yazılır
  full = prettyName(full);
  // Sınıfın adı: son "::" öncesi; şablon ayraçlarının içindekiler sayılmaz
  size_t cut = full.npos;
  for (size_t i = 0, d = 0; i + 1 < full.size(); i++) {
    if (full.compare(i, 8, "operator") == 0) break;
    d += full[i] == '<', d -= full[i] == '>' && d;
    if (!d && full[i] == ':' && full[i + 1] == ':') cut = i, i++;
  }
  const std::string cls = cut == full.npos ? "" : full.substr(0, cut), last = cut == full.npos ? full : full.substr(cut + 2);
  a.name = full;
  const bool own = member && !fixed;
  if (member && cls.empty()) return false;
  if (own) a.params.push_back({"pz", cls + "*", "this"});
  std::string shortCls = cls.substr(0, cls.find('<'));
  if (const size_t q = shortCls.rfind("::"); q != shortCls.npos) shortCls.erase(0, q + 2);
  if (ret.empty()) {
    if (!own) return false;
    if (last[0] == '~') a.ret.code = "v";
    else if (last.substr(0, last.find('<')) == shortCls) a.ret = {"pz", cls + "*", ""};  // kurucu nesnenin adresini döndürür
    else return false;  // tip dönüşümü: "operator int"
  } else {
    if (!typeOf(ret, a.ret)) return false;
    if (const bool vec = isVector(a.ret.code, a.ret.type); a.ret.code.empty() || (vec && own && a.conv != 'x')) {
      // Yapı döndürülüyor: metotlar ve std sınıfları çağıranın verdiği yere yazar. Ötekilerde küçük yapı yazmaçta dönebilir
      if (!own && !a.ret.type.starts_with("std::")) return false;
      a.ret.code = vec ? "pz16" : "pz", a.ret.type += "*";
      a.params.push_back({a.ret.code, a.ret.type, "sonuc"});
    }
  }
  for (std::string& t : pieces(args)) {
    trim(t);
    if (t == "void" || t.empty()) break;
    if (t == "...") {
      a.conv = 'v';
      break;
    }
    ApiParam p;
    if (!typeOf(t, p)) return false;
    if (p.code.empty()) {
      if (!x64) return false;  // yığında kaç bayt tuttuğu bilinmiyor
      if (p.type.starts_with("std::")) p.code = "pz", p.type += "*";
      else p.type.clear();  // yazmaçta kendisi de adresi de olabilir
    }
    a.params.push_back(std::move(p));
  }
  return a.params.size() < 64;
}

}  // namespace

const ApiProto* protoOfName(const std::string& n, bool x64) {
  if (n.size() < 6 || n[0] != '?' || n[1] == '?' && (n[2] == '_' || n[2] == '@')) return nullptr;
  static std::mutex m;
  static std::unordered_map<std::string, std::unique_ptr<ApiProto>> seen[2];
  std::lock_guard l(m);
  const auto [it, fresh] = seen[x64].try_emplace(n);
  if (fresh)
    if (const std::string s = undecorate(n); !s.empty())
      if (ApiProto a; build(s, x64, a)) it->second = std::make_unique<ApiProto>(std::move(a));
  return it->second.get();
}

i32 stackBytes(const Import& m) {
  if (const ApiProto* a = findApi(m.name)) return (i32)Signatures::forApi(*a, false).pops;
  if (const ApiProto* a = protoOfName(m.name, false)) return (i32)Signatures::fromProto(*a, false, {}).pops;
  if (m.pops >= 0) return m.pops;
  // "_ad@12"
  const size_t k = m.name.rfind('@');
  return m.name.size() > 3 && m.name[0] == '_' && k != m.name.npos && k > 1 && m.name[k - 1] != '@' && m.name.find_first_not_of("0123456789", k + 1) == m.name.npos && k + 1 < m.name.size() ? atoi(m.name.c_str() + k + 1) : -1;
}

}  // namespace nester
