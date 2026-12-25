// GCC / Clang (Itanium ABI) ve Rust adlarının çözülmesi.
// _ZN3app6Hesap4ekleEiPKc -> app::Hesap::ekle, isteğe göre parametreleriyle: app::Hesap::ekle(int, char const*)
#include "nester/pe.h"

namespace nester {
namespace {

struct Bad {};  // ad kurala uymuyor

// Geri başvuru önceki bir parçayı yeniden yazdırır; iç içe geçince ad her düzeyde ikiye katlanır. Birkaç yüz harflik
// kötü niyetli bir ad belleği bitirmesin diye yazılacak toplam harf sınırlıdır; aşan ad çözülmeden kalır.
struct Budget {
  size_t left;
  void spend(size_t n) {
    if (n > left) throw Bad{};
    left -= n;
  }
};

// ---------------------------------------------------------------- Itanium

class Itanium {
 public:
  Itanium(std::string_view s) : s_(s) {}
  std::string params;       // "(int, char const*)"; fonksiyon değilse boş
  std::string tail;         // " const", " &&"

  std::string run() {  // _Z'den sonrası
    std::string r = encoding(true);
    if (at_ < s_.size() && s_[at_] == '.') {  // .constprop.0, .isra.0, .part.1, .cold
      const std::string_view x = s_.substr(at_);
      if (x.find(".cold") != x.npos) r += "$cold";
      else if (x.find(".part") != x.npos) r += "$part";
      at_ = s_.size();
    }
    if (at_ != s_.size()) throw Bad{};
    return r;
  }
  std::string typeOnly() {
    const std::string r = type();
    if (at_ != s_.size()) throw Bad{};
    return r;
  }

 private:
  // Bildirimin adın iki yanına düşen parçaları: "int (*" ")[4]"
  struct T {
    std::string l, r;
    bool fn = false;                      // fonksiyon ya da dizi: önüne * gelince parantez ister
    std::string text() const { return l + r; }
    size_t size() const { return l.size() + r.size(); }
  };
  using Args = std::shared_ptr<const std::vector<T>>;
  std::string_view s_;
  size_t at_ = 0;
  int deep_ = 0;
  std::vector<T> subs_;
  Budget again_{1 << 16}, kept_{1 << 25};  // geri başvuruyla yeniden yazılan, subs_ içinde tutulan harfler
  Args args_;                             // en dıştaki şablonun argümanları (T_, T0_)
  bool ctorName_ = false, conv_ = false;  // adın sonu kurucu ya da dönüştürme işleci: dönüş tipi yazılmaz
  bool endsTemplate_ = false;
  struct Deep {
    int& n;
    explicit Deep(int& x) : n(x) { if (++n > 200) throw Bad{}; }
    ~Deep() { n--; }
  };

  char peek(size_t k = 0) const { return at_ + k < s_.size() ? s_[at_ + k] : 0; }
  bool eat(char c) { return peek() == c ? at_++, true : false; }
  bool eat(std::string_view w) { return s_.substr(at_, w.size()) == w ? at_ += w.size(), true : false; }
  void need(char c) { if (!eat(c)) throw Bad{}; }
  size_t number() {
    if (!isdigit((u8)peek())) throw Bad{};
    size_t n = 0;
    while (isdigit((u8)peek())) {
      n = n * 10 + (size_t)(s_[at_++] - '0');
      if (n > 1000000) throw Bad{};
    }
    return n;
  }
  size_t seq() {  // "" -> 0, "0" -> 1, "A" -> 11 ... ardından _
    if (eat('_')) return 0;
    size_t n = 0;
    while (peek() != '_') {
      const char c = peek();
      if (isdigit((u8)c)) n = n * 36 + (size_t)(c - '0');
      else if (isupper((u8)c)) n = n * 36 + (size_t)(c - 'A' + 10);
      else throw Bad{};
      if (n > 100000) throw Bad{};
      at_++;
    }
    at_++;
    return n + 1;
  }
  static std::string bare(const std::string& s) {  // "a::B<int>" -> "B": kurucunun adı
    int d = 0;
    size_t end = s.size(), i = s.size();
    while (i-- > 0) {
      if (s[i] == '>') { if (!d++) {} }
      else if (s[i] == '<') { if (!--d) end = i; }
      else if (!d && s[i] == ':') return s.substr(i + 1, end - i - 1);
    }
    return s.substr(0, end);
  }

  std::string encoding(bool top) {
    Deep q(deep_);
    if (peek() == 'T' || (peek() == 'G' && (peek(1) == 'V' || peek(1) == 'R' || peek(1) == 'T'))) return special();
    ctorName_ = conv_ = endsTemplate_ = false;
    std::string cv;
    std::string n = name(&cv);
    if (at_ >= s_.size() || peek() == 'E' || peek() == '.') return n;
    // Şablon fonksiyonlarında önce dönüş tipi gelir
    const bool ret = endsTemplate_ && !ctorName_ && !conv_;
    if (ret) type();
    std::string p;
    if (eat('v')) {
    } else {
      while (at_ < s_.size() && peek() != 'E' && peek() != '.') {
        const std::string x = type();
        if (!x.empty()) p += (p.empty() ? "" : ", ") + x;
      }
    }
    if (top) params = "(" + p + ")", tail = cv;
    return n;
  }

  std::string special() {
    if (eat("TV")) return type() + "::`vftable'";
    if (eat("TT")) return type() + "::`VTT'";
    if (eat("TI")) return type() + "::`typeinfo'";
    if (eat("TS")) return type() + "::`typeinfo name'";
    if (eat("TC")) {
      const std::string a = type();
      number(), need('_');
      return a + "::`vftable for " + type() + "'";
    }
    if (eat("TH")) return name(nullptr) + "::`tls init'";
    if (eat("TW")) return name(nullptr) + "::`tls wrapper'";
    auto offset = [&](bool two) {
      eat('n'), number(), need('_');
      if (two) eat('n'), number(), need('_');
    };
    if (eat("Th")) return offset(false), encoding(false) + "$thunk";
    if (eat("Tv")) return offset(true), encoding(false) + "$thunk";
    if (eat("Tc")) {
      for (int i = 0; i < 2; i++) {
        if (eat('h')) offset(false);
        else if (eat('v')) offset(true);
        else throw Bad{};
      }
      return encoding(false) + "$thunk";
    }
    if (eat("GV")) return name(nullptr) + "::`guard'";
    if (eat("GR")) {
      const std::string n = name(nullptr);
      if (at_ < s_.size() && peek() != '.') seq();
      return n + "::`temporary'";
    }
    if (eat("GTt") || eat("GTn")) return encoding(false);
    throw Bad{};
  }

  std::string qualifiers() {
    std::string r;
    if (eat('r')) r += " restrict";
    if (eat('V')) r += " volatile";
    if (eat('K')) r += " const";
    return r;
  }
  void push(T t) {
    kept_.spend(t.size());
    subs_.push_back(std::move(t));
  }
  void push(const std::string& s) { push(T{s, ""}); }

  std::string name(std::string* cv) {
    Deep q(deep_);
    if (peek() == 'N') return nested(cv);
    if (peek() == 'Z') return local(cv);
    std::string r;
    if (peek() == 'S' && peek(1) != 't') {
      r = substitution().text();
      if (peek() != 'I') throw Bad{};
      r += templateArgs();
      endsTemplate_ = true;
      return r;
    }
    const bool std = eat("St");
    r = (std ? "std::" : "") + unqualified("");
    if (peek() == 'I') {
      push(r);
      r += templateArgs();
      endsTemplate_ = true;
    } else {
      endsTemplate_ = false;
    }
    return r;
  }

  std::string nested(std::string* cv) {
    need('N');
    eat('H');  // C++23: açık this
    std::string q = qualifiers();
    if (eat('R')) q += " &";
    else if (eat('O')) q += " &&";
    if (cv) *cv = q;
    std::string r;
    bool any = false;
    while (!eat('E')) {
      if (at_ >= s_.size()) throw Bad{};
      endsTemplate_ = false;
      if (peek() == 'S' && peek(1) != 't') {
        const T t = substitution();
        if (any) throw Bad{};
        r = t.text(), any = true;
        continue;
      }
      if (peek() == 'T' && !any) {
        r = templateParam().text(), push(r), any = true;
        continue;
      }
      if (peek() == 'I') {
        if (!any) throw Bad{};
        r += templateArgs(), endsTemplate_ = true;
        if (peek() != 'E') push(r);
        else push(r);
        continue;
      }
      if (peek() == 'D' && (peek(1) == 't' || peek(1) == 'T')) {
        r = type(), any = true;
        continue;
      }
      if (eat('M')) continue;  // değişken ilkleyicisindeki lambda
      const bool std = !any && eat("St");
      ctorName_ = false, conv_ = false;
      const std::string u = unqualified(r);
      r = (std ? "std::" : any ? r + "::" : "") + u, any = true;
      push(r);
    }
    // Son bileşen yalnız kendisi olarak yerine koyma tablosuna girmez
    if (!subs_.empty()) subs_.pop_back();
    return r;
  }

  std::string local(std::string* cv) {
    need('Z');
    const std::string f = encoding(false);
    need('E');
    auto disc = [&] {
      if (!eat('_')) return;
      if (eat('_')) number(), need('_');
      else number();
    };
    if (eat('s')) return disc(), f + "::`string literal'";
    if (eat('d')) {
      if (peek() != '_') number();
      need('_');
    }
    const std::string n = name(cv);
    disc();
    return f + "::" + n;
  }

  std::string tags(std::string s) {
    while (eat('B')) {
      const size_t n = number();
      if (at_ + n > s_.size()) throw Bad{};
      at_ += n;  // [abi:cxx11] adı okumaya bir şey katmaz
    }
    return s;
  }

  std::string source() {
    const size_t n = number();
    if (!n || at_ + n > s_.size()) throw Bad{};
    const std::string r(s_.substr(at_, n));
    at_ += n;
    return r.starts_with("_GLOBAL__N") ? "(anonymous)" : r;
  }

  // scope: içinde bulunduğu sınıfın adı (kurucu için)
  std::string unqualified(const std::string& scope) {
    Deep q(deep_);
    eat('L');  // iç bağlantı
    const char c = peek();
    if (isdigit((u8)c)) return tags(source());
    if (c == 'C' && (isdigit((u8)peek(1)) || peek(1) == 'I')) {
      at_++;
      const bool inh = eat('I');
      if (!isdigit((u8)peek())) throw Bad{};
      at_++;
      if (inh) type();
      ctorName_ = true;
      return tags(bare(scope));
    }
    if (c == 'D' && isdigit((u8)peek(1))) {
      const char k = peek(1);
      at_ += 2, ctorName_ = true;
      return tags(k == '0' ? "`scalar deleting destructor'" : "~" + bare(scope));
    }
    if (eat("DC")) {  // auto [a, b]
      std::string r;
      while (!eat('E')) r += (r.empty() ? "" : ", ") + source();
      return "[" + r + "]";
    }
    if (eat("Ut")) {
      const size_t n = peek() == '_' ? 0 : number() + 1;
      need('_');
      return tags(std::format("`unnamed{}'", n + 1));
    }
    if (eat("Ul")) {
      std::string p;
      while (!eat('E')) {
        const std::string t = type();
        if (t != "void") p += (p.empty() ? "" : ", ") + t;
      }
      const size_t n = peek() == '_' ? 0 : number() + 1;
      need('_');
      return tags(std::format("<lambda_{}>", n + 1));
    }
    return tags(oper());
  }

  std::string oper() {
    static const std::unordered_map<std::string_view, const char*> m = {
        {"nw", " new"}, {"na", " new[]"}, {"dl", " delete"}, {"da", " delete[]"}, {"aw", " co_await"}, {"ps", "+"}, {"ng", "-"}, {"ad", "&"}, {"de", "*"}, {"co", "~"}, {"pl", "+"}, {"mi", "-"}, {"ml", "*"}, {"dv", "/"}, {"rm", "%"},
        {"an", "&"}, {"or", "|"}, {"eo", "^"}, {"aS", "="}, {"pL", "+="}, {"mI", "-="}, {"mL", "*="}, {"dV", "/="}, {"rM", "%="}, {"aN", "&="}, {"oR", "|="}, {"eO", "^="}, {"ls", "<<"}, {"rs", ">>"}, {"lS", "<<="}, {"rS", ">>="},
        {"eq", "=="}, {"ne", "!="}, {"lt", "<"}, {"gt", ">"}, {"le", "<="}, {"ge", ">="}, {"ss", "<=>"}, {"nt", "!"}, {"aa", "&&"}, {"oo", "||"}, {"pp", "++"}, {"mm", "--"}, {"cm", ","}, {"pm", "->*"}, {"pt", "->"}, {"cl", "()"}, {"ix", "[]"}, {"qu", "?"}};
    if (eat("cv")) {
      conv_ = true;
      return "operator " + type();
    }
    if (eat("li")) return "operator\"\"" + source();
    if (peek() == 'v' && isdigit((u8)peek(1))) return at_ += 2, "operator " + source();
    const auto it = m.find(s_.substr(at_, 2));
    if (it == m.end()) throw Bad{};
    at_ += 2;
    return std::string("operator") + it->second;
  }

  T substitution() {
    need('S');
    static const std::pair<char, const char*> k[] = {{'a', "std::allocator"}, {'b', "std::basic_string"}, {'s', "std::string"}, {'i', "std::istream"}, {'o', "std::ostream"}, {'d', "std::iostream"}};
    for (auto& [c, n] : k)
      if (eat(c)) return {tags(n), ""};
    const size_t n = seq();
    if (n >= subs_.size()) throw Bad{};
    again_.spend(subs_[n].size());
    return subs_[n];
  }
  T templateParam() {
    need('T');
    if (eat('L')) number(), need('_');
    const size_t n = seq();
    if (!args_ || n >= args_->size()) return {std::format("auto{}", n), ""};  // dönüştürme işleçlerinde argümanlar sonra gelir
    again_.spend((*args_)[n].size());
    return (*args_)[n];
  }

  std::string templateArgs() {
    Deep q(deep_);
    need('I');
    std::vector<T> a;
    while (!eat('E')) {
      if (at_ >= s_.size()) throw Bad{};
      if (peek() == 'J') {  // paket
        at_++;
        while (!eat('E')) a.push_back(arg());
        continue;
      }
      a.push_back(arg());
    }
    std::string r = "<";
    for (auto& x : a) r += (r.size() > 1 ? ", " : "") + x.text();
    args_ = std::make_shared<const std::vector<T>>(std::move(a));
    return r + ">";
  }
  T arg() {
    if (peek() == 'L') return {literal(), ""};
    if (eat('X')) {
      const std::string e = expression();
      need('E');
      return {e, ""};
    }
    if (peek() == 'T' && (peek(1) == 'y' || peek(1) == 'n' || peek(1) == 't' || peek(1) == 'p')) throw Bad{};
    return typeOf();
  }

  std::string literal() {
    need('L');
    if (eat("_Z") || eat('Z')) {
      const std::string r = encoding(false);
      need('E');
      return r;
    }
    const char k = peek();
    const std::string t = type();
    std::string v;
    while (peek() != 'E') {
      if (at_ >= s_.size()) throw Bad{};
      v += s_[at_++];
    }
    need('E');
    if (v.starts_with("n")) v[0] = '-';
    if (k == 'b') return v == "0" ? "false" : "true";
    if (k == 'D' || v.empty()) return v.empty() ? "nullptr" : v;
    if (k == 'i') return v;
    if (k == 'j') return v + "u";
    if (k == 'l' || k == 'x') return v;
    if (k == 'm' || k == 'y') return v + "u";
    return "(" + t + ")" + v;
  }

  // Şablon argümanlarındaki ifadeler: okunur olması yeter
  std::string expression() {
    Deep q(deep_);
    if (peek() == 'L') return literal();
    if (peek() == 'T') return templateParam().text();
    if (peek() == 'f' && (peek(1) == 'p' || peek(1) == 'L')) {
      at_ = s_.find('_', at_);
      if (at_ == s_.npos) throw Bad{};
      at_++;
      return "arg";
    }
    if (eat("cl") || eat("cp")) {
      std::string f = expression(), a;
      while (!eat('E')) a += (a.empty() ? "" : ", ") + expression();
      return f + "(" + a + ")";
    }
    if (eat("cv")) {
      const std::string t = type();
      if (eat('_')) {
        std::string a;
        while (!eat('E')) a += (a.empty() ? "" : ", ") + expression();
        return t + "(" + a + ")";
      }
      return t + "(" + expression() + ")";
    }
    if (eat("st") || eat("ti")) return "sizeof(" + type() + ")";
    if (eat("sz") || eat("te")) return "sizeof(" + expression() + ")";
    if (eat("sZ")) return "sizeof...(" + expression() + ")";
    if (eat("sp")) return expression() + "...";
    if (eat("nx")) return "noexcept(" + expression() + ")";
    if (eat("dt")) { const std::string a = expression(); return a + "." + expression(); }
    if (eat("pt")) { const std::string a = expression(); return a + "->" + expression(); }
    if (eat("il") || eat("tl")) {
      std::string t, a;
      if (s_[at_ - 2] == 't') t = type();
      while (!eat('E')) a += (a.empty() ? "" : ", ") + expression();
      return t + "{" + a + "}";
    }
    if (eat("sr")) {
      std::string t = eat('N') ? type() : type();
      while (isdigit((u8)peek())) t += "::" + source();
      if (peek() == 'I') t += templateArgs();
      eat('E');
      return t;
    }
    if (eat("on")) {
      std::string r = oper();
      if (peek() == 'I') r += templateArgs();
      return r;
    }
    if (isdigit((u8)peek())) {
      std::string r = source();
      if (peek() == 'I') r += templateArgs();
      return r;
    }
    if (eat("qu")) {
      const std::string a = expression(), b = expression();
      return a + " ? " + b + " : " + expression();
    }
    const std::string o = oper().substr(8);
    static const std::unordered_set<std::string> one = {"~", "!"};
    const std::string a = expression();
    if (one.count(o)) return o + a;
    return "(" + a + " " + o + " " + expression() + ")";
  }

  std::string type() { return typeOf().text(); }
  T typeOf() {
    Deep q(deep_);
    static const std::unordered_map<char, const char*> basic = {
        {'v', "void"}, {'w', "wchar_t"}, {'b', "bool"}, {'c', "char"}, {'a', "signed char"}, {'h', "unsigned char"}, {'s', "short"}, {'t', "unsigned short"}, {'i', "int"}, {'j', "unsigned int"}, {'l', "long"}, {'m', "unsigned long"},
        {'x', "long long"}, {'y', "unsigned long long"}, {'n', "__int128"}, {'o', "unsigned __int128"}, {'f', "float"}, {'d', "double"}, {'e', "long double"}, {'g', "__float128"}, {'z', "..."}};
    const char c = peek();
    if (c == 'u' && isdigit((u8)peek(1))) {
      at_++;
      std::string r = source();
      if (peek() == 'I') r += templateArgs();
      push(r);
      return {r, ""};
    }
    if (auto it = basic.find(c); it != basic.end()) return at_++, T{it->second, ""};
    if (c == 'D') {
      static const std::unordered_map<char, const char*> d = {{'d', "decimal64"}, {'e', "decimal128"}, {'f', "decimal32"}, {'h', "half"}, {'i', "char32_t"}, {'s', "char16_t"}, {'u', "char8_t"}, {'a', "auto"}, {'c', "decltype(auto)"}, {'n', "std::nullptr_t"}};
      if (auto it = d.find(peek(1)); it != d.end()) return at_ += 2, T{it->second, ""};
      if (peek(1) == 'p') {  // paket açılımı
        at_ += 2;
        const T r = typeOf();
        return push(r), r;
      }
      if (peek(1) == 't' || peek(1) == 'T') {
        at_ += 2;
        T r{"decltype(" + expression() + ")", ""};
        need('E');
        return push(r), r;
      }
      if (peek(1) == 'v') {
        at_ += 2;
        const std::string n = std::to_string(number());
        need('_');
        T r{type() + " __vector(" + n + ")", ""};
        return push(r), r;
      }
      if (peek(1) == 'F') {
        at_ += 2;
        const size_t n = number();
        eat('x'), need('_');
        return {std::format("_Float{}", n), ""};
      }
      if (peek(1) == 'B' || peek(1) == 'U') {
        const bool u = peek(1) == 'U';
        at_ += 2;
        const size_t n = number();
        need('_');
        return {std::format("{}_BitInt({})", u ? "unsigned " : "", n), ""};
      }
      if (peek(1) != 'o' && peek(1) != 'O' && peek(1) != 'w' && peek(1) != 'x') throw Bad{};
    }
    T r;
    // Tip adının içindeki şablon argümanları, T_ ile anılan dıştakileri ezmesin
    struct Keep {
      Args &a, was;
      explicit Keep(Args& x) : a(x), was(x) {}
      ~Keep() { a = std::move(was); }
    } keep(args_);
    switch (c) {
      case 'r': case 'V': case 'K': {
        const std::string q2 = qualifiers();
        T t = typeOf();
        if (t.fn) r = t, r.r += q2;
        else r = {t.l + q2 + t.r, "", false};
        break;
      }
      case 'P': case 'R': case 'O': {
        at_++;
        const T t = typeOf();
        const std::string m = c == 'P' ? "*" : c == 'R' ? "&" : "&&";
        r = t.fn ? T{t.l + " (" + m, ")" + t.r} : T{t.l + m, t.r};
        break;
      }
      case 'C': case 'G': at_++, r = typeOf(), r.l += c == 'C' ? " _Complex" : " _Imaginary"; break;
      case 'U': {
        at_++;
        const std::string n = source();
        if (peek() == 'I') templateArgs();
        r = typeOf();
        break;
      }
      case 'F': case 'D': r = function(); break;
      case 'A': {
        at_++;
        std::string n;
        if (isdigit((u8)peek())) n = std::to_string(number());
        else if (peek() != '_') n = expression();
        need('_');
        const T t = typeOf();
        r = {t.l, "[" + n + "]" + t.r, true};
        break;
      }
      case 'M': {
        at_++;
        const std::string k = type();
        const T t = typeOf();
        r = t.fn ? T{t.l + " (" + k + "::*", ")" + t.r} : T{t.l + " " + k + "::*", t.r};
        break;
      }
      case 'T':
        if (peek(1) == 's' || peek(1) == 'u' || peek(1) == 'e') { at_ += 2, r = {name(nullptr), ""}; break; }
        r = templateParam();
        if (peek() == 'I') push(r), r = {r.text() + templateArgs(), ""};
        break;
      case 'S':
        if (peek(1) != 't') {
          r = substitution();
          if (peek() != 'I') return r;
          r = {r.text() + templateArgs(), ""};
          break;
        }
        [[fallthrough]];
      default: {
        const bool e = endsTemplate_, k = ctorName_, v = conv_;
        r = {name(nullptr), ""};
        endsTemplate_ = e, ctorName_ = k, conv_ = v;
      }
    }
    push(r);
    return r;
  }
  T function() {
    if (eat("Do")) {
    } else if (eat("DO")) {
      expression(), need('E');
    } else if (eat("Dw")) {
      while (!eat('E')) type();
    }
    eat("Dx");
    need('F');
    eat('Y');
    const std::string ret = type();
    std::string p, q;
    while (!eat('E')) {
      if (eat("RE")) { q = " &"; break; }
      if (eat("OE")) { q = " &&"; break; }
      const std::string x = type();
      if (x != "void") p += (p.empty() ? "" : ", ") + x;
    }
    return {ret, "(" + p + ")" + q, true};
  }
};

// ---------------------------------------------------------------- Rust

// Eski biçim: _ZN4core3fmt9Formatter9write_str17h0123456789abcdefE
std::string rustLegacy(std::string_view s) {
  if (!s.starts_with("_ZN") || !s.ends_with("E")) return "";
  s = s.substr(3, s.size() - 4);
  const std::string_view whole = s;
  std::vector<std::string_view> part;
  while (!s.empty()) {
    size_t n = 0, i = 0;
    while (i < s.size() && isdigit((u8)s[i])) n = n * 10 + (size_t)(s[i++] - '0');
    if (!i || !n || n > s.size() - i) return "";
    part.push_back(s.substr(i, n)), s.remove_prefix(i + n);
  }
  if (part.size() < 2) return "";
  const std::string_view h = part.back();
  if (h.size() == 17 && h[0] == 'h' && h.find_first_not_of("0123456789abcdef", 1) == h.npos) part.pop_back();
  else if (whole.find('$') == whole.npos) return "";  // özeti yoksa Rust olduğu ancak kaçışlardan anlaşılır
  std::string r;
  for (std::string_view p : part) {
    if (!r.empty()) r += "::";
    if (p.starts_with("_$")) p.remove_prefix(1);
    for (size_t i = 0; i < p.size();) {
      if (p.compare(i, 2, "..") == 0) { r += "::", i += 2; continue; }
      if (p[i] == '.') { r += '.', i++; continue; }
      if (p[i] != '$') { r += p[i++]; continue; }
      const size_t j = p.find('$', i + 1);
      if (j == p.npos) return "";
      const std::string_view e = p.substr(i + 1, j - i - 1);
      static const std::unordered_map<std::string_view, const char*> m = {{"SP", "@"}, {"BP", "*"}, {"RF", "&"}, {"LT", "<"}, {"GT", ">"}, {"LP", "("}, {"RP", ")"}, {"C", ","}};
      if (auto it = m.find(e); it != m.end()) r += it->second;
      else if (e.size() > 1 && e[0] == 'u') {
        const u32 c = (u32)strtoul(std::string(e.substr(1)).c_str(), nullptr, 16);
        if (c < 0x20 || c > 0xFFFF) return "";
        r += toUtf8(std::wstring(1, (wchar_t)c));
      } else {
        return "";
      }
      i = j + 1;
    }
  }
  return r;
}

// Yeni biçim (v0): _RNvCs1234_7mycrate3foo
class RustV0 {
 public:
  explicit RustV0(std::string_view s) : s_(s) {}
  std::string run() {
    if (isdigit((u8)peek())) number();  // biçim sürümü
    std::string r = path(true);
    if (at_ < s_.size() && isupper((u8)peek())) {  // hangi crate içinde açıldığı
      mute_++, path(false), mute_--;
    }
    if (at_ < s_.size() && s_[at_] != '.' && s_[at_] != '$') throw Bad{};
    return s_.size() - at_ < 20 ? r + std::string(s_.substr(at_)) : r;
  }

 private:
  std::string_view s_;
  size_t at_ = 0;
  int deep_ = 0, mute_ = 0;
  Budget again_{1 << 16};
  u64 life_ = 0;
  struct Deep {
    int& n;
    explicit Deep(int& x) : n(x) { if (++n > 200) throw Bad{}; }
    ~Deep() { n--; }
  };
  char peek() const { return at_ < s_.size() ? s_[at_] : 0; }
  bool eat(char c) { return peek() == c ? at_++, true : false; }
  char next() { return at_ < s_.size() ? s_[at_++] : throw Bad{}; }
  u64 number() {
    if (eat('0')) return 0;
    if (!isdigit((u8)peek())) throw Bad{};
    u64 n = 0;
    while (isdigit((u8)peek())) n = n * 10 + (u64)(s_[at_++] - '0');
    return n;
  }
  u64 base62() {
    if (eat('_')) return 0;
    u64 n = 0;
    while (!eat('_')) {
      const char c = next();
      n = n * 62 + (u64)(isdigit((u8)c) ? c - '0' : islower((u8)c) ? c - 'a' + 10 : isupper((u8)c) ? c - 'A' + 36 : throw Bad{});
    }
    return n + 1;
  }
  u64 optional(char tag) { return eat(tag) ? base62() + 1 : 0; }
  template <class F>
  std::string back(F fn) {
    const size_t start = at_ - 1, to = (size_t)base62();
    if (to >= start) throw Bad{};
    if (mute_) return "";
    const size_t was = std::exchange(at_, to);
    std::string r = fn();
    again_.spend(r.size());
    at_ = was;
    return r;
  }
  static std::string punycode(std::string_view s) {
    if (s.size() > 1000) return std::string(s);  // her harf araya eklenir: süre uzunluğun karesiyle artar
    const size_t k = s.rfind('_');
    std::u32string out;
    if (k != s.npos)
      for (char c : s.substr(0, k)) out += (char32_t)(u8)c;
    std::string_view in = k == s.npos ? s : s.substr(k + 1);
    u32 n = 128, i = 0, bias = 72;
    bool first = true;
    for (size_t p = 0; p < in.size();) {
      const u32 old = i;
      for (u32 w = 1, q = 36;; q += 36) {
        if (p >= in.size()) return std::string(s);
        const char c = in[p++];
        const u32 d = islower((u8)c) ? (u32)(c - 'a') : isdigit((u8)c) ? (u32)(c - '0' + 26) : 99;
        if (d == 99) return std::string(s);
        i += d * w;
        const u32 t = q <= bias ? 1 : q >= bias + 26 ? 26 : q - bias;
        if (d < t) break;
        w *= 36 - t;
      }
      const u32 len = (u32)out.size() + 1;
      u32 delta = first ? (i - old) / 700 : (i - old) / 2, q = 0;
      first = false;
      for (delta += delta / len; delta > 455; q += 36) delta /= 35;
      bias = q + 36 * delta / (delta + 38);
      n += i / len, i %= len;
      if (i > out.size() || n > 0xFFFF) return std::string(s);
      out.insert(out.begin() + i++, (char32_t)n);
    }
    std::wstring w;
    for (char32_t c : out) w += (wchar_t)c;
    return toUtf8(w);
  }
  std::string ident() {
    const bool puny = eat('u');
    const size_t n = (size_t)number();
    eat('_');
    if (n > s_.size() - at_) throw Bad{};
    const std::string_view r = s_.substr(at_, n);
    at_ += n;
    return puny ? punycode(r) : std::string(r);
  }
  std::string path(bool value) {
    Deep q(deep_);
    switch (next()) {
      case 'C': return optional('s'), ident();
      case 'M': return optional('s'), mute_++, path(false), mute_--, "<" + type() + ">";
      case 'X': {
        optional('s'), mute_++, path(false), mute_--;
        const std::string t = type();
        return "<" + t + " as " + path(false) + ">";
      }
      case 'Y': {
        const std::string t = type();
        return "<" + t + " as " + path(false) + ">";
      }
      case 'N': {
        const char ns = next();
        const std::string p = path(value);
        const u64 d = optional('s');
        const std::string n = ident();
        if (isupper((u8)ns)) return p + "::{" + (ns == 'C' ? "closure" : ns == 'S' ? "shim" : std::string(1, ns)) + (n.empty() ? "" : ":" + n) + std::format("#{}}}", d);
        return n.empty() ? p : p + "::" + n;
      }
      case 'I': {
        std::string p = path(value), a;
        while (!eat('E')) a += (a.empty() ? "" : ", ") + generic();
        return p + (value ? "::<" : "<") + a + ">";
      }
      case 'B': return back([&] { return path(value); });
      default: throw Bad{};
    }
  }
  std::string generic() {
    if (eat('L')) return lifetime(base62());
    if (eat('K')) return constant();
    return type();
  }
  std::string lifetime(u64 k) const { return !k || k > life_ ? "'_" : std::string("'") + (char)('a' + (life_ - k) % 26); }
  std::string type() {
    Deep q(deep_);
    static const std::unordered_map<char, const char*> basic = {{'a', "i8"}, {'b', "bool"}, {'c', "char"}, {'d', "f64"}, {'e', "str"}, {'f', "f32"}, {'h', "u8"}, {'i', "isize"}, {'j', "usize"}, {'l', "i32"}, {'m', "u32"},
                                                                {'n', "i128"}, {'o', "u128"}, {'p', "_"}, {'s', "i16"}, {'t', "u16"}, {'u', "()"}, {'v', "..."}, {'x', "i64"}, {'y', "u64"}, {'z', "!"}};
    const char c = next();
    if (auto it = basic.find(c); it != basic.end()) return it->second;
    switch (c) {
      case 'R': case 'Q':
        if (eat('L')) base62();
        return (c == 'R' ? "&" : "&mut ") + type();
      case 'P': return "*const " + type();
      case 'O': return "*mut " + type();
      case 'A': {
        const std::string t = type();
        return "[" + t + "; " + constant() + "]";
      }
      case 'S': return "[" + type() + "]";
      case 'T': {
        std::string a;
        int n = 0;
        while (!eat('E')) a += (n++ ? ", " : "") + type();
        return "(" + a + (n == 1 ? ",)" : ")");
      }
      case 'F': {
        const u64 old = life_;
        life_ += optional('G');
        std::string r = eat('U') ? "unsafe " : "";
        if (eat('K')) r += "extern \"" + (eat('C') ? std::string("C") : ident()) + "\" ";
        r += "fn(";
        for (int n = 0; !eat('E'); n++) r += (n ? ", " : "") + type();
        r += ")";
        const std::string t = type();
        life_ = old;
        return t == "()" ? r : r + " -> " + t;
      }
      case 'D': {
        const u64 old = life_;
        life_ += optional('G');
        std::string r;
        while (!eat('E')) {
          std::string p = path(false), extra;
          while (eat('p')) {
            const std::string n = ident();
            extra += (extra.empty() ? "" : ", ") + n + " = " + type();
          }
          if (!extra.empty()) p = p.ends_with(">") ? p.substr(0, p.size() - 1) + ", " + extra + ">" : p + "<" + extra + ">";
          r += (r.empty() ? "" : " + ") + p;
        }
        life_ = old;
        if (!eat('L')) throw Bad{};
        base62();
        return "dyn " + r;
      }
      case 'B': return back([&] { return type(); });
      case 'W': {
        const std::string t = type();
        return t + " is " + pattern();
      }
      default: at_--; return path(false);
    }
  }
  // Sabit değerli jenerikler: sayı, harf, metin, dizi, demet, yapı (Ghidra'nın RustDemanglerV0'ından)
  std::string digits() {
    std::string h;
    while (!eat('_')) {
      const char c = next();
      if (!isxdigit((u8)c)) throw Bad{};
      h += c;
    }
    return h;
  }
  static std::string quoted(const std::string& s, char q) {
    std::string r(1, q);
    for (char c : s) {
      if (c == '\n') r += "\\n";
      else if (c == '\t') r += "\\t";
      else if (c == '\r') r += "\\r";
      else if (c == '\0') r += "\\0";
      else if (c == '\\' || c == q) r += '\\', r += c;
      else if ((u8)c < 0x20) r += std::format("\\u{{{:x}}}", (u8)c);
      else r += c;
    }
    return r + q;
  }
  std::string text() {
    const std::string h = digits();
    if (h.size() & 1) throw Bad{};
    std::string r;
    for (size_t i = 0; i < h.size(); i += 2) r += (char)strtoul(h.substr(i, 2).c_str(), nullptr, 16);
    return quoted(r, '"');
  }
  std::string list(char open, char close, bool tuple = false) {
    std::string r(1, open);
    int n = 0;
    while (!eat('E')) r += (n++ ? ", " : "") + constant(true);
    return r + (tuple && n == 1 ? "," : "") + close;  // tek öğeli demet: (0,)
  }
  std::string constant(bool inner = false) {
    Deep q(deep_);
    auto wrap = [&](const std::string& r) { return inner ? r : "{" + r + "}"; };
    const char t = next();
    switch (t) {
      case 'B': return back([&] { return constant(inner); });
      case 'p': return "_";
      case 'e': return wrap("*" + text());
      case 'R': case 'Q':
        if (t == 'R' && eat('e')) return text();
        return wrap((t == 'R' ? "&" : "&mut ") + constant(true));
      case 'A': return wrap(list('[', ']'));
      case 'T': return wrap(list('(', ')', true));
      case 'V': {
        std::string r = path(true);
        const char k = next();
        if (k == 'T') r += list('(', ')');
        else if (k == 'S') {
          r += " { ";
          for (int n = 0; !eat('E'); n++) {
            optional('s');
            const std::string f = ident();
            r += (n ? ", " : "") + f + ": " + constant(true);
          }
          r += " }";
        } else if (k != 'U') throw Bad{};
        return wrap(r);
      }
      default: break;
    }
    if (!strchr("hstmyojalxnibc", t)) throw Bad{};
    const bool neg = eat('n');
    const std::string h = digits();
    if (h.size() > 16) return "0x" + h;
    const u64 v = h.empty() ? 0 : strtoull(h.c_str(), nullptr, 16);
    if (t == 'b') return v ? "true" : "false";
    if (t == 'c' && v < 0x110000) {
      const wchar_t two[] = {(wchar_t)(0xD800 + ((v - 0x10000) >> 10)), (wchar_t)(0xDC00 + (v & 0x3FF))};
      return quoted(toUtf8(v < 0x10000 ? std::wstring(1, (wchar_t)v) : std::wstring(two, 2)), '\'');
    }
    return (neg ? "-" : "") + std::to_string(v);
  }
  std::string pattern() {
    Deep q(deep_);
    const char t = next();
    if (t == 'N') return "!null";
    if (t == 'R') {
      const std::string a = constant();
      return a + "..=" + constant();
    }
    if (t != 'O') throw Bad{};
    std::string r = pattern();
    while (!eat('E')) r += " | " + pattern();
    return r;
  }
};

// "<app::Hesap as core::fmt::Debug>::fmt" okunur; iç içe jenerikler ise adı uzatır: 160 harften uzunsa içleri kısaltılır
std::string trimGenerics(std::string s) {
  for (int keep = 2; keep >= 1 && s.size() > 160; keep--) {
    std::string r;
    int d = 0;
    for (size_t i = 0; i < s.size(); i++) {
      const char c = s[i];
      const bool arrow = c == '>' && i && (s[i - 1] == '-' || s[i - 1] == '=');
      if (c == '<' && ++d > keep && d == keep + 1) r += "<..";
      if (d <= keep) r += c;
      if (c == '>' && !arrow && d > 0 && d-- == keep + 1) r += '>';
    }
    s = std::move(r);
  }
  return s;
}

}  // namespace

// "_ZN3app4mainEv", "__ZN3app4mainEv" (32 bit), "_RNvC3app4main"; başka bir şeyse boş. params: "(int, char*)"
std::string demangleItanium(std::string_view s, std::string* params) {
  if (params) params->clear();
  if (s.starts_with("__Z") || s.starts_with("__R")) s.remove_prefix(1);
  if (s.size() < 4 || s[0] != '_' || s.size() > 20000) return "";
  // Bağlayıcının ve LLVM'in eklediği kuyruklar
  if (const size_t k = s.find(".llvm."); k != s.npos) s = s.substr(0, k);
  try {
    if (s[1] == 'R') return trimGenerics(RustV0(s.substr(2)).run());
    if (s[1] != 'Z') return "";
    if (std::string r = rustLegacy(s); !r.empty()) return trimGenerics(r);
    Itanium d(s.substr(2));
    const std::string r = d.run();
    if (params) *params = d.params + d.tail;
    return shortStd(r);
  } catch (Bad&) {
    return "";
  }
}
// RTTI'daki tip adı: "N3app5HesapE" -> "app::Hesap", "St6vectorIiSaIiEE" -> "std::vector<int>"
std::string demangleItaniumType(std::string_view s) {
  if (s.starts_with("*")) s.remove_prefix(1);
  if (s.empty() || s.size() > 4000) return "";
  try {
    return shortStd(Itanium(s).typeOnly());
  } catch (Bad&) {
    return "";
  }
}

}  // namespace nester
