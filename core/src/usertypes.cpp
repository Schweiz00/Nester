// Kullanıcı tiplerinin C ayrıştırıcısı ve yerleşimi (MSVC kuralları).
#include "nester/usertypes.h"
#include "nester/debuginfo.h"

namespace nester {

const char* typeKindName(TypeDef::Kind k) {
  static const char* const n[] = {"yapı", "birleşim", "numaralandırma", "başka ad", "fonksiyon tipi", "sabit"};
  return n[(size_t)k];
}

namespace {

struct Fail {
  int line;
  std::string text;
};

struct Token {
  enum K : u8 { End, Id, Num, Str, Punct } k = End;
  std::string s;
  u64 v = 0;
  int line = 1;
  size_t pos = 0, end = 0;  // kaynaktaki yeri
};

// Taban tip: kod, C'de yazıldığı ad (bizim çıktının kendi adını kullanacağı temel tiplerde boş)
struct Base {
  const char* code;
  const char* name;
};
const std::unordered_map<std::string, Base>& basics() {
  static const std::unordered_map<std::string, Base> m = {
      {"int8_t", {"i1", ""}}, {"uint8_t", {"u1", ""}}, {"int16_t", {"i2", ""}}, {"uint16_t", {"u2", ""}}, {"int32_t", {"i4", ""}}, {"uint32_t", {"u4", ""}}, {"int64_t", {"i8", ""}}, {"uint64_t", {"u8", ""}},
      {"size_t", {"un", "size_t"}}, {"ssize_t", {"in", "ssize_t"}}, {"intptr_t", {"in", "intptr_t"}}, {"uintptr_t", {"un", "uintptr_t"}}, {"ptrdiff_t", {"in", "ptrdiff_t"}},
      {"wchar_t", {"w2", ""}}, {"char16_t", {"w2", ""}}, {"char8_t", {"c1", ""}}, {"bool", {"b1", ""}}, {"_Bool", {"b1", ""}},
      {"u8", {"u1", ""}}, {"u16", {"u2", ""}}, {"u32", {"u4", ""}}, {"u64", {"u8", ""}}, {"i8", {"i1", ""}}, {"i16", {"i2", ""}}, {"i32", {"i4", ""}}, {"i64", {"i8", ""}}, {"f32", {"f4", ""}}, {"f64", {"f8", ""}},
      {"BYTE", {"u1", "BYTE"}}, {"WORD", {"u2", "WORD"}}, {"DWORD", {"u4", "DWORD"}}, {"QWORD", {"u8", "QWORD"}}, {"BOOL", {"b4", "BOOL"}}, {"CHAR", {"c1", ""}}, {"WCHAR", {"w2", ""}}, {"TCHAR", {"w2", ""}},
      {"UCHAR", {"u1", "UCHAR"}}, {"USHORT", {"u2", "USHORT"}}, {"SHORT", {"i2", "SHORT"}}, {"INT", {"i4", ""}}, {"UINT", {"u4", "UINT"}}, {"LONG", {"i4", "LONG"}}, {"ULONG", {"u4", "ULONG"}},
      {"LONGLONG", {"i8", "LONGLONG"}}, {"ULONGLONG", {"u8", "ULONGLONG"}}, {"DWORD64", {"u8", "DWORD64"}}, {"ULONG64", {"u8", "ULONG64"}}, {"LONG64", {"i8", "LONG64"}}, {"INT64", {"i8", "INT64"}}, {"UINT64", {"u8", "UINT64"}},
      {"FLOAT", {"f4", ""}}, {"DOUBLE", {"f8", ""}}, {"HANDLE", {"h", "HANDLE"}}, {"PVOID", {"pv", "PVOID"}}, {"LPVOID", {"pv", "LPVOID"}}, {"LPCVOID", {"pv", "LPCVOID"}}, {"va_list", {"pc1", "va_list"}},
      {"ULONG_PTR", {"un", "ULONG_PTR"}}, {"LONG_PTR", {"in", "LONG_PTR"}}, {"DWORD_PTR", {"un", "DWORD_PTR"}}, {"INT_PTR", {"in", "INT_PTR"}}, {"UINT_PTR", {"un", "UINT_PTR"}}, {"SIZE_T", {"un", "SIZE_T"}},
      {"BOOLEAN", {"u1", "BOOLEAN"}}, {"HRESULT", {"i4", "HRESULT"}}, {"NTSTATUS", {"i4", "NTSTATUS"}}, {"__m128", {"z16", "__m128"}}, {"__m128i", {"z16", "__m128i"}}, {"__m128d", {"z16", "__m128d"}},
      {"FILE", {"z", "FILE"}},
  };
  return m;
}
// Anlamı değiştirmeyen sözcükler
bool noise(const std::string& s) {
  static const std::unordered_set<std::string> w = {"const", "volatile", "register", "extern", "static", "inline", "__inline", "__forceinline", "restrict", "__restrict", "__unaligned", "__ptr64", "__ptr32", "__w64", "IN", "OUT", "OPTIONAL",
                                                    "CONST", "FAR", "NEAR", "far", "near", "UNALIGNED", "constexpr", "virtual", "explicit", "friend", "EXTERN_C", "DECLSPEC_IMPORT", "WINBASEAPI", "WINUSERAPI", "typename"};
  return w.count(s) || (s.size() > 3 && s[0] == '_' && s.back() == '_' && isupper((u8)s[1]));  // _In_, _Out_opt_
}
char convOf(const std::string& s) {
  static const std::unordered_map<std::string, char> m = {{"__stdcall", 's'}, {"WINAPI", 's'}, {"CALLBACK", 's'}, {"APIENTRY", 's'}, {"NTAPI", 's'}, {"WSAAPI", 's'}, {"PASCAL", 's'}, {"STDMETHODCALLTYPE", 's'}, {"_stdcall", 's'},
                                                          {"__cdecl", 'c'}, {"WINAPIV", 'c'}, {"CDECL", 'c'}, {"_cdecl", 'c'}, {"__thiscall", 't'}, {"__fastcall", 'f'}, {"_fastcall", 'f'}, {"__vectorcall", 'x'}};
  auto it = m.find(s);
  return it == m.end() ? 0 : it->second;
}

struct Ty {
  enum K : u8 { Void, Prim, Struct, Enum, Ptr, Array, Func } k = Void;
  std::string code, name;  // Prim: kod ve ad; Struct / Enum: ad; Ptr: başka adı (PHESAP)
  bool cnst = false;
  int to = -1;
  u32 count = 0;
  u32 size = 0, align = 1;
  bool complete = true;
  std::vector<int> params;
  std::vector<std::string> pnames;
  bool varargs = false;
  char conv = 0;
};

struct Aggregate {
  ApiStruct s;
  u32 align = 1;
  bool complete = false, isUnion = false, sdk = false;
};

struct World {
  bool x64 = true;
  std::vector<Ty> t;
  std::unordered_map<std::string, int> names;                      // typedef ve etiket -> tip
  std::map<std::string, std::unique_ptr<Aggregate>> structs;       // ada göre
  std::map<std::string, UserTypes::Values> enums;
  std::unordered_map<std::string, u64> constants;                  // enum üyeleri ve #define
  std::unordered_map<std::string, std::vector<Token>> macros;      // tek sözcüklük olmayan #define'lar
  std::map<std::string, std::unique_ptr<ApiProto>> callbacks;

  int add(Ty x) { return t.push_back(std::move(x)), (int)t.size() - 1; }
  int prim(const std::string& code, const std::string& name = {}) {
    Ty x;
    x.k = code == "v" ? Ty::Void : Ty::Prim, x.code = code, x.name = name;
    x.size = (u32)ApiParam::sizeOfCode(code, x64), x.align = std::max(1u, std::min(x.size, 16u));
    return add(x);
  }
  int declare(const std::string& tag) {
    if (auto it = names.find(tag); it != names.end() && t[(size_t)it->second].k == Ty::Struct) return it->second;
    if (!structs.count(tag)) structs[tag] = std::make_unique<Aggregate>(), structs[tag]->s.name = tag;
    Ty x;
    x.k = Ty::Struct, x.name = tag, x.complete = false;
    return names[tag] = add(x);
  }
  int pointer(int to) {
    Ty x;
    x.k = Ty::Ptr, x.to = to, x.size = x.align = x64 ? 8 : 4;
    return add(x);
  }
};

const ApiStruct* sdkStruct(const std::string& n) {
  const TypeScope off(nullptr);
  return findStruct(n);
}

class Parser {
  World& W;
  std::vector<Token> tk_;
  size_t at_ = 0;
  const UserTypes::Opaque* opaque_;

 public:
  struct Made {
    std::vector<std::string> names;
    TypeDef::Kind kind = TypeDef::Struct;
    size_t from = 0, to = 0;  // kaynaktaki yeri
  };
  std::vector<Made> made;
  int pack = 0;

  Parser(World& w, std::string_view src, const UserTypes::Opaque* o) : W(w), opaque_(o) { scan(src); }

  // ---------------------------------------------------------------- sözcükler
  [[noreturn]] void fail(const std::string& s) const { throw Fail{tk_.empty() ? 1 : tk_[std::min(at_, tk_.size() - 1)].line, s}; }
  static bool idStart(char c) { return isalpha((u8)c) || c == '_' || c == '$' || (u8)c >= 0x80; }
  static bool idChar(char c) { return isalnum((u8)c) || c == '_' || c == '$' || (u8)c >= 0x80; }

  static void words(std::string_view s, int line, size_t base, std::vector<Token>& out) {
    for (size_t i = 0; i < s.size();) {
      const char c = s[i];
      if (c == '\n') { line++, i++; continue; }
      if (isspace((u8)c) || c == '\\') { i++; continue; }
      if (s.compare(i, 2, "//") == 0) {
        while (i < s.size() && s[i] != '\n') i++;
        continue;
      }
      if (s.compare(i, 2, "/*") == 0) {
        const size_t e = s.find("*/", i + 2);
        for (size_t k = i; k < std::min(e, s.size()); k++) line += s[k] == '\n';
        i = e == s.npos ? s.size() : e + 2;
        continue;
      }
      Token t;
      t.line = line, t.pos = base + i;
      size_t n = 1;
      if (idStart(c)) {
        while (i + n < s.size() && idChar(s[i + n])) n++;
        t.k = Token::Id, t.s = s.substr(i, n);
      } else if (isdigit((u8)c)) {
        while (i + n < s.size() && (isalnum((u8)s[i + n]) || s[i + n] == '\'')) n++;
        std::string d;
        for (char q : s.substr(i, n))
          if (q != '\'') d += q;
        t.k = Token::Num, t.s = d;
        const int base10 = d.size() > 2 && d[0] == '0' && (d[1] == 'b' || d[1] == 'B') ? 2 : 0;
        char* e = nullptr;
        t.v = strtoull(d.c_str() + (base10 ? 2 : 0), &e, base10);
        while (*e && strchr("uUlLiI0123456789", *e)) e++;
        if (*e) throw Fail{line, "sayı anlaşılamadı: " + d};
      } else if (c == '\'') {
        size_t k = i + 1;
        u64 v = 0;
        while (k < s.size() && s[k] != '\'') {
          char q = s[k++];
          if (q == '\\' && k < s.size()) {
            q = s[k++];
            if (q == 'n') q = '\n';
            else if (q == 't') q = '\t';
            else if (q == 'r') q = '\r';
            else if (q == '0') q = 0;
            else if (q == 'x') {
              char* e = nullptr;
              q = (char)strtoul(std::string(s.substr(k, 2)).c_str(), &e, 16), k += 2;
            }
          }
          v = v << 8 | (u8)q;
        }
        n = std::min(k + 1, s.size()) - i, t.k = Token::Num, t.v = v, t.s = s.substr(i, n);
      } else if (c == '"') {
        while (i + n < s.size() && s[i + n] != '"') n += s[i + n] == '\\' ? 2 : 1;
        n = std::min(n + 1, s.size() - i), t.k = Token::Str, t.s = s.substr(i, n);
      } else {
        static const char* const two[] = {"...", "::", "<<", ">>", "<=", ">=", "==", "!=", "&&", "||", "->"};
        for (const char* p : two)
          if (s.compare(i, strlen(p), p) == 0) { n = strlen(p); break; }
        t.k = Token::Punct, t.s = s.substr(i, n);
      }
      t.end = base + i + n;
      out.push_back(std::move(t));
      i += n;
    }
  }

  // Önişlemci: #define, #if ailesi, #pragma pack. #include ve bilinmeyenler atlanır.
  void scan(std::string_view src) {
    std::vector<u8> live{1}, done;  // koşul yığını; done: bu #if zincirinde bir dal alındı mı
    int line = 1;
    auto on = [&] { return std::all_of(live.begin(), live.end(), [](u8 b) { return b != 0; }); };
    for (size_t i = 0; i < src.size();) {
      size_t e = i;
      // Bir mantıksal satır: ters bölüyle ve blok yorumla sürer
      bool comment = false;
      while (e < src.size() && (src[e] != '\n' || comment || (e > i && src[e - 1] == '\\') || (e > i + 1 && src[e - 1] == '\r' && src[e - 2] == '\\'))) {
        if (!comment && src.compare(e, 2, "//") == 0) {
          while (e < src.size() && src[e] != '\n') e++;
          break;
        }
        if (!comment && src.compare(e, 2, "/*") == 0) comment = true, e++;
        else if (comment && src.compare(e, 2, "*/") == 0) comment = false, e++;
        e++;
      }
      e = std::min(e, src.size());
      const std::string_view ln = src.substr(i, e - i);
      const size_t f = ln.find_first_not_of(" \t\r");
      if (f != ln.npos && ln[f] == '#') {
        std::vector<Token> w;
        words(ln.substr(f + 1), line, i + f + 1, w);
        directive(w, live, done, on, line, i, e);
      } else if (on()) {
        words(ln, line, i, tk_);
      }
      line += (int)std::count(ln.begin(), ln.end(), '\n') + 1;
      i = e + 1;
    }
    Token t;
    t.line = line, t.pos = t.end = src.size();
    tk_.push_back(t);
  }
  void directive(std::vector<Token>& w, std::vector<u8>& live, std::vector<u8>& done, const std::function<bool()>& on, int line, size_t from, size_t to) {
    if (w.empty()) return;
    const std::string cmd = w[0].s;
    auto known = [&](const std::string& n) { return W.constants.count(n) || W.macros.count(n) || n == "_WIN32" || n == "_MSC_VER" || n == "WIN32" || n == "_WINDOWS" || (W.x64 && (n == "_WIN64" || n == "_M_X64" || n == "_AMD64_")) || (!W.x64 && (n == "_M_IX86" || n == "_X86_")); };
    auto test = [&](size_t k) {
      std::vector<Token> v;
      for (size_t i = k; i < w.size(); i++) {
        if (w[i].s == "defined") {
          const bool par = i + 1 < w.size() && w[i + 1].s == "(";
          const size_t n = i + 1 + par;
          Token t = w[i];
          t.k = Token::Num, t.v = n < w.size() && known(w[n].s);
          v.push_back(t);
          i = n + par;
        } else if (w[i].k == Token::Id) {
          Token t = w[i];
          t.k = Token::Num;
          auto it = W.constants.find(t.s);
          t.v = it != W.constants.end() ? it->second : t.s == "_MSC_VER" ? 1940 : known(t.s);
          v.push_back(t);
        } else {
          v.push_back(w[i]);
        }
      }
      Token end;
      end.line = line;
      v.push_back(end);
      std::swap(v, tk_);
      const size_t keep = std::exchange(at_, 0);
      u64 r = 0;
      try { r = expr(); } catch (Fail&) { r = 0; }
      std::swap(v, tk_), at_ = keep;
      return r != 0;
    };
    if (cmd == "if" || cmd == "ifdef" || cmd == "ifndef") {
      const bool v = cmd == "if" ? test(1) : (w.size() > 1 && known(w[1].s)) == (cmd == "ifdef");
      live.push_back(v), done.push_back(v);
    } else if (cmd == "elif" || cmd == "else") {
      if (live.size() < 2) throw Fail{line, "#" + cmd + " için #if yok"};
      const bool v = !done.back() && (cmd == "else" || test(1));
      live.back() = v, done.back() |= (u8)v;
    } else if (cmd == "endif") {
      if (live.size() < 2) throw Fail{line, "#endif için #if yok"};
      live.pop_back(), done.pop_back();
    } else if (!on()) {
      return;
    } else if (cmd == "define" && w.size() > 1 && w[1].k == Token::Id) {
      if (w.size() > 2 && w[2].s == "(" && w[2].pos == w[1].end) return;  // işlev biçimli
      std::vector<Token> v(w.begin() + 2, w.end());
      if (v.empty()) return void(W.macros[w[1].s]);
      Token end;
      end.line = line;
      v.push_back(end);
      std::swap(v, tk_);
      const size_t keep = std::exchange(at_, 0);
      bool number = true;
      u64 r = 0;
      try { r = expr(), number = tk_[at_].k == Token::End; } catch (Fail&) { number = false; }
      std::swap(v, tk_), at_ = keep;
      v.pop_back();
      if (number) W.constants[w[1].s] = r;
      else W.macros[w[1].s] = v;
      Made m;
      m.names = {w[1].s}, m.kind = TypeDef::Constant, m.from = from, m.to = to;
      made.push_back(std::move(m));
    } else if (cmd == "undef" && w.size() > 1) {
      W.constants.erase(w[1].s), W.macros.erase(w[1].s);
    } else if (cmd == "pragma" && w.size() > 1 && w[1].s == "pack") {
      Token t;  // sırası önemli: akışa özel bir sözcük olarak girer
      t.k = Token::Punct, t.s = "#pack", t.line = line, t.pos = from, t.end = to;
      for (size_t i = 2; i < w.size(); i++) {
        if (w[i].s == "push") t.s = "#pack+";
        if (w[i].s == "pop") t.s = "#pack-";
        if (w[i].k == Token::Num) t.v = w[i].v;
      }
      tk_.push_back(t);
    }
  }

  const Token& cur() {
    // Tip yerine geçen #define'lar açılır
    for (int g = 0; g < 16 && tk_[at_].k == Token::Id; g++) {
      auto it = W.macros.find(tk_[at_].s);
      if (it == W.macros.end()) break;
      std::vector<Token> v = it->second;
      for (Token& t : v) t.line = tk_[at_].line, t.pos = tk_[at_].pos, t.end = tk_[at_].end;
      tk_.erase(tk_.begin() + (ptrdiff_t)at_);
      tk_.insert(tk_.begin() + (ptrdiff_t)at_, v.begin(), v.end());
    }
    return tk_[at_];
  }
  const Token& peek(size_t n = 1) const { return tk_[std::min(at_ + n, tk_.size() - 1)]; }
  bool is(const char* s) { return cur().k != Token::Str && cur().k != Token::End && cur().s == s; }
  bool take(const char* s) { return is(s) && (at_++, true); }
  void need(const char* s) {
    if (!take(s)) fail(std::format("\"{}\" bekleniyordu{}", s, cur().k == Token::End ? "" : ", \"" + cur().s + "\" var"));
  }
  bool end() { return cur().k == Token::End; }
  void skipParens() {  // __declspec(...), _In_reads_(n)
    int d = 0;
    do {
      if (end()) fail("parantez kapanmıyor");
      d += is("(") ? 1 : is(")") ? -1 : 0;
      at_++;
    } while (d > 0);
  }

  // ---------------------------------------------------------------- sabit ifadeler
  u64 primary() {
    if (cur().k == Token::Num) return tk_[at_++].v;
    if (take("-")) return (u64)-(i64)primary();
    if (take("+")) return primary();
    if (take("~")) return ~primary();
    if (take("!")) return !primary();
    if (is("sizeof")) {
      at_++;
      need("(");
      const int t = typeName();
      need(")");
      return W.t[(size_t)t].size;
    }
    if (is("(")) {
      const size_t k = at_++;
      if (cur().k == Token::Id && !W.constants.count(cur().s) && startsType()) {  // (DWORD)0x10
        const int t = typeName();
        need(")");
        const u64 v = primary();
        const u32 z = W.t[(size_t)t].size;
        return z && z < 8 ? (W.t[(size_t)t].code[0] == 'i' ? (u64)signExt(v & maskOf((int)z), (int)z) : v & maskOf((int)z)) : v;
      }
      at_ = k + 1;
      const u64 v = expr();
      need(")");
      return v;
    }
    if (cur().k == Token::Id) {
      std::string n = tk_[at_++].s;
      while (take("::")) n = cur().s, at_++;
      auto it = W.constants.find(n);
      if (it == W.constants.end()) at_--, fail("bilinmeyen sabit: " + n);
      return it->second;
    }
    fail(end() ? "ifade yarım kaldı" : "ifade anlaşılamadı: " + cur().s);
  }
  static int prec(const std::string& o) {
    static const std::unordered_map<std::string, int> m = {{"*", 10}, {"/", 10}, {"%", 10}, {"+", 9}, {"-", 9}, {"<<", 8}, {">>", 8}, {"<", 7}, {">", 7}, {"<=", 7}, {">=", 7}, {"==", 6}, {"!=", 6}, {"&", 5}, {"^", 4}, {"|", 3}, {"&&", 2}, {"||", 1}};
    auto it = m.find(o);
    return it == m.end() ? 0 : it->second;
  }
  u64 expr(int least = 1) {
    u64 a = primary();
    for (;;) {
      if (cur().k != Token::Punct) break;
      const std::string o = cur().s;
      if (o == "?" && least <= 1) {
        at_++;
        const u64 x = expr();
        need(":");
        const u64 y = expr();
        a = a ? x : y;
        continue;
      }
      const int p = prec(o);
      if (!p || p < least) break;
      at_++;
      const u64 b = expr(p + 1);
      if ((o == "/" || o == "%") && !b) fail("sıfıra bölme");
      a = o == "*" ? a * b : o == "/" ? a / b : o == "%" ? a % b : o == "+" ? a + b : o == "-" ? a - b : o == "<<" ? (b < 64 ? a << b : 0) : o == ">>" ? (b < 64 ? a >> b : 0) : o == "<" ? (i64)a < (i64)b : o == ">" ? (i64)a > (i64)b
          : o == "<=" ? (i64)a <= (i64)b : o == ">=" ? (i64)a >= (i64)b : o == "==" ? a == b : o == "!=" ? a != b : o == "&" ? a & b : o == "^" ? a ^ b : o == "|" ? a | b : o == "&&" ? a && b : (u64)(a || b);
    }
    return a;
  }

  // ---------------------------------------------------------------- tipler
  bool startsType() {
    const std::string& s = cur().s;
    static const std::unordered_set<std::string> w = {"void", "char", "short", "int", "long", "float", "double", "signed", "unsigned", "struct", "union", "enum", "class", "__int8", "__int16", "__int32", "__int64", "__declspec"};
    return cur().k == Token::Id && (w.count(s) || noise(s) || W.names.count(s) || basics().count(s) || !apiTypeCode(s).empty() || sdkStruct(s) || peek().s == "::");
  }
  // SDK yapısı: alanları data/structs.txt'ten
  int fromSdk(const std::string& n) {
    const ApiStruct* s = sdkStruct(n);
    if (!s) return -1;
    const std::string bare = structName(n);
    auto& a = W.structs[bare];
    if (!a) {
      a = std::make_unique<Aggregate>();
      a->s = *s, a->s.name = bare, a->sdk = a->complete = true;
      const int w = W.x64 ? 0 : 1;
      for (auto& f : s->f) {
        u32 z = f.code == "z" ? 0 : (u32)ApiParam::sizeOfCode(f.code, W.x64);
        if (f.code == "z")
          if (const int k = f.type == n ? -1 : fromSdk(f.type); k >= 0) z = W.t[(size_t)k].align;
        if (z && (u32)f.off[w] % z == 0 && s->size[w] % z == 0) a->align = std::max(a->align, std::min(z, 16u));
      }
      a->s.size[W.x64 ? 1 : 0] = a->s.size[w];
    }
    Ty x;
    x.k = Ty::Struct, x.name = bare, x.size = a->s.size[W.x64 ? 0 : 1], x.align = a->align;
    return W.add(x);
  }
  int aggregate(bool isUnion, std::string& tag) {
    u32 forced = 0;
    while (cur().k == Token::Id && (is("__declspec") || is("alignas"))) {
      const bool al = is("alignas");
      at_++;
      if (al || (peek().s == "align")) {
        need("(");
        if (!al) at_++, need("(");
        forced = (u32)expr();
        need(")");
        if (!al) need(")");
      } else {
        skipParens();
      }
    }
    if (cur().k == Token::Id) tag = cur().s, at_++;
    while (take("::")) tag += "::" + cur().s, at_++;
    if (take("final")) {}
    if (!is("{") && !is(":")) {  // yalnız adı
      if (tag.empty()) fail("yapının adı yok");
      if (auto it = W.names.find(tag); it != W.names.end() && W.t[(size_t)it->second].k == Ty::Struct) return it->second;
      if (const int k = fromSdk(tag); k >= 0) return k;
      return declareStruct(tag);  // ileri bildirim
    }
    if (tag.empty()) tag = std::format("${}", ++anon_);
    const int id = declareStruct(tag);
    Aggregate& a = *W.structs[tag];
    if (a.complete && !a.sdk) fail("\"" + tag + "\" iki kez tanımlanmış");
    a = {};
    a.isUnion = isUnion;
    u32 off = 0, most = 1;
    if (take(":")) {  // C++ kalıtımı: taban başa yerleşir
      do {
        while (is("public") || is("private") || is("protected") || is("virtual")) at_++;
        const int b = typeName();
        const Ty y = W.t[(size_t)b];
        if (y.k != Ty::Struct || !y.size) fail("taban sınıf bilinmiyor");
        member(a, "taban_" + y.name, b, off, most, isUnion);
      } while (take(","));
    }
    need("{");
    // Bit alanları: aynı boydaki komşular tek birime sığdığı sürece birleşir
    u32 unitAt = 0, unitSize = 0, unitBits = 0;
    std::string unitName;
    auto flush = [&] {
      if (unitSize && !unitName.empty()) {
        ApiField f;
        f.code = std::format("u{}", unitSize), f.name = unitName, f.off[0] = f.off[1] = (i32)unitAt, f.size[0] = f.size[1] = unitSize;
        a.s.f.push_back(std::move(f));
      }
      unitSize = 0, unitBits = 0, unitName.clear();
    };
    while (!take("}")) {
      if (end()) fail("\"" + shown(tag) + "\" kapanmıyor: } eksik");
      if (packToken()) continue;
      if ((is("public") || is("private") || is("protected")) && peek().s == ":") { at_ += 2; continue; }
      if (take(";")) continue;
      std::string inner;
      const size_t before = at_;
      int base = specifier(&inner);
      if (take(";")) {  // adsız iç yapı / birleşim: alanları doğrudan bu yapıya girer
        flush();
        const Ty y = W.t[(size_t)base];
        if (y.k != Ty::Struct || inner.empty() || inner[0] != '$') { if (y.k == Ty::Struct || y.k == Ty::Enum) continue; at_ = before; fail("alanın adı yok"); }
        const Aggregate& in = *W.structs[y.name];
        const u32 al = capped(y.align), start = isUnion ? 0 : (off + al - 1) / al * al;
        for (ApiField f : in.s.f) f.off[0] += (i32)start, f.off[1] += (i32)start, a.s.f.push_back(std::move(f));
        most = std::max(most, al);
        off = isUnion ? std::max(off, y.size) : start + y.size;
        continue;
      }
      do {
        std::string n;
        int ty = is(":") ? base : declarator(base, n);
        if (take(":")) {  // bit alanı
          const u32 bits = (u32)expr(), z = W.t[(size_t)ty].size;
          if (!z || z > 8 || bits > z * 8) fail("bit alanı bu tipe sığmıyor");
          if (!bits) { flush(); continue; }
          if (unitSize != z || unitBits + bits > z * 8 || isUnion) {
            flush();
            const u32 al = capped(z);
            unitAt = isUnion ? 0 : (off + al - 1) / al * al, unitSize = z;
            most = std::max(most, al);
            off = isUnion ? std::max(off, z) : unitAt + z;
          }
          unitBits += bits;
          if (!n.empty()) unitName += (unitName.empty() ? "" : "_") + n;
          continue;
        }
        flush();
        if (n.empty()) fail("alanın adı yok");
        // Adsız yapıdan alan: ona alanın adından bir ad verilir
        ty = nameAnon(ty, shown(tag) + "_" + n);
        member(a, n, ty, off, most, isUnion);
      } while (take(","));
      if (is("=")) fail("alanlara başlangıç değeri yazılmaz");
      need(";");
    }
    flush();
    if (forced) most = std::max(most, forced);
    a.align = most;
    a.s.name = tag;
    const u32 z = std::max(1u, (off + most - 1) / most * most);
    a.s.size[0] = a.s.size[1] = z;
    a.complete = true;
    for (Ty& y : W.t)
      if (y.k == Ty::Struct && y.name == tag) y.size = z, y.align = most, y.complete = true;
    return id;
  }
  static std::string shown(const std::string& tag) { return tag[0] == '$' ? "Adsiz" + tag.substr(1) : tag; }
  u32 capped(u32 al) const { return pack ? std::min(al, (u32)pack) : al; }
  int nameAnon(int ty, const std::string& want) {
    int k = ty;
    while (W.t[(size_t)k].k == Ty::Array || W.t[(size_t)k].k == Ty::Ptr) k = W.t[(size_t)k].to;
    Ty& y = W.t[(size_t)k];
    if ((y.k == Ty::Struct || y.k == Ty::Enum) && !y.name.empty() && y.name[0] == '$') renameTag(y.name, want);
    return ty;
  }
  void renameTag(const std::string& was, std::string to) {
    const std::string old = was;
    if (W.structs.count(to) || W.enums.count(to)) to += "_t";
    if (auto n = W.structs.extract(old); !n.empty()) n.key() = to, n.mapped()->s.name = to, W.structs.insert(std::move(n));
    if (auto n = W.enums.extract(old); !n.empty()) n.key() = to, W.enums.insert(std::move(n));
    if (auto it = W.names.find(old); it != W.names.end()) W.names[to] = it->second, W.names.erase(old);
    for (Ty& y : W.t)
      if (y.name == old) y.name = to;
    renamed_[old] = to;
  }
  void member(Aggregate& a, const std::string& n, int ty, u32& off, u32& most, bool isUnion) {
    const Ty y = W.t[(size_t)ty];
    if (y.k == Ty::Void || y.k == Ty::Func) fail("\"" + n + "\" alanının tipi geçersiz");
    if (!y.complete || (!y.size && !(y.k == Ty::Array && !y.count))) fail("\"" + n + "\" alanının tipi eksik: " + text(ty) + " henüz tanımlanmamış");
    if (std::any_of(a.s.f.begin(), a.s.f.end(), [&](const ApiField& f) { return f.name == n; })) fail("\"" + n + "\" alanı iki kez var");
    const u32 al = capped(y.align), start = isUnion ? 0 : (off + al - 1) / al * al;
    ApiField f;
    f.name = n, f.off[0] = f.off[1] = (i32)start;
    int e = ty;
    if (y.k == Ty::Array) {
      f.array = true;
      while (W.t[(size_t)e].k == Ty::Array) e = W.t[(size_t)e].to;
    }
    codeOf(e, f.code, f.type);
    if (f.code[0] == 'z' && !isVector(f.code, f.type)) f.code = "z";
    const u32 z = y.k == Ty::Array && !y.count ? W.t[(size_t)e].size : y.size;
    if (y.k == Ty::Array && !y.count) a.s.open = true;  // "BYTE veri[];"
    f.size[0] = f.size[1] = z;
    a.s.f.push_back(std::move(f));
    most = std::max(most, al);
    if (!(y.k == Ty::Array && !y.count)) off = isUnion ? std::max(off, z) : start + z;
    if (off > 1u << 28) fail("yapı çok büyük");
  }
  int declareStruct(const std::string& tag) { return W.declare(tag); }
  int enumeration(std::string& tag) {
    if (is("class") || is("struct")) at_++;
    if (cur().k == Token::Id) tag = cur().s, at_++;
    std::string code = "i4";
    if (take(":")) {
      const int b = specifier(nullptr);
      if (W.t[(size_t)b].k != Ty::Prim || W.t[(size_t)b].size > 8) fail("enum'un taban tipi sayı olmalı");
      code = W.t[(size_t)b].code;
      if (code == "un" || code == "in") code = std::string(1, code[0]) + (W.x64 ? "8" : "4");
      if (code[0] != 'u' && code[0] != 'i') code = std::format("u{}", W.t[(size_t)b].size);
    }
    if (!is("{")) {
      if (auto it = W.names.find(tag); it != W.names.end()) return it->second;
      fail("bilinmeyen enum: " + tag);
    }
    at_++;
    if (tag.empty()) tag = std::format("${}", ++anon_);
    UserTypes::Values v;
    u64 next = 0;
    while (!take("}")) {
      if (cur().k != Token::Id) fail(end() ? "enum kapanmıyor: } eksik" : "enum üyesi bekleniyordu");
      const std::string n = tk_[at_++].s;
      if (take("=")) next = expr();
      W.constants[n] = next;
      v.push_back({n, next & maskOf(code[1] - '0')});
      next++;
      if (!take(",") && !is("}")) fail("enum'da virgül ya da } bekleniyordu");
    }
    W.enums[tag] = std::move(v);
    Ty x;
    x.k = Ty::Enum, x.name = tag, x.code = code, x.size = x.align = (u32)ApiParam::sizeOfCode(code, W.x64);
    return W.names[tag] = W.add(x);
  }
  // Bildirimin başındaki tip. tag: burada tanımlanan yapının / enum'un adı
  int specifier(std::string* tag) {
    int sign = 0, longs = 0;
    std::string word;
    int r = -1;
    bool cnst = false;
    if (tag) tag->clear();
    for (;;) {
      if (cur().k != Token::Id) break;
      const std::string s = cur().s;
      if (s == "const" || s == "CONST") { cnst = true, at_++; continue; }
      if (noise(s)) {
        at_++;
        if (is("(") && s[0] == '_') skipParens();
        continue;
      }
      if (s == "__declspec" || s == "__attribute__") { at_++, skipParens(); continue; }
      if (r >= 0) break;
      if (s == "unsigned") { sign = 2, at_++; continue; }
      if (s == "signed" || s == "__signed") { sign = 1, at_++; continue; }
      if (s == "long") { longs++, at_++; continue; }
      if (s == "short" || s == "char" || s == "int" || s == "float" || s == "double" || s == "void" || s == "__int8" || s == "__int16" || s == "__int32" || s == "__int64") {
        if (word.empty() || word == "int") word = word.empty() || s != "int" ? s : word;
        else if (s != "int") fail("iki tip art arda: " + word + " " + s);
        at_++;
        continue;
      }
      if (sign || longs || !word.empty()) break;
      if (s == "struct" || s == "union" || s == "class") {
        at_++;
        std::string t;
        const bool def = tag != nullptr;
        r = aggregate(s == "union", t);
        if (def) *tag = t;
        continue;
      }
      if (s == "enum") {
        at_++;
        std::string t;
        r = enumeration(t);
        if (tag) *tag = t;
        continue;
      }
      std::string n = s;
      size_t used = 1;
      while (peek(used).s == "::" && peek(used + 1).k == Token::Id) n += "::" + peek(used + 1).s, used += 2;
      if (peek(used).s == "<") {  // şablon: std::vector<int>
        int d = 0;
        do {
          const std::string& q = peek(used).s;
          d += q == "<" ? 1 : q == ">" ? -1 : q == ">>" ? -2 : 0;
          n += q, used++;
          if (peek(used).k == Token::End) break;
        } while (d > 0);
      }
      r = lookup(n);
      if (r < 0) {
        if (peek(used).k == Token::Id && convOf(peek(used).s) == 0) fail("bilinmeyen tip: " + n);
        break;
      }
      at_ += used;
    }
    if (r < 0 && (sign || longs || !word.empty())) {
      if (word == "void") r = W.prim("v");
      else if (word == "float") r = W.prim("f4");
      else if (word == "double") r = W.prim("f8");
      else if (word == "char") r = W.prim(sign == 2 ? "u1" : sign == 1 ? "i1" : "c1");
      else {
        const int z = word == "short" || word == "__int16" ? 2 : word == "__int8" ? 1 : word == "__int64" || longs > 1 ? 8 : 4;
        r = W.prim(std::format("{}{}", sign == 2 ? 'u' : 'i', z), longs == 1 && word != "__int64" ? (sign == 2 ? "unsigned long" : "long") : "");
      }
    }
    if (r < 0) fail(end() ? "tip bekleniyordu" : "bilinmeyen tip: " + cur().s);
    if (cnst) {
      Ty x = W.t[(size_t)r];
      x.cnst = true;
      r = W.add(x);
    }
    return r;
  }
  int lookup(const std::string& n) {
    if (auto it = W.names.find(n); it != W.names.end()) return it->second;
    if (auto it = basics().find(n); it != basics().end()) {
      if (it->second.code[0] == 'z' && !it->second.code[1]) return declareStruct(n);
      if (it->second.code[0] == 'p' && it->second.code[1] == 'v') {
        const int k = W.pointer(W.prim("v"));
        W.t[(size_t)k].name = n;
        return k;
      }
      return W.prim(it->second.code, it->second.name);
    }
    if (const std::string c = apiTypeCode(n); !c.empty()) {
      if (c == "pz") {
        const int s = fromSdk(n);
        const int k = W.pointer(s >= 0 ? s : W.prim("v"));
        W.t[(size_t)k].name = n;
        return k;
      }
      if (c[0] == 'p' && c != "pf") {
        const int k = W.pointer(fromCode(c.substr(1)));
        W.t[(size_t)k].name = n;
        return k;
      }
      return W.prim(c, n);
    }
    if (const int k = fromSdk(n); k >= 0) return k;
    if (opaque_ && *opaque_ && (*opaque_)(n)) return declareStruct(n);
    return -1;
  }
  int fromCode(const std::string& c) { return c[0] == 'p' && c.size() > 1 && c != "pf" ? W.pointer(fromCode(c.substr(1))) : W.prim(c); }

  // Bildirim: "*ad[4]", "(CALLBACK *ad)(int, char*)"
  int declarator(int base, std::string& name, char* convOut = nullptr) {
    char conv = 0;
    for (;;) {
      if (cur().k == Token::Id && convOf(cur().s)) { conv = convOf(cur().s), at_++; continue; }
      if (cur().k == Token::Id && noise(cur().s)) {
        const bool sal = cur().s[0] == '_';
        at_++;
        if (sal && is("(")) skipParens();
        continue;
      }
      if (take("*")) { base = W.pointer(base); continue; }
      if (take("&")) { base = W.pointer(base); continue; }
      if (take("&&")) { base = W.pointer(base); continue; }
      break;
    }
    if (convOut) *convOut = conv;
    // İç bildirim: ( *ad )
    size_t inner = 0;
    if (is("(") && (peek().s == "*" || (peek().k == Token::Id && (convOf(peek().s) || (peek(2).s == ")" && !W.names.count(peek().s) && !basics().count(peek().s) && apiTypeCode(peek().s).empty()))))) {
      inner = at_;
      skipParens();
    } else if (cur().k == Token::Id) {
      name = cur().s, at_++;
      while (is("::") || (is("~") && !name.empty())) {
        name += cur().s, at_++;
        if (cur().k == Token::Id || is("~")) name += cur().s, at_++;
        if (cur().k == Token::Id && name.back() == '~') name += cur().s, at_++;
      }
    }
    base = suffix(base, conv);
    if (inner) {
      const size_t after = at_;
      at_ = inner + 1;
      char c = 0;
      const int f = base;
      base = declarator(base, name, &c);
      if (c && W.t[(size_t)f].k == Ty::Func) W.t[(size_t)f].conv = c;
      need(")");
      at_ = after;
    }
    return base;
  }
  int suffix(int base, char conv) {
    if (is("[")) {
      std::vector<u32> dims;
      while (take("[")) {
        dims.push_back(is("]") ? 0 : (u32)expr());
        need("]");
      }
      for (size_t i = dims.size(); i-- > 0;) {
        const Ty e = W.t[(size_t)base];
        if (!e.complete || e.k == Ty::Void || e.k == Ty::Func) fail("dizinin eleman tipi eksik");
        Ty x;
        x.k = Ty::Array, x.to = base, x.count = dims[i], x.align = e.align;
        const u64 z = (u64)dims[i] * e.size;
        if (z > 1u << 28) fail("dizi çok büyük");
        x.size = (u32)z;
        base = W.add(x);
      }
      return base;
    }
    if (is("(")) {
      at_++;
      Ty x;
      x.k = Ty::Func, x.to = base, x.conv = conv;
      if (!take(")")) {
        if (is("void") && peek().s == ")") {
          at_ += 2;
        } else {
          do {
            if (take("...")) { x.varargs = true; break; }
            const int b = specifier(nullptr);
            std::string n;
            int t = declarator(b, n);
            if (take("=")) (void)expr();
            if (W.t[(size_t)t].k == Ty::Array) t = W.pointer(W.t[(size_t)t].to);
            if (W.t[(size_t)t].k == Ty::Func) t = W.pointer(t);
            if (W.t[(size_t)t].k == Ty::Void) fail("parametre void olamaz");
            x.params.push_back(t), x.pnames.push_back(n);
          } while (take(","));
          need(")");
        }
      }
      while (is("const") || is("noexcept") || is("override")) at_++;
      return W.add(x);
    }
    return base;
  }
  int typeName() {  // adsız: sizeof(char*[4])
    std::string n;
    const int t = declarator(specifier(nullptr), n);
    if (!n.empty()) at_--, fail("burada ad olmaz: " + n);
    return t;
  }

  std::string text(int ty) const {
    const Ty& x = W.t[(size_t)ty];
    const std::string c = x.cnst ? "const " : "";
    switch (x.k) {
      case Ty::Void: return c + "void";
      case Ty::Prim: {
        if (!x.name.empty()) return c + x.name;
        static const std::unordered_map<std::string, const char*> m = {{"i1", "signed char"}, {"u1", "unsigned char"}, {"i2", "short"}, {"u2", "unsigned short"}, {"i4", "int"}, {"u4", "unsigned int"}, {"i8", "__int64"},
                                                                       {"u8", "unsigned __int64"}, {"c1", "char"}, {"w2", "wchar_t"}, {"b1", "bool"}, {"f4", "float"}, {"f8", "double"}};
        auto it = m.find(x.code);
        return c + (it == m.end() ? x.code : it->second);
      }
      case Ty::Struct: case Ty::Enum: return c + x.name;
      case Ty::Array: return text(x.to) + std::format("[{}]", x.count);
      case Ty::Ptr: {
        if (!x.name.empty()) return x.name;
        const Ty& f = W.t[(size_t)x.to];
        if (f.k != Ty::Func) return text(x.to) + "*";
        return funcText(f, "(*)");
      }
      case Ty::Func: return funcText(x, "");
    }
    return "int";
  }
  std::string funcText(const Ty& f, const std::string& mid) const {
    std::string s = text(f.to) + " " + mid + "(";
    for (size_t i = 0; i < f.params.size(); i++) s += (i ? ", " : "") + text(f.params[i]);
    return s + (f.varargs ? f.params.empty() ? "..." : ", ..." : "") + ")";
  }
  // ApiParam'daki kod ve ad
  void codeOf(int ty, std::string& code, std::string& type) {
    const Ty x = W.t[(size_t)ty];
    switch (x.k) {
      case Ty::Void: code = "v", type = "void"; return;
      case Ty::Prim: code = x.code, type = x.name.empty() ? text(ty) : (x.cnst && x.code[0] != 'z' ? "const " : "") + x.name; return;
      case Ty::Enum: code = x.code, type = x.name; return;
      case Ty::Struct: code = std::format("z{}", x.size), type = x.name; return;
      case Ty::Func: case Ty::Array: code = "pv", type = "void*"; return;
      case Ty::Ptr: break;
    }
    const Ty to = W.t[(size_t)x.to];
    type = text(ty);
    if (to.k == Ty::Void) code = "pv";
    else if (to.k == Ty::Struct) code = "pz", type = x.name.empty() || !sdkStruct(x.name) ? (to.cnst ? "const " : "") + to.name + "*" : x.name;
    else if (to.k == Ty::Func) {
      code = "pf";
      if (!W.callbacks.count(type)) W.callbacks[type] = std::make_unique<ApiProto>(proto(to, type));
    } else {
      std::string c, t;
      codeOf(to.k == Ty::Array ? to.to : x.to, c, t);
      code = c[0] == 'z' && c != "z16" ? "pv" : "p" + c;  // __m128*: pz16
    }
  }
  ApiProto proto(const Ty& f, const std::string& name) {
    ApiProto p;
    p.name = name, p.conv = f.varargs ? 'v' : f.conv;
    codeOf(f.to, p.ret.code, p.ret.type);
    for (size_t i = 0; i < f.params.size(); i++) {
      ApiParam q;
      codeOf(f.params[i], q.code, q.type);
      q.name = f.pnames[i].empty() ? std::format("a{}", i + 1) : f.pnames[i];
      p.params.push_back(std::move(q));
    }
    return p;
  }

  // ---------------------------------------------------------------- bütün metin
  bool packToken() {
    if (cur().k != Token::Punct || cur().s.compare(0, 5, "#pack") != 0) return false;
    const Token t = tk_[at_++];
    if (t.s == "#pack+") packs_.push_back(pack);
    if (t.s == "#pack-") pack = packs_.empty() ? 0 : packs_.back(), packs_.empty() ? void() : packs_.pop_back();
    else if (t.v || t.s == "#pack") pack = (int)t.v;
    return true;
  }
  void alias(const std::string& n, int ty, Made& m) {
    Ty x = W.t[(size_t)ty];
    if ((x.k == Ty::Struct || x.k == Ty::Enum) && !x.name.empty() && x.name[0] == '$') {  // typedef struct {...} AD;
      renameTag(x.name, n);
      m.names.push_back(n);
      return;
    }
    if (x.k == Ty::Ptr && W.t[(size_t)x.to].k == Ty::Func) {
      W.callbacks[n] = std::make_unique<ApiProto>(proto(W.t[(size_t)x.to], n));
      x.k = Ty::Prim, x.code = "pf", x.name = n;
      if (m.names.empty()) m.kind = TypeDef::Callback;
    } else if (x.k == Ty::Func) {
      W.callbacks[n] = std::make_unique<ApiProto>(proto(x, n));
      if (m.names.empty()) m.kind = TypeDef::Callback;
    } else if (x.k == Ty::Prim || x.k == Ty::Ptr) {
      x.name = n;
      if (m.names.empty()) m.kind = TypeDef::Alias;
    } else if (m.names.empty()) {
      m.kind = TypeDef::Alias;
    }
    if (n != x.name || x.k == Ty::Prim || x.k == Ty::Ptr || x.k == Ty::Func) W.names[n] = W.add(x);
    if (std::find(m.names.begin(), m.names.end(), n) == m.names.end()) m.names.push_back(n);
  }
  void all() {
    while (!end()) {
      if (packToken() || take(";")) continue;
      if (is("extern") && peek().k == Token::Str) {
        at_ += 2;
        if (take("{")) braces_++;
        continue;
      }
      if (braces_ && take("}")) { braces_--; continue; }
      Made m;
      m.from = cur().pos;
      const size_t first = at_;
      const bool def = take("typedef");
      std::string tag;
      const int packed = pack;
      const int base = specifier(&tag);
      const bool body = !tag.empty() && at_ && tk_[at_ - 1].s == "}";
      if (body) {
        const Ty& y = W.t[(size_t)base];
        m.kind = y.k == Ty::Enum ? TypeDef::Enum : W.structs[y.name]->isUnion ? TypeDef::Union : TypeDef::Struct;
        if (tag[0] != '$') m.names.push_back(tag);
      }
      bool any = false;
      while (!is(";")) {
        std::string n;
        const int t = declarator(base, n);
        if (n.empty()) fail(end() ? "sonda ; eksik" : "ad bekleniyordu");
        any = true;
        if (def) alias(n, t, m);
        else if (W.t[(size_t)t].k != Ty::Func) fail("\"" + n + "\" bir değişken; burada yalnız tipler tanımlanır (typedef unutulmuş olabilir)");
        if (!take(",")) break;
      }
      need(";");
      for (std::string& n : m.names)
        if (auto it = renamed_.find(n); it != renamed_.end()) n = it->second;
      if (body && m.names.empty()) {  // adsız enum: yalnız sabitleri
        if (W.t[(size_t)base].k == Ty::Enum && !W.enums[W.t[(size_t)base].name].empty()) m.names.push_back(W.enums[W.t[(size_t)base].name][0].first);
        else fail("tipin adı yok");
      }
      m.to = tk_[at_ - 1].end;
      if (!m.names.empty()) packedAt_[made.size()] = packed, made.push_back(std::move(m));
      else if (!any && first + 1 == at_) fail("anlaşılamadı: " + tk_[first].s);
    }
    if (braces_) fail("} eksik");
  }
  int packedFor(size_t i) const {
    auto it = packedAt_.find(i);
    return it == packedAt_.end() ? 0 : it->second;
  }

 private:
  int anon_ = 0, braces_ = 0;
  std::vector<int> packs_;
  std::unordered_map<std::string, std::string> renamed_;
  std::map<size_t, int> packedAt_;
};

}  // namespace

// ---------------------------------------------------------------- UserTypes

struct UserTypes::Impl {
  bool x64 = true;
  std::vector<TypeDef> defs;
  std::vector<std::vector<std::string>> names;  // her tanımın bütün adları
  World w;

  explicit Impl(bool x) : x64(x) { w.x64 = x; }

  // Bütün metinleri baştan çözer
  static std::unique_ptr<Impl> build(bool x64, const std::vector<std::string>& texts, std::string& err, size_t* bad = nullptr) {
    auto r = std::make_unique<Impl>(x64);
    for (size_t i = 0; i < texts.size(); i++) {  // yapılar birbirini sırasına bakmadan gösterebilsin
      std::vector<Token> t;
      try { Parser::words(texts[i], 1, 0, t); } catch (Fail&) { continue; }
      for (size_t k = 0; k + 2 < t.size(); k++)
        if ((t[k].s == "struct" || t[k].s == "union" || t[k].s == "class") && t[k + 1].k == Token::Id && (t[k + 2].s == "{" || t[k + 2].s == ":")) r->w.declare(t[k + 1].s);
    }
    for (size_t i = 0; i < texts.size(); i++) {
      try {
        Parser p(r->w, texts[i], nullptr);
        p.all();
        for (size_t k = 0; k < p.made.size(); k++) {
          auto& m = p.made[k];
          TypeDef d;
          d.kind = m.kind, d.name = m.names[0], d.text = texts[i].substr(m.from, m.to - m.from);
          if (const int q = p.packedFor(k); q && d.kind <= TypeDef::Union) d.text = std::format("#pragma pack(push, {})\n{}\n#pragma pack(pop)", q, d.text);
          if (auto it = r->w.names.find(d.name); it != r->w.names.end()) d.size = r->w.t[(size_t)it->second].size;
          r->defs.push_back(std::move(d)), r->names.push_back(m.names);
        }
      } catch (Fail& f) {
        err = std::format("satır {}: {}", f.line, f.text);
        if (bad) *bad = i;
        return nullptr;
      }
    }
    return r;
  }
  std::vector<std::string> texts() const {
    std::vector<std::string> v;
    for (auto& d : defs) v.push_back(d.text);
    return v;
  }
  int typeOf(std::string_view n) const {
    auto it = w.names.find(std::string(n));
    return it == w.names.end() ? -1 : it->second;
  }
};

UserTypes::UserTypes(bool x64) : im_(std::make_unique<Impl>(x64)) {}
UserTypes::~UserTypes() = default;
UserTypes::UserTypes(const UserTypes& o) : im_(std::make_unique<Impl>(o.im_->x64)) {
  std::string e;
  if (auto r = Impl::build(o.im_->x64, o.im_->texts(), e)) im_ = std::move(r);
}
UserTypes& UserTypes::operator=(const UserTypes& o) {
  UserTypes c(o);
  std::swap(im_, c.im_);
  return *this;
}

bool UserTypes::add(std::string_view source, std::string& err, std::vector<std::string>* names) {
  // Eskiler (çıkarılanlar dışında) + yeni metin; hata satırı kullanıcının metnine göredir
  auto trial = [&](const std::vector<size_t>& skip, std::string& e, std::unique_ptr<Impl>& out) -> bool {
    std::vector<std::string> v;
    for (size_t i = 0; i < im_->defs.size(); i++)
      if (std::find(skip.begin(), skip.end(), i) == skip.end()) v.push_back(im_->defs[i].text);
    const size_t mine = v.size();
    v.push_back(std::string(source));
    size_t bad = 0;
    out = Impl::build(im_->x64, v, e, &bad);
    if (!out && bad != mine) e = "\"" + v[bad].substr(0, 40) + "...\" artık çözülmüyor: " + e;
    return out != nullptr;
  };
  // Yeniden tanımlananlar: yeni metindeki etiket ve typedef adları eskilerde varsa eskisi çıkarılır
  std::vector<size_t> skip;
  std::vector<Token> words;
  try { Parser::words(source, 1, 0, words); } catch (Fail& f) { return err = std::format("satır {}: {}", f.line, f.text), false; }
  std::unordered_set<std::string> said;
  for (size_t i = 0; i < words.size(); i++) {
    if (words[i].k != Token::Id) continue;
    const std::string next = i + 1 < words.size() ? words[i + 1].s : "", prev = i ? words[i - 1].s : "";
    if (((prev == "struct" || prev == "union" || prev == "enum" || prev == "class") && (next == "{" || next == ":")) || prev == "define" || next == ";" || (next == "," && prev != ",") || (prev == "," && next == ",")) said.insert(words[i].s);
    if (prev == "*" && next == ")") said.insert(words[i].s);
  }
  for (size_t i = 0; i < im_->names.size(); i++)
    if (std::any_of(im_->names[i].begin(), im_->names[i].end(), [&](const std::string& n) { return said.count(n) != 0; })) skip.push_back(i);
  std::unique_ptr<Impl> r;
  if (!trial(skip, err, r)) return false;
  // Yalnız gerçekten yeniden tanımlananlar çıksın
  std::unordered_set<std::string> made;
  const size_t kept = im_->defs.size() - skip.size();
  for (size_t i = kept; i < r->names.size(); i++) made.insert(r->names[i].begin(), r->names[i].end());
  std::vector<size_t> exact;
  for (size_t i : skip)
    if (std::any_of(im_->names[i].begin(), im_->names[i].end(), [&](const std::string& n) { return made.count(n) != 0; })) exact.push_back(i);
  // Yerlerini koru: yeni tanım eskisinin yerine geçer ki onu kullananlar bozulmasın
  std::vector<std::string> v;
  std::vector<u8> put(r->defs.size(), 0);
  for (size_t i = 0; i < im_->defs.size(); i++) {
    if (std::find(exact.begin(), exact.end(), i) == exact.end()) {
      v.push_back(im_->defs[i].text);
      continue;
    }
    for (size_t k = kept; k < r->defs.size(); k++)
      if (!put[k] && std::any_of(r->names[k].begin(), r->names[k].end(), [&](const std::string& n) { return std::find(im_->names[i].begin(), im_->names[i].end(), n) != im_->names[i].end(); })) put[k] = 1, v.push_back(r->defs[k].text);
  }
  for (size_t k = kept; k < r->defs.size(); k++)
    if (!put[k]) v.push_back(r->defs[k].text);
  std::string e;
  std::unique_ptr<Impl> fin = Impl::build(im_->x64, v, e);
  if (!fin) {  // yeni tanım kendinden sonra geleni kullanıyor: sona al
    v.clear();
    for (size_t i = 0; i < im_->defs.size(); i++)
      if (std::find(exact.begin(), exact.end(), i) == exact.end()) v.push_back(im_->defs[i].text);
    for (size_t k = kept; k < r->defs.size(); k++) v.push_back(r->defs[k].text);
    if (fin = Impl::build(im_->x64, v, e); !fin) return err = e, false;
  }
  if (names)
    for (size_t k = kept; k < r->names.size(); k++) names->push_back(r->names[k][0]);
  im_ = std::move(fin);
  return true;
}

bool UserTypes::remove(const std::string& name, std::string& err) {
  std::vector<std::string> v;
  bool found = false;
  for (size_t i = 0; i < im_->defs.size(); i++)
    if (std::find(im_->names[i].begin(), im_->names[i].end(), name) != im_->names[i].end()) found = true;
    else v.push_back(im_->defs[i].text);
  if (!found) return err = "böyle bir tip yok: " + name, false;
  size_t bad = 0;
  auto r = Impl::build(im_->x64, v, err, &bad);
  if (!r) return err = "bu tipi başka bir tanım kullanıyor: " + v[bad].substr(0, v[bad].find('{')), false;
  im_ = std::move(r);
  return true;
}

std::string UserTypes::source() const {
  std::string s;
  for (auto& d : im_->defs) s += d.text + "\n\n";
  return s;
}
const std::vector<TypeDef>& UserTypes::list() const { return im_->defs; }
const TypeDef* UserTypes::find(std::string_view n) const {
  for (size_t i = 0; i < im_->defs.size(); i++)
    if (std::find(im_->names[i].begin(), im_->names[i].end(), n) != im_->names[i].end()) return &im_->defs[i];
  return nullptr;
}

bool UserTypes::parseType(std::string_view text, Type& t, std::string& err, const Opaque& opaque) const {
  World w;
  w.x64 = im_->x64;
  w.t = im_->w.t, w.names = im_->w.names, w.enums = im_->w.enums, w.constants = im_->w.constants, w.macros = im_->w.macros;
  for (auto& [n, a] : im_->w.structs) w.structs[n] = std::make_unique<Aggregate>(*a);
  try {
    Parser p(w, text, &opaque);
    int k = p.typeName();
    if (!p.end()) p.fail("fazladan: " + p.cur().s);
    const Ty& x = w.t[(size_t)k];
    if (x.k == Ty::Void || x.k == Ty::Func) p.fail("bu tipte değişken olmaz");
    t = {};
    t.size = x.size;
    if (x.k == Ty::Array) {
      t.count = 1;
      while (w.t[(size_t)k].k == Ty::Array) t.count *= w.t[(size_t)k].count, k = w.t[(size_t)k].to;
      if (!t.count) p.fail("dizinin boyu yazılmalı");
    }
    if (!w.t[(size_t)k].complete) p.fail("alanları bilinmeyen yapı: " + w.t[(size_t)k].name);
    p.codeOf(k, t.code, t.name);
    return true;
  } catch (Fail& f) {
    return err = f.text, false;
  }
}

bool UserTypes::parseProto(std::string_view text, ApiProto& out, std::string& err, const Opaque& opaque) const {
  World w;
  w.x64 = im_->x64;
  w.t = im_->w.t, w.names = im_->w.names, w.enums = im_->w.enums, w.constants = im_->w.constants, w.macros = im_->w.macros;
  for (auto& [n, a] : im_->w.structs) w.structs[n] = std::make_unique<Aggregate>(*a);
  try {
    Parser p(w, text, &opaque);
    std::string n;
    const int k = p.declarator(p.specifier(nullptr), n);
    p.take(";");
    if (!p.end()) p.fail("fazladan: " + p.cur().s);
    if (w.t[(size_t)k].k != Ty::Func) p.fail("fonksiyon bildirimi değil: int ad(int a, char* b) biçiminde yaz");
    out = p.proto(w.t[(size_t)k], n);
    return true;
  } catch (Fail& f) {
    return err = f.text, false;
  }
}

const ApiStruct* UserTypes::structure(std::string_view n) const {
  int k = im_->typeOf(n);
  if (k >= 0 && im_->w.t[(size_t)k].k == Ty::Ptr) k = im_->w.t[(size_t)k].to;
  if (k < 0 || im_->w.t[(size_t)k].k != Ty::Struct) return nullptr;
  auto it = im_->w.structs.find(im_->w.t[(size_t)k].name);
  return it != im_->w.structs.end() && it->second->complete && !it->second->sdk ? &it->second->s : nullptr;
}
const ApiProto* UserTypes::callback(std::string_view n) const {
  auto it = im_->w.callbacks.find(std::string(n));
  return it == im_->w.callbacks.end() ? nullptr : it->second.get();
}
const UserTypes::Values* UserTypes::enumeration(std::string_view n) const {
  auto it = im_->w.enums.find(std::string(n));
  if (it == im_->w.enums.end()) {
    const int k = im_->typeOf(n);
    if (k >= 0 && im_->w.t[(size_t)k].k == Ty::Enum) it = im_->w.enums.find(im_->w.t[(size_t)k].name);
  }
  return it == im_->w.enums.end() ? nullptr : &it->second;
}

// ---------------------------------------------------------------- kapsam

static thread_local const UserTypes* t_scope = nullptr;
static thread_local const DebugInfo* t_debug = nullptr;
TypeScope::TypeScope(const UserTypes* t, const DebugInfo* d) : old_(std::exchange(t_scope, t)), oldD_(std::exchange(t_debug, d)) {}
TypeScope::~TypeScope() { t_scope = old_, t_debug = oldD_; }
const UserTypes* scopeTypes() { return t_scope; }
const DebugInfo* scopeDebug() { return t_debug; }
const UserTypes::Values* findEnum(std::string_view name) {
  if (name.empty()) return nullptr;
  if (t_scope)
    if (const auto* v = t_scope->enumeration(name)) return v;
  return t_debug ? t_debug->enumeration(name) : nullptr;
}

}  // namespace nester
