// Neşter betikleri. Satırlar önce ağaca çevrilir, sonra yürütülür; dilin tanımadığı her satır bir Neşter komutudur.
#include "nester/script.h"

#include <regex>

#include "nester/debugger.h"
#include "nester/listing.h"

namespace nester {
namespace {

struct Fault {
  int line;
  std::string text;
};

// ---------------------------------------------------------------- değerler
struct Value {
  enum Kind : u8 { None, Number, Address, Text, List } kind = None;
  i64 n = 0;
  std::string s;
  std::shared_ptr<std::vector<Value>> list;

  static Value num(i64 v) { return {Number, v, {}, {}}; }
  static Value at(u64 v) { return {Address, (i64)v, {}, {}}; }
  static Value text(std::string v) { return {Text, 0, std::move(v), {}}; }
  static Value of(std::vector<Value> v) { return {List, 0, {}, std::make_shared<std::vector<Value>>(std::move(v))}; }
  bool isNum() const { return kind == Number || kind == Address; }
  bool truth() const { return isNum() ? n != 0 : kind == Text ? !s.empty() : kind == List && !list->empty(); }
  std::string str() const {
    switch (kind) {
      case Number: return std::to_string(n);
      case Address: return std::format("{:X}", (u64)n);
      case Text: return s;
      case List: {
        std::string r = "[";
        for (size_t i = 0; i < list->size(); i++) r += (i ? ", " : "") + (*list)[i].str();
        return r + "]";
      }
      default: return {};
    }
  }
};
bool same(const Value& a, const Value& b) {
  if (a.isNum() && b.isNum()) return a.n == b.n;
  if (a.kind != b.kind) return false;
  if (a.kind == Value::Text) return a.s == b.s;
  if (a.kind == Value::List) return a.list->size() == b.list->size() && std::equal(a.list->begin(), a.list->end(), b.list->begin(), same);
  return true;
}

// ---------------------------------------------------------------- ağaç
enum class Op : u8 { Const, Join, Var, Index, Call, List, Neg, Not, Inv, And, Or, BitAnd, BitOr, BitXor, Shl, Shr, Add, Sub, Mul, Div, Mod, Eq, Ne, Lt, Le, Gt, Ge, In, Range };
struct Node {
  Op op = Op::Const;
  Value v;
  std::string name;
  std::vector<Node> kids;
};
struct Stmt {
  enum Kind : u8 { Command, Assign, If, Repeat, Each, While, Break, Next, Print, Function, Return, Exit, Expression } kind = Command;
  int line = 0;
  Node a, b;                        // koşul, liste, değer; atamada b: köşeli ayraç içi
  std::string name;                 // değişken ya da işlev
  Op with = Op::Const;              // += gibi atamanın işlemi
  std::vector<Stmt> body, other;    // gövde, değilse
  std::vector<std::string> params;
};

// Türkçe harfli ve harfsiz yazılış aynıdır: döngü = dongu
std::string fold(std::string_view s) {
  static const std::pair<std::string_view, char> map[] = {{"ç", 'c'}, {"ğ", 'g'}, {"ı", 'i'}, {"ö", 'o'}, {"ş", 's'}, {"ü", 'u'}, {"Ç", 'C'}, {"Ğ", 'G'}, {"İ", 'I'}, {"Ö", 'O'}, {"Ş", 'S'}, {"Ü", 'U'}};
  std::string r;
  for (size_t i = 0; i < s.size();) {
    bool hit = false;
    for (auto& [k, c] : map)
      if (s.substr(i).starts_with(k)) { r += c, i += k.size(), hit = true; break; }
    if (!hit) r += s[i++];
  }
  return r;
}
std::string lower(std::string s) {
  for (char& c : s) c = (char)tolower((u8)c);
  return s;
}
bool letter(char c) { return isalpha((u8)c) || c == '_' || (u8)c >= 0x80; }
bool part(char c) { return letter(c) || isdigit((u8)c); }

class Reader {
 public:
  Reader(std::string_view s, int line) : s_(s), line_(line) {}
  [[noreturn]] void fail(const std::string& t) const { throw Fault{line_, t}; }
  void space() {
    while (i_ < s_.size() && isspace((u8)s_[i_])) i_++;
    if (i_ < s_.size() && s_[i_] == '#') i_ = s_.size();
  }
  bool end() { return space(), i_ >= s_.size(); }
  bool take(std::string_view t) {
    space();
    if (!s_.substr(i_).starts_with(t)) return false;
    if (part(t[0]) && i_ + t.size() < s_.size() && part(s_[i_ + t.size()])) return false;
    return i_ += t.size(), true;
  }
  bool word(std::string_view t) {  // anahtar sözcük; Türkçe harfsiz de olur
    space();
    const size_t was = i_;
    if (const std::string w = lower(name()); w == t) return true;
    return i_ = was, false;
  }
  std::string name() {
    space();
    size_t e = i_;
    if (e < s_.size() && letter(s_[e]))
      while (e < s_.size() && part(s_[e])) e++;
    const std::string r = fold(s_.substr(i_, e - i_));
    return i_ = e, r;
  }
  void need(std::string_view t) {
    if (!take(t)) fail(std::format("'{}' bekleniyordu{}", t, i_ < s_.size() ? ": " + std::string(s_.substr(i_, 20)) : ""));
  }
  std::string_view rest() { return space(), s_.substr(i_); }

  Node expression() {
    Node a = both();
    while (word("veya") || take("||")) a = two(Op::Or, std::move(a), both());
    return a;
  }
  // İçinde $ad ve $(ifade) geçebilen yazı
  Node filled(std::string_view t, bool known = false, const std::function<bool(const std::string&)>& has = {}) {
    Node r;
    r.op = Op::Join;
    std::string plain;
    auto flush = [&] {
      if (!plain.empty()) r.kids.push_back({Op::Const, Value::text(std::exchange(plain, {})), {}, {}});
    };
    for (size_t i = 0; i < t.size();) {
      if (t[i] != '$' || i + 1 >= t.size()) { plain += t[i++]; continue; }
      if (t[i + 1] == '$') { plain += '$', i += 2; continue; }
      if (t[i + 1] == '(') {
        size_t e = i + 2;
        char q = 0;
        for (int d = 1; e < t.size(); e++) {
          if (q) { if (t[e] == '\\') e++; else if (t[e] == q) q = 0; continue; }
          if (t[e] == '"' || t[e] == '\'') q = t[e];
          else if (t[e] == '(') d++;
          else if (t[e] == ')' && !--d) break;
        }
        if (e >= t.size()) fail("$( kapanmıyor");
        Reader in(t.substr(i + 2, e - i - 2), line_);
        flush(), r.kids.push_back(in.expression());
        if (!in.end()) in.fail("fazlalık: " + std::string(in.rest()));
        i = e + 1;
        continue;
      }
      size_t e = i + 1;
      if (letter(t[e]))
        while (e < t.size() && part(t[e])) e++;
      const std::string n = fold(t.substr(i + 1, e - i - 1));
      if (n.empty() || (known && !has(n))) { plain += t[i++]; continue; }
      flush(), r.kids.push_back({Op::Var, {}, n, {}}), i = e;
    }
    flush();
    if (r.kids.empty()) return {Op::Const, Value::text({}), {}, {}};
    if (r.kids.size() == 1 && r.kids[0].op == Op::Const) return std::move(r.kids[0]);
    return r;
  }

 private:
  std::string_view s_;
  size_t i_ = 0;
  int line_, deep_ = 0;

  static Node two(Op op, Node a, Node b) {
    Node r;
    r.op = op, r.kids.push_back(std::move(a)), r.kids.push_back(std::move(b));
    return r;
  }
  static Node one(Op op, Node a) {
    Node r;
    r.op = op, r.kids.push_back(std::move(a));
    return r;
  }
  Node both() {
    Node a = negated();
    while (word("ve") || take("&&")) a = two(Op::And, std::move(a), negated());
    return a;
  }
  Node negated() {
    if (word("degil")) return one(Op::Not, negated());
    if (space(), i_ < s_.size() && s_[i_] == '!' && !s_.substr(i_).starts_with("!=")) return i_++, one(Op::Not, negated());
    return compared();
  }
  Node compared() {
    Node a = range();
    for (;;) {
      Op op;
      if (take("==")) op = Op::Eq;
      else if (take("!=")) op = Op::Ne;
      else if (take("<=")) op = Op::Le;
      else if (take(">=")) op = Op::Ge;
      else if (space(), s_.substr(i_).starts_with("<<") || s_.substr(i_).starts_with(">>")) return a;
      else if (take("<")) op = Op::Lt;
      else if (take(">")) op = Op::Gt;
      else if (word("icinde")) op = Op::In;
      else return a;
      a = two(op, std::move(a), range());
    }
  }
  Node range() {
    Node a = bits();
    if (take("..")) a = two(Op::Range, std::move(a), bits());
    return a;
  }
  Node bits() {
    Node a = shifted();
    for (;;) {
      if (space(), s_.substr(i_).starts_with("&&") || s_.substr(i_).starts_with("||")) return a;
      if (take("&")) a = two(Op::BitAnd, std::move(a), shifted());
      else if (take("|")) a = two(Op::BitOr, std::move(a), shifted());
      else if (take("^")) a = two(Op::BitXor, std::move(a), shifted());
      else return a;
    }
  }
  Node shifted() {
    Node a = summed();
    for (;;) {
      if (take("<<")) a = two(Op::Shl, std::move(a), summed());
      else if (take(">>")) a = two(Op::Shr, std::move(a), summed());
      else return a;
    }
  }
  Node summed() {
    Node a = product();
    for (;;) {
      if (take("+")) a = two(Op::Add, std::move(a), product());
      else if (take("-")) a = two(Op::Sub, std::move(a), product());
      else return a;
    }
  }
  Node product() {
    Node a = signed_();
    for (;;) {
      if (take("*")) a = two(Op::Mul, std::move(a), signed_());
      else if (take("/")) a = two(Op::Div, std::move(a), signed_());
      else if (take("%")) a = two(Op::Mod, std::move(a), signed_());
      else return a;
    }
  }
  Node signed_() {
    if (take("-")) return one(Op::Neg, signed_());
    if (take("~")) return one(Op::Inv, signed_());
    return postfix();
  }
  Node postfix() {
    Node a = primary();
    while (i_ < s_.size() && s_[i_] == '[') {
      i_++;
      Node k = expression();
      need("]");
      a = two(Op::Index, std::move(a), std::move(k));
    }
    return a;
  }
  std::vector<Node> until(std::string_view close) {
    std::vector<Node> v;
    if (take(close)) return v;
    do v.push_back(expression());
    while (take(","));
    need(close);
    return v;
  }
  Node primary() {
    if (++deep_ > 200) fail("ifade çok derin");
    struct Out { int& d; ~Out() { d--; } } out{deep_};
    if (end()) fail("ifade yarım kalmış");
    const char c = s_[i_];
    Node r;
    if (isdigit((u8)c)) {
      const bool hex = c == '0' && i_ + 1 < s_.size() && (s_[i_ + 1] == 'x' || s_[i_ + 1] == 'X');
      size_t e = i_ + (hex ? 2 : 0);
      while (e < s_.size() && isxdigit((u8)s_[e])) e++;
      const std::string t(s_.substr(i_, e - i_));
      if (e < s_.size() && part(s_[e])) fail("sayı değil: " + t + s_[e]);
      if (!hex && t.find_first_not_of("0123456789") != t.npos) fail("onaltılı sayının başına 0x yazılır: 0x" + t);
      return i_ = e, r.v = Value::num((i64)strtoull(t.c_str(), nullptr, hex ? 16 : 10)), r;
    }
    if (c == '"' || c == '\'') {
      std::string t;
      size_t e = i_ + 1;
      for (; e < s_.size() && s_[e] != c; e++) {
        if (s_[e] != '\\' || e + 1 >= s_.size()) { t += s_[e]; continue; }
        const char k = s_[++e];
        t += k == 'n' ? '\n' : k == 't' ? '\t' : k == 'r' ? '\r' : k == '0' ? '\0' : k;
        if (k == '$' && c == '"') t += '$';
        if (!strchr("ntr0\\\"'$", k)) t.back() = '\\', t += k;  // düzenli ifadeler: "\d+"
      }
      if (e >= s_.size()) fail("tırnak kapanmıyor");
      i_ = e + 1;
      return c == '"' ? filled(t) : (r.v = Value::text(t), r);
    }
    if (take("(")) return r = expression(), need(")"), r;
    if (take("[")) return r.op = Op::List, r.kids = until("]"), r;
    if (!letter(c)) fail("beklenmeyen: " + std::string(s_.substr(i_, 12)));
    r.name = name();
    const std::string low = lower(r.name);
    if (low == "dogru") return r.v = Value::num(1), r;
    if (low == "yanlis") return r.v = Value::num(0), r;
    if (low == "yok") return r;
    if (take("(")) return r.op = Op::Call, r.name = low, r.kids = until(")"), r;
    return r.op = Op::Var, r;
  }
};

const std::pair<std::string_view, Stmt::Kind> kWords[] = {
    {"eger", Stmt::If}, {"dongu", Stmt::Repeat}, {"her", Stmt::Each}, {"iken", Stmt::While}, {"kir", Stmt::Break}, {"atla", Stmt::Next},
    {"yaz", Stmt::Print}, {"islev", Stmt::Function}, {"don", Stmt::Return}, {"cikis", Stmt::Exit},
};
std::string firstWord(std::string_view s) {
  size_t e = 0;
  if (!s.empty() && letter(s[0]))
    while (e < s.size() && part(s[e])) e++;
  return e < s.size() && !isspace((u8)s[e]) && s[e] != '"' && s[e] != '(' && s[e] != '#' ? std::string() : lower(fold(s.substr(0, e)));
}
// ad = ..., ad[...] = ..., ad += ... ; eşittirin yeri, değilse npos
size_t assignment(std::string_view s) {
  size_t i = 0;
  if (s.empty() || !letter(s[0])) return s.npos;
  while (i < s.size() && part(s[i])) i++;
  if (i < s.size() && s[i] == '[') {
    int d = 0;
    for (; i < s.size(); i++) {
      if (s[i] == '[') d++;
      if (s[i] == ']' && !--d) break;
    }
    if (i++ >= s.size()) return s.npos;
  }
  while (i < s.size() && s[i] == ' ') i++;
  if (i + 1 < s.size() && strchr("+-*/%&|^", s[i]) && s[i + 1] == '=') return i + 1;
  return i < s.size() && s[i] == '=' && s.substr(i, 2) != "==" ? i : s.npos;
}
Stmt::Kind kindOf(std::string_view s) {
  if (assignment(s) != s.npos) return Stmt::Assign;
  const std::string w = firstWord(s);
  for (auto& [k, v] : kWords)
    if (w == k) return v;
  size_t i = 0;
  while (i < s.size() && part(s[i])) i++;
  return i && i < s.size() && s[i] == '(' && letter(s[0]) ? Stmt::Expression : Stmt::Command;
}

struct Line {
  int no;
  std::string text;
};
std::vector<Line> linesOf(const std::string& text) {
  std::vector<Line> v;
  int no = 0, open = 0;  // tip bildirimi süslü ayraç kapanana dek birkaç satır sürebilir
  for (size_t i = text.starts_with("\xEF\xBB\xBF") ? 3 : 0, j; i < text.size(); i = j + 1) {
    j = std::min(text.find('\n', i), text.size()), no++;
    std::string_view l(text.data() + i, j - i);
    while (!l.empty() && isspace((u8)l.back())) l.remove_suffix(1);
    while (!l.empty() && isspace((u8)l.front())) l.remove_prefix(1);
    const int braces = (int)std::count(l.begin(), l.end(), '{') - (int)std::count(l.begin(), l.end(), '}');
    if (open > 0) { v.back().text += '\n', v.back().text += l, open += braces; continue; }
    if (l.starts_with("> ")) l.remove_prefix(2);
    if (l.empty() || l[0] == '#' || l.starts_with("```")) continue;
    v.push_back({no, std::string(l)});
    if (l.starts_with("tip ")) open = braces;
  }
  return v;
}

class Parser {
 public:
  explicit Parser(std::vector<Line> v) : v_(std::move(v)) {
    for (auto& l : v_) {  // komutlarda yalnız betikte geçen adların önündeki $ değişkendir
      if (const size_t k = assignment(l.text); k != l.text.npos) known_.insert(fold(std::string_view(l.text).substr(0, l.text.find_first_of(" [=+-*/%&|^"))));
      const std::string w = firstWord(l.text);
      if (w != "her" && w != "dongu" && w != "islev") continue;
      Reader r(l.text, l.no);
      r.name();
      if (w == "islev") r.name(), r.take("(");
      do known_.insert(r.name());
      while (r.take(","));
    }
  }
  std::vector<Stmt> all() {
    auto r = block(nullptr);
    if (i_ < v_.size()) throw Fault{v_[i_].no, "fazladan '" + firstWord(v_[i_].text) + "'"};
    return r;
  }

 private:
  std::vector<Line> v_;
  std::set<std::string> known_;
  size_t i_ = 0;
  int deep_ = 0;

  std::vector<Stmt> block(const Stmt* owner) {
    std::vector<Stmt> r;
    if (++deep_ > 60) throw Fault{owner->line, "iç içe çok fazla blok"};
    for (; i_ < v_.size();) {
      const std::string w = firstWord(v_[i_].text);
      if (assignment(v_[i_].text) == std::string::npos && (w == "son" || w == "degilse")) break;
      r.push_back(step());
    }
    deep_--;
    if (owner && i_ >= v_.size()) throw Fault{owner->line, "bloğun 'son' satırı yok"};
    return r;
  }
  void close(const Stmt& s) {
    if (firstWord(v_[i_].text) != "son") throw Fault{v_[i_].no, std::format("'son' bekleniyordu (blok satır {} ile başladı)", s.line)};
    i_++;
  }
  Stmt step() {
    const Line& l = v_[i_++];
    Stmt s;
    s.line = l.no, s.kind = kindOf(l.text);
    Reader r(l.text, l.no);
    auto finish = [&] { if (!r.end()) r.fail("fazlalık: " + std::string(r.rest())); };
    switch (s.kind) {
      case Stmt::Command: s.a = r.filled(l.text, true, [&](const std::string& n) { return known_.count(n) > 0; }); break;
      case Stmt::Assign: {
        s.name = r.name();
        if (r.take("[")) s.b = r.expression(), r.need("]"), s.params.push_back("");
        static const std::pair<const char*, Op> ops[] = {{"+=", Op::Add}, {"-=", Op::Sub}, {"*=", Op::Mul}, {"/=", Op::Div}, {"%=", Op::Mod}, {"&=", Op::BitAnd}, {"|=", Op::BitOr}, {"^=", Op::BitXor}};
        for (auto& [t, o] : ops)
          if (s.with == Op::Const && r.take(t)) s.with = o;
        if (s.with == Op::Const) r.need("=");
        s.a = r.expression(), finish();
        break;
      }
      case Stmt::If:
        r.name(), s.a = r.expression(), finish();
        s.body = block(&s);
        if (firstWord(v_[i_].text) != "degilse") { close(s); break; }
        {
          Reader e(v_[i_].text, v_[i_].no);
          e.name();
          if (e.word("eger")) {  // değilse eğer: aynı 'son' ikisini de kapatır
            v_[i_].text = "eger " + std::string(e.rest());
            s.other.push_back(step());
            break;
          }
          if (!e.end()) e.fail("fazlalık: " + std::string(e.rest()));
          i_++;
          s.other = block(&s), close(s);
        }
        break;
      case Stmt::Repeat:
      case Stmt::Each: {
        r.name();
        // döngü 5 | döngü i = 1..5 | her x: liste
        const std::string_view rest = r.rest();
        const size_t eq = s.kind == Stmt::Each ? 0 : assignment(rest);
        if (s.kind == Stmt::Repeat && r.end()) { s.a.v = Value::num(INT64_MAX); s.body = block(&s), close(s); break; }
        if (eq != rest.npos) {
          s.kind = Stmt::Each, s.name = r.name();
          if (s.name.empty()) r.fail("döngü değişkeninin adı gerekli");
          if (!r.take(":") && !r.take("=") && !r.word("icinde")) r.fail("'her x: liste' biçiminde yazılır");
        }
        s.a = r.expression(), finish();
        s.body = block(&s), close(s);
        break;
      }
      case Stmt::While: r.name(), s.a = r.expression(), finish(), s.body = block(&s), close(s); break;
      case Stmt::Break:
      case Stmt::Next: r.name(), finish(); break;
      case Stmt::Print:
        r.name(), s.a.op = Op::Join;
        if (!r.end()) {
          do {
            if (!s.a.kids.empty()) s.a.kids.push_back({Op::Const, Value::text(" "), {}, {}});
            s.a.kids.push_back(r.expression());
          } while (r.take(","));
        }
        finish();
        break;
      case Stmt::Function:
        r.name(), s.name = lower(r.name());
        if (s.name.empty()) r.fail("işlevin adı gerekli");
        r.need("(");
        if (!r.take(")")) {
          do s.params.push_back(r.name());
          while (r.take(","));
          r.need(")");
        }
        finish(), s.body = block(&s), close(s);
        break;
      case Stmt::Return:
      case Stmt::Exit:
        r.name();
        if (!r.end()) s.a = r.expression();
        finish();
        break;
      case Stmt::Expression: s.a = r.expression(), finish(); break;
      default: break;
    }
    return s;
  }
};

// ---------------------------------------------------------------- yürütme
class Machine {
 public:
  Machine(const ScriptHost& h) : h_(h) {}
  ScriptResult run(const std::vector<Stmt>& v) {
    try {
      std::vector<Value> args;
      for (auto& a : h_.args) args.push_back(Value::text(a));
      globals_["degerler"] = Value::of(std::move(args));
      for (auto& s : v)
        if (s.kind == Stmt::Function) functions_[s.name] = &s;
      switch (block(v)) {
        case Flow::Break:
        case Flow::Next: throw Fault{line_, "'kır' ve 'atla' yalnız döngüde kullanılır"};
        case Flow::Exit: r_.code = back_.isNum() ? (int)back_.n : 0; break;
        case Flow::Return: throw Fault{line_, "'dön' yalnız işlevde kullanılır"};
        default: break;
      }
    } catch (const Fault& f) {
      stop(f.line, f.text);
    } catch (const std::regex_error&) {
      stop(line_, "düzenli ifade anlaşılmadı");
    } catch (const std::bad_alloc&) {
      stop(line_, "bellek yetmedi");
    }
    r_.last = std::move(last_);
    return std::move(r_);
  }

 private:
  enum class Flow : u8 { Go, Break, Next, Return, Exit };
  using Names = std::unordered_map<std::string, Value>;
  using Args = std::vector<Value>;
  struct Builtin {
    int least, most;
    std::function<Value(Machine&, Args&)> f;
  };

  const ScriptHost& h_;
  mutable std::shared_ptr<Session> held_;  // adım bitene dek aynı oturum
  ScriptResult r_;
  Names globals_;
  Names* locals_ = nullptr;
  std::unordered_map<std::string, const Stmt*> functions_;
  Value back_;
  std::string last_;  // olmayan son komutun hatası
  int line_ = 0, deep_ = 0;
  u32 tick_ = 0;
  std::chrono::steady_clock::time_point t0_ = std::chrono::steady_clock::now();

  [[noreturn]] void fail(const std::string& t) const { throw Fault{line_, t}; }
  void check() {
    if ((++tick_ & 0xFF) == 0 && h_.stopped && h_.stopped()) fail("durduruldu");
  }
  void stop(int line, const std::string& why) { r_.line = line, r_.error = std::format("satır {}: {}", line, why); }
  Session& s() const {
    std::string err;
    if (!held_ && h_.session) held_ = h_.session(err);
    if (!err.empty() || !held_) fail(err.empty() ? "açık dosya yok" : err);
    return *held_;
  }

  bool command(const std::string& line, std::string& out) {
    bool halt = false;
    if (h_.stopped && h_.stopped()) fail("durduruldu");
    held_ = nullptr;
    const bool ok = h_.command(line, out, halt);
    r_.commands++, r_.bad += !ok;
    if (!ok) last_ = out;
    if (halt) {
      if (!out.empty()) h_.print(out + (out.back() == '\n' ? "" : "\n"));
      fail("betik burada durdu");
    }
    return ok;
  }

  Flow block(const std::vector<Stmt>& v) {
    for (auto& s : v)
      if (const Flow f = step(s); f != Flow::Go) return f;
    return Flow::Go;
  }
  // Döngünün gövdesi; true: döngü biter, out: neden
  bool once(const Stmt& s, Flow& out) {
    check();
    const Flow f = block(s.body);
    out = f == Flow::Return || f == Flow::Exit ? f : Flow::Go;
    return f == Flow::Break || out != Flow::Go;
  }
  void set(const std::string& n, Value v) {
    if (locals_ && !globals_.count(n)) (*locals_)[n] = std::move(v);
    else globals_[n] = std::move(v);
  }
  Flow step(const Stmt& s) {
    line_ = s.line, held_ = nullptr;
    Flow f = Flow::Go;
    switch (s.kind) {
      case Stmt::Command: {
        const std::string text = eval(s.a).str();
        std::string out;
        if (h_.echo) h_.print("> " + text + "\n");
        const bool ok = command(text, out);
        if (!ok) out = std::format("HATA (satir {}): ", s.line) + out;
        if (!out.empty()) h_.print(out + (out.back() == '\n' ? "" : "\n"));
        break;
      }
      case Stmt::Assign: {
        Value v = eval(s.a);
        if (s.params.empty()) {
          if (s.with != Op::Const) v = work(s.with, find(s.name), v);
          set(s.name, std::move(v));
          break;
        }
        const Value l = find(s.name);
        const Value k = eval(s.b);
        if (l.kind != Value::List) fail(s.name + " liste değil");
        Value& to = (*l.list)[place(k, l.list->size())];
        to = s.with == Op::Const ? v : work(s.with, to, v);
        break;
      }
      case Stmt::If: return block(eval(s.a).truth() ? s.body : s.other);
      case Stmt::Repeat:
        for (i64 n = number(eval(s.a)); n > 0; n--)
          if (once(s, f)) return f;
        break;
      case Stmt::Each: {
        if (s.a.op == Op::Range) {
          const Value a = eval(s.a.kids[0]), b = eval(s.a.kids[1]);
          const i64 to = number(b);
          for (i64 i = number(a), d = i <= to ? 1 : -1;; i += d) {
            set(s.name, a.kind == Value::Address ? Value::at((u64)i) : Value::num(i));
            if (once(s, f)) return f;
            if (i == to) return Flow::Go;
          }
        }
        const Value l = eval(s.a);
        if (l.kind != Value::List) fail("üzerinde dönülecek şey liste değil");
        const auto keep = l.list;
        for (size_t i = 0; i < keep->size(); i++) {
          set(s.name, (*keep)[i]);
          if (once(s, f)) return f;
        }
        break;
      }
      case Stmt::While:
        while (line_ = s.line, eval(s.a).truth())
          if (once(s, f)) return f;
        break;
      case Stmt::Break: return Flow::Break;
      case Stmt::Next: return Flow::Next;
      case Stmt::Print: h_.print(eval(s.a).str() + "\n"); break;
      case Stmt::Return: return back_ = eval(s.a), Flow::Return;
      case Stmt::Exit: return back_ = eval(s.a), Flow::Exit;
      case Stmt::Expression: eval(s.a); break;
      default: break;
    }
    return Flow::Go;
  }

  i64 number(const Value& v) const {
    if (v.isNum()) return v.n;
    if (v.kind == Value::Text) {
      const char* p = v.s.c_str();
      while (isspace((u8)*p)) p++;
      const bool neg = *p == '-', hex = p[neg] == '0' && (p[neg + 1] == 'x' || p[neg + 1] == 'X');
      char* e = nullptr;
      const u64 n = strtoull(p + neg, &e, hex ? 16 : 10);
      while (isspace((u8)*e)) e++;
      if (e != p + neg && !*e) return neg ? -(i64)n : (i64)n;
    }
    fail(v.kind == Value::None ? "değer yok" : "sayı değil: " + v.str().substr(0, 60));
  }
  u64 address(const Value& v) const {
    if (v.isNum()) return (u64)v.n;
    u64 va = 0;
    if (v.kind == Value::Text && s().program->find(v.s, va)) return va;
    fail(v.kind == Value::Text ? "bulunamadı: " + v.s : "adres değil: " + v.str().substr(0, 60));
  }
  int function(const Value& v) const {
    const int f = s().program->functionContaining(address(v));
    return f >= 0 ? f : (fail("orada fonksiyon yok: " + v.str()), -1);
  }
  size_t place(const Value& k, size_t size) const {
    const i64 i = number(k), n = i < 0 ? i + (i64)size : i;
    if (n < 0 || n >= (i64)size) fail(std::format("sıra {} yok, {} öge var", i, size));
    return (size_t)n;
  }
  Value find(const std::string& n) const {
    if (locals_)
      if (auto it = locals_->find(n); it != locals_->end()) return it->second;
    if (auto it = globals_.find(n); it != globals_.end()) return it->second;
    fail("böyle bir değişken yok: " + n);
  }

  Value work(Op op, const Value& a, const Value& b) const {
    if (op == Op::Eq) return Value::num(same(a, b));
    if (op == Op::Ne) return Value::num(!same(a, b));
    if (op == Op::In) {
      if (b.kind == Value::List) return Value::num(std::any_of(b.list->begin(), b.list->end(), [&](const Value& x) { return same(a, x); }));
      return Value::num(b.str().find(a.str()) != std::string::npos);
    }
    if (op == Op::Add && a.kind == Value::List) {  // liste += öge yeni liste yapmaz
      a.list->push_back(b);
      return a;
    }
    if (op == Op::Add && (a.kind == Value::Text || b.kind == Value::Text)) return Value::text(a.str() + b.str());
    if (a.kind == Value::Text && b.kind == Value::Text) {
      const int c = a.s.compare(b.s);
      if (op == Op::Lt || op == Op::Le || op == Op::Gt || op == Op::Ge) return Value::num(op == Op::Lt ? c < 0 : op == Op::Le ? c <= 0 : op == Op::Gt ? c > 0 : c >= 0);
    }
    const i64 x = number(a), y = number(b);
    // Adresler işaretsiz karşılaştırılır; adres ile sayının toplamı ve farkı adrestir
    const bool at = a.kind == Value::Address, both = at || b.kind == Value::Address;
    auto less = [&](i64 p, i64 q) { return both ? (u64)p < (u64)q : p < q; };
    auto out = [&](u64 v, bool where) { return where ? Value::at(v) : Value::num((i64)v); };
    switch (op) {
      case Op::Lt: return Value::num(less(x, y));
      case Op::Gt: return Value::num(less(y, x));
      case Op::Le: return Value::num(!less(y, x));
      case Op::Ge: return Value::num(!less(x, y));
      case Op::Add: return out((u64)x + (u64)y, both);
      case Op::Sub: return out((u64)x - (u64)y, at && b.kind != Value::Address);
      case Op::Mul: return Value::num((i64)((u64)x * (u64)y));
      case Op::BitAnd: return out((u64)x & (u64)y, at);
      case Op::BitOr: return out((u64)x | (u64)y, at);
      case Op::BitXor: return Value::num(x ^ y);
      case Op::Shl: return Value::num(y < 0 || y > 63 ? 0 : (i64)((u64)x << y));
      case Op::Shr: return Value::num(y < 0 || y > 63 ? 0 : (i64)((u64)x >> y));
      case Op::Div:
      case Op::Mod:
        if (!y) fail("sıfıra bölme");
        if (y == -1) return Value::num(op == Op::Div ? (i64)(0 - (u64)x) : 0);
        return Value::num(op == Op::Div ? x / y : x % y);
      default: fail("bu işlem yapılamaz");
    }
  }
  Value eval(const Node& n) {
    switch (n.op) {
      case Op::Const: return n.v;
      case Op::Var: return find(n.name);
      case Op::Join: {
        std::string r;
        for (auto& k : n.kids) r += eval(k).str();
        return Value::text(std::move(r));
      }
      case Op::List: {
        std::vector<Value> v;
        for (auto& k : n.kids) v.push_back(eval(k));
        return Value::of(std::move(v));
      }
      case Op::Range: {
        const i64 a = number(eval(n.kids[0])), b = number(eval(n.kids[1]));
        if (b - a > 10000000) fail("aralık çok büyük");
        std::vector<Value> v;
        for (i64 i = a; i <= b; i++) v.push_back(Value::num(i));
        return Value::of(std::move(v));
      }
      case Op::Index: {
        const Value a = eval(n.kids[0]), k = eval(n.kids[1]);
        if (a.kind == Value::List) return (*a.list)[place(k, a.list->size())];
        if (a.kind == Value::Text) return Value::text(std::string(1, a.s[place(k, a.s.size())]));
        fail("liste değil");
      }
      case Op::Neg: return Value::num((i64)(0 - (u64)number(eval(n.kids[0]))));
      case Op::Inv: return Value::num(~number(eval(n.kids[0])));
      case Op::Not: return Value::num(!eval(n.kids[0]).truth());
      case Op::And: { const Value a = eval(n.kids[0]); return a.truth() ? eval(n.kids[1]) : a; }
      case Op::Or: { const Value a = eval(n.kids[0]); return a.truth() ? a : eval(n.kids[1]); }
      case Op::Call: return call(n);
      default: {
        const Value a = eval(n.kids[0]);
        if (n.op == Op::Add && a.kind == Value::List) return work(n.op, Value::of(*a.list), eval(n.kids[1]));  // a + b özgün listeyi değiştirmez
        return work(n.op, a, eval(n.kids[1]));
      }
    }
  }
  Value call(const Node& n) {
    Args a;
    for (auto& k : n.kids) a.push_back(eval(k));
    if (auto it = functions_.find(n.name); it != functions_.end()) {
      const Stmt& f = *it->second;
      if (a.size() != f.params.size()) fail(std::format("{} {} değer ister, {} verildi", n.name, f.params.size(), a.size()));
      if (deep_ > 200) fail("işlev çok derine indi");
      Names mine;
      for (size_t i = 0; i < a.size(); i++) mine[f.params[i]] = std::move(a[i]);
      Names* was = std::exchange(locals_, &mine);
      const int line = line_;
      deep_++, back_ = {};
      const Flow w = block(f.body);
      deep_--, locals_ = was, line_ = line;
      if (w == Flow::Exit) throw Fault{line_, "çıkış işlevin içinde kullanılamaz"};
      return w == Flow::Return ? std::exchange(back_, {}) : Value{};
    }
    const auto& t = builtins();
    const auto it = t.find(n.name);
    if (it == t.end()) fail("böyle bir işlev yok: " + n.name + " (yardim betik)");
    if ((int)a.size() < it->second.least || (int)a.size() > it->second.most) fail(std::format("{}: {} değer verildi, {}{} olmalı", n.name, a.size(), it->second.least, it->second.most > it->second.least ? std::format("-{}", it->second.most) : ""));
    check();
    return it->second.f(*this, a);
  }

  // ---- hazır işlevler
  // Program çalışıyorsa bellekten, yoksa dosyadan
  std::vector<u8> bytes(u64 at, size_t n) const {
    Session& o = s();
    if (o.debugging()) {
      Debugger& d = o.debugger();
      const u64 live = d.data().toLive(at);
      return d.read(live ? live : at, n);
    }
    n = std::min(n, o.img->available(at));
    const u8* p = n ? o.img->at(at, n) : nullptr;
    return p ? std::vector<u8>(p, p + n) : std::vector<u8>();
  }
  Value textAt(u64 at) const {
    const auto b = bytes(at, 4096);
    if (b.size() > 3 && b[0] >= 0x20 && !b[1]) {
      std::wstring w;
      for (size_t i = 0; i + 1 < b.size() && (b[i] || b[i + 1]); i += 2) w += (wchar_t)(b[i] | b[i + 1] << 8);
      return Value::text(toUtf8(w));
    }
    return Value::text(cleanUtf8(std::string_view((const char*)b.data(), (size_t)(std::find(b.begin(), b.end(), 0) - b.begin()))));
  }
  static Value addresses(const std::vector<u64>& v) {
    std::vector<Value> r;
    for (u64 x : v) r.push_back(Value::at(x));
    return Value::of(std::move(r));
  }
  static Value unique(std::vector<u64> v) {
    std::sort(v.begin(), v.end()), v.erase(std::unique(v.begin(), v.end()), v.end());
    return addresses(v);
  }
  static bool has(const std::string& text, const std::string& what) { return lower(fold(text)).find(lower(fold(what))) != std::string::npos; }
  std::string insn(u64 at, x86::Insn& in) const {
    const Program& P = *s().program;
    if (!P.decode(at, in)) fail(std::format("orada komut yok: {:X}", at));
    std::vector<AsmToken> t;
    return formatTokens(P, in, t);
  }
  static const std::unordered_map<std::string, Builtin>& builtins();
};

const std::unordered_map<std::string, Machine::Builtin>& Machine::builtins() {
  using V = Value;
  using M = Machine;
  static const std::unordered_map<std::string, Builtin> t = {
      // yazı, sayı, liste
      {"uzunluk", {1, 1, [](M&, Args& a) { return V::num(a[0].kind == V::List ? (i64)a[0].list->size() : (i64)a[0].str().size()); }}},
      {"sayi", {1, 1, [](M& m, Args& a) { return V::num(m.number(a[0])); }}},
      {"metin", {1, 1, [](M&, Args& a) { return V::text(a[0].str()); }}},
      {"onalti", {1, 2, [](M& m, Args& a) { return V::text(std::format("{:0{}X}", (u64)m.number(a[0]), a.size() > 1 ? std::clamp<i64>(m.number(a[1]), 1, 16) : 1)); }}},
      {"parca", {2, 3, [](M& m, Args& a) {
        const i64 size = a[0].kind == V::List ? (i64)a[0].list->size() : (i64)a[0].str().size();
        auto fit = [&](i64 i) { return std::clamp<i64>(i < 0 ? i + size : i, 0, size); };
        const i64 b = fit(m.number(a[1])), e = std::max(b, a.size() > 2 ? fit(m.number(a[2])) : size);
        if (a[0].kind == V::List) return V::of({a[0].list->begin() + b, a[0].list->begin() + e});
        return V::text(a[0].str().substr((size_t)b, (size_t)(e - b)));
      }}},
      {"bol", {1, 2, [](M&, Args& a) {
        std::vector<V> r;
        const std::string s = a[0].str(), by = a.size() > 1 ? a[1].str() : "";
        if (by.empty()) {
          for (size_t i = 0; i < s.size();) {
            while (i < s.size() && isspace((u8)s[i])) i++;
            size_t e = i;
            while (e < s.size() && !isspace((u8)s[e])) e++;
            if (e > i) r.push_back(V::text(s.substr(i, e - i)));
            i = e;
          }
        } else {
          for (size_t i = 0, e; i <= s.size(); i = e + by.size()) e = std::min(s.find(by, i), s.size()), r.push_back(V::text(s.substr(i, e - i)));
        }
        return V::of(std::move(r));
      }}},
      {"satirlar", {1, 1, [](M&, Args& a) {
        std::vector<V> r;
        const std::string s = a[0].str();
        for (size_t i = 0, e; i < s.size(); i = e + 1) e = std::min(s.find('\n', i), s.size()), r.push_back(V::text(s.substr(i, e - i)));
        return V::of(std::move(r));
      }}},
      {"birlestir", {1, 2, [](M& m, Args& a) {
        if (a[0].kind != V::List) m.fail("liste gerekli");
        std::string r;
        for (size_t i = 0; i < a[0].list->size(); i++) r += (i && a.size() > 1 ? a[1].str() : "") + (*a[0].list)[i].str();
        return V::text(std::move(r));
      }}},
      {"bul", {2, 2, [](M&, Args& a) {  // düzenli ifade: ilk uyan yerin ayraç içleri (ayraç yoksa kendisi)
        const std::string s = a[0].str();
        std::smatch k;
        std::vector<V> r;
        if (std::regex_search(s, k, std::regex(a[1].str())))
          for (size_t i = k.size() > 1; i < k.size(); i++) r.push_back(V::text(k[i].str()));
        return V::of(std::move(r));
      }}},
      {"hepsi", {2, 2, [](M&, Args& a) {
        const std::string s = a[0].str();
        const std::regex x(a[1].str());
        std::vector<V> r;
        for (std::sregex_iterator i(s.begin(), s.end(), x), e; i != e; ++i) r.push_back(V::text((*i)[i->size() > 1].str()));
        return V::of(std::move(r));
      }}},
      {"degistir", {3, 3, [](M&, Args& a) {
        std::string s = a[0].str(), from = a[1].str(), to = a[2].str();
        for (size_t i = 0; !from.empty() && (i = s.find(from, i)) != s.npos; i += to.size()) s.replace(i, from.size(), to);
        return V::text(std::move(s));
      }}},
      {"kucuk", {1, 1, [](M&, Args& a) { return V::text(lower(a[0].str())); }}},
      {"ekle", {2, 2, [](M& m, Args& a) { return a[0].kind == V::List ? (a[0].list->push_back(a[1]), a[0]) : (m.fail("liste gerekli"), V{}); }}},
      {"sirala", {1, 1, [](M& m, Args& a) {
        if (a[0].kind != V::List) m.fail("liste gerekli");
        auto v = *a[0].list;
        std::stable_sort(v.begin(), v.end(), [](const V& x, const V& y) { return x.isNum() && y.isNum() ? x.n < y.n : x.str() < y.str(); });
        return V::of(std::move(v));
      }}},
      {"ters", {1, 1, [](M& m, Args& a) { return a[0].kind == V::List ? V::of({a[0].list->rbegin(), a[0].list->rend()}) : (m.fail("liste gerekli"), V{}); }}},
      {"enaz", {2, 2, [](M& m, Args& a) { return m.number(a[0]) <= m.number(a[1]) ? a[0] : a[1]; }}},
      {"encok", {2, 2, [](M& m, Args& a) { return m.number(a[0]) >= m.number(a[1]) ? a[0] : a[1]; }}},
      {"sure", {0, 0, [](M& m, Args&) { return V::num(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - m.t0_).count()); }}},
      // komutlar
      {"komut", {1, 1, [](M& m, Args& a) {
        std::string out;
        return m.command(a[0].str(), out) ? V::text(std::move(out)) : V::text({});
      }}},
      {"oldu", {1, 1, [](M& m, Args& a) {  // sorulmuş sayılır: betiğin hatası değildir
        std::string out;
        const bool ok = m.command(a[0].str(), out);
        m.r_.bad -= !ok;
        return V::num(ok);
      }}},
      {"hata", {0, 0, [](M& m, Args&) { return V::text(m.last_); }}},
      {"dosya", {1, 1, [](M& m, Args& a) {
        std::vector<u8> d;
        std::string err;
        if (!m.h_.file) m.fail("betik burada dosya okuyamaz");
        if (!m.h_.file(toWide(a[0].str()), false, err) || !readFile(toWide(a[0].str()), d, err)) m.fail(err);
        return V::text(std::string((const char*)d.data(), d.size()));
      }}},
      {"dosyayayaz", {2, 2, [](M& m, Args& a) {
        std::string err;
        if (!m.h_.file) m.fail("betik burada dosya yazamaz");
        if (!m.h_.file(toWide(a[0].str()), true, err)) m.fail(err);
        if (!writeFile(toWide(a[0].str()), a[1].str())) m.fail("yazılamadı: " + a[0].str());
        return V::num(1);
      }}},
      // incelenen dosya
      {"adres", {1, 1, [](M& m, Args& a) {
        u64 va = 0;
        if (a[0].isNum()) return V::at((u64)a[0].n);
        return m.s().program->find(a[0].str(), va) ? V::at(va) : V{};
      }}},
      {"ad", {1, 1, [](M& m, Args& a) {
        const Program& P = *m.s().program;
        const u64 va = m.address(a[0]);
        const int f = P.functionIndex(va);
        return V::text(f >= 0 ? m.s().functionName((u32)f) : P.label(va));
      }}},
      {"fonksiyonlar", {0, 1, [](M& m, Args& a) {  // boş: programın kendisininkiler, "hepsi" ya da adında geçen yazı
        const Session& o = m.s();
        const std::string w = a.empty() ? "" : a[0].str();
        std::vector<u64> v;
        for (size_t i = 0; i < o.program->funcs.size(); i++) {
          const Function& f = o.program->funcs[i];
          if (w == "hepsi" || (w.empty() ? !f.library && !f.thunk : has(o.functionName((u32)i), w))) v.push_back(f.va);
        }
        return addresses(v);
      }}},
      {"fonksiyon", {1, 1, [](M& m, Args& a) {
        const int f = m.s().program->functionContaining(m.address(a[0]));
        return f >= 0 ? V::at(m.s().program->funcs[(size_t)f].va) : V{};
      }}},
      {"boy", {1, 1, [](M& m, Args& a) { return V::num(m.s().program->funcs[(size_t)m.function(a[0])].bytes); }}},
      {"kitaplik", {1, 1, [](M& m, Args& a) { return V::num(m.s().program->funcs[(size_t)m.function(a[0])].library); }}},
      {"cagiranlar", {1, 1, [](M& m, Args& a) {
        const Program& P = *m.s().program;
        std::vector<u64> v;
        for (auto& x : P.xrefsTo(m.address(a[0])))
          if (const int f = x.kind == XrefKind::Call || x.kind == XrefKind::Jump ? P.functionContaining(x.from) : -1; f >= 0) v.push_back(P.funcs[(size_t)f].va);
        return unique(std::move(v));
      }}},
      {"cagrilanlar", {1, 1, [](M& m, Args& a) { return addresses(m.s().program->funcs[(size_t)m.function(a[0])].callees); }}},
      {"kullanimlar", {1, 1, [](M& m, Args& a) {
        std::vector<u64> v;
        for (auto& x : m.s().program->xrefsTo(m.address(a[0]))) v.push_back(x.from);
        return unique(std::move(v));
      }}},
      {"apiler", {0, 1, [](M& m, Args& a) {
        const Session& o = m.s();
        std::vector<V> r;
        if (a.empty()) for (auto& i : o.img->imports) r.push_back(V::text(i.name));
        else for (u32 i : o.program->funcs[(size_t)m.function(a[0])].apis) r.push_back(V::text(o.img->imports[i].name));
        return V::of(std::move(r));
      }}},
      {"metinler", {0, 1, [](M& m, Args& a) {
        std::vector<u64> v;
        for (auto& x : m.s().program->strings)
          if (a.empty() || has(x.text, a[0].str())) v.push_back(x.va);
        return addresses(v);
      }}},
      {"komutlar", {1, 1, [](M& m, Args& a) {
        const Program& P = *m.s().program;
        std::vector<u64> v;
        x86::Insn in;
        for (auto& b : P.funcs[(size_t)m.function(a[0])].blocks)
          for (u64 at = b.start; at < b.end && P.decode(at, in); at = in.next()) v.push_back(at);
        return unique(std::move(v));
      }}},
      {"satir", {1, 1, [](M& m, Args& a) { x86::Insn in; return V::text(m.insn(m.address(a[0]), in)); }}},
      {"sonraki", {1, 1, [](M& m, Args& a) { x86::Insn in; m.insn(m.address(a[0]), in); return V::at(in.next()); }}},
      {"yorum", {1, 1, [](M& m, Args& a) { return V::text(m.s().program->comment(m.address(a[0]))); }}},
      // bellek: program çalışıyorsa canlı, yoksa dosyadaki hâli
      {"oku", {1, 2, [](M& m, Args& a) {
        const i64 n = a.size() > 1 ? m.number(a[1]) : 1;
        if (n < 1 || n > 8) m.fail("1 - 8 bayt okunur; daha çoğu için baytlar");
        const auto b = m.bytes(m.address(a[0]), (size_t)n);
        if (b.size() < (size_t)n) m.fail("orası okunamıyor: " + a[0].str());
        u64 v = 0;
        std::memcpy(&v, b.data(), (size_t)n);
        return V::num((i64)v);
      }}},
      {"baytlar", {2, 2, [](M& m, Args& a) {
        std::string r;
        for (u8 c : m.bytes(m.address(a[0]), (size_t)std::clamp<i64>(m.number(a[1]), 0, 0x1000000))) r += std::format("{}{:02X}", r.empty() ? "" : " ", c);
        return V::text(std::move(r));
      }}},
      {"yazi", {1, 1, [](M& m, Args& a) { return m.textAt(m.address(a[0])); }}},
      {"deger", {1, 1, [](M& m, Args& a) {
        Session& o = m.s();
        if (!o.debugging()) m.fail("program çalışmıyor");
        const auto v = o.debugger().evaluate(a[0].str(), &o);
        return v ? V::at(*v) : V{};
      }}},
      {"calisiyor", {0, 0, [](M& m, Args&) { return V::num(m.s().debugging()); }}},
      {"durdu", {0, 0, [](M& m, Args&) { return V::num(m.s().debugging() && m.s().debugger().paused()); }}},
  };
  return t;
}

}  // namespace

bool isScript(const std::string& text) {
  for (auto& l : linesOf(text))
    if (kindOf(l.text) != Stmt::Command) return true;
  return false;
}
ScriptResult runScript(const std::string& text, const ScriptHost& h) {
  std::vector<Stmt> v;
  try {
    v = Parser(linesOf(text)).all();
  } catch (const Fault& f) {
    ScriptResult r;
    return r.line = f.line, r.error = std::format("satır {}: {}", f.line, f.text), r;
  }
  return Machine(h).run(v);
}
const char* scriptHelp() {
  return
      "Her satır bir Neşter komutudur; aralarına şunlar yazılır (dongu, eger de olur):\n"
      "  x = 5                 değişken; x += 1, liste[0] = 3\n"
      "  ad $x yeni_ad         komutta ve \"çift tırnakta\" $x ya da $(ifade): değeri\n"
      "  eğer x > 3 ve y != 1  ... değilse eğer ... değilse ... son\n"
      "  döngü 5               ... son     (döngü i = 1..5 | sayısız: döngü)\n"
      "  her f: liste          ... son     (kır: çıkar, atla: sonraki tura geçer)\n"
      "  iken x < 10           ... son\n"
      "  işlev topla(a, b)     ... dön a + b ... son\n"
      "  yaz \"x:\", x           çıktıya yazar\n"
      "  çıkış 0               betiği bitirir\n"
      "  # açıklama\n"
      "İşlemler\n"
      "  + - * / % & | ^ ~ << >>   == != < <= > >=   ve veya değil   x içinde liste\n"
      "  onaltılı sayının başına 0x yazılır; adresler onaltılı gösterilir\n"
      "Komutlar\n"
      "  komut(\"kod main\")     çıktısını verir       oldu(\"ad f x\")  olduysa 1\n"
      "  hata()                olmayan son komutun nedeni\n"
      "İncelenen dosya (a: adres ya da ad, f: fonksiyon)\n"
      "  fonksiyonlar()        fonksiyonlar(\"ad\") süzer, (\"hepsi\") kitaplıkları da verir\n"
      "  fonksiyon(a) ad(a) adres(\"main\") boy(f) kitaplik(f) yorum(a)\n"
      "  cagiranlar(f) cagrilanlar(f) kullanimlar(a) apiler(f) metinler(\"yazı\")\n"
      "  komutlar(f) satir(a) sonraki(a)\n"
      "Bellek (program çalışıyorsa canlı, değilse dosyadaki)\n"
      "  oku(a, 4) baytlar(a, 16) yazi(a) deger(\"rcx+8\") calisiyor() durdu()\n"
      "Yazı ve liste\n"
      "  uzunluk(x) parca(x, baş, son) bol(s, \",\") satirlar(s) birlestir(l, \", \")\n"
      "  bul(s, \"ad=(\\d+)\") hepsi(s, \"\\d+\") degistir(s, eski, yeni) kucuk(s)\n"
      "  sayi(s) metin(x) onalti(x, 8) ekle(l, x) sirala(l) ters(l) enaz(a, b)\n"
      "  encok(a, b) sure()\n"
      "  dosya(yol) dosyayayaz(yol, metin) degerler: yalnız kendi betiğinde\n"
      "Örnek\n"
      "  her f: fonksiyonlar()\n"
      "    eğer \"CryptDecrypt\" içinde apiler(f)\n"
      "      ad $f sifre_coz_$f\n"
      "      yaz \"$f\", uzunluk(cagiranlar(f)), \"yerden çağrılıyor\"\n"
      "    son\n"
      "  son\n";
}

const std::vector<std::pair<std::string, std::string>>& scriptExamples() {
  static const std::vector<std::pair<std::string, std::string>> v = {
      {"En çok çağrılan 20 fonksiyon",
       "liste = []\n"
       "her f: fonksiyonlar()\n"
       "  liste += [uzunluk(cagiranlar(f)), f]\n"
       "son\n"
       "# [sayı, adres] çiftleri: sayının büyüğü önce\n"
       "işlev buyukten(l)\n"
       "  sirali = []\n"
       "  her x: l\n"
       "    sirali += onalti(x[0], 6) + \" \" + x[1]\n"
       "  son\n"
       "  dön ters(sirala(sirali))\n"
       "son\n"
       "her x: parca(buyukten(liste), 0, 20)\n"
       "  p = bol(x)\n"
       "  yaz sayi(\"0x\" + p[0]), \"yerden\", p[1], ad(adres(p[1]))\n"
       "son\n"},
      {"Şifreleme kullananları adlandır",
       "# Bcrypt / Crypt ile başlayan API'leri çağıran, adı olmayan fonksiyonlara ad verir\n"
       "n = 0\n"
       "her f: fonksiyonlar()\n"
       "  her a: apiler(f)\n"
       "    eğer uzunluk(bul(a, \"^(BCrypt|Crypt)\")) ve parca(ad(f), 0, 4) == \"sub_\"\n"
       "      yaz \"$f\", a\n"
       "      ad $f sifre_$f\n"
       "      n += 1\n"
       "      kır\n"
       "    son\n"
       "  son\n"
       "son\n"
       "yaz \"$n fonksiyon adlandırıldı\"\n"},
      {"Bir metni kullanan yerler",
       "aranan = \"http\"\n"
       "her m: metinler(aranan)\n"
       "  yaz \"$m  $(parca(yazi(m), 0, 80))\"\n"
       "  her k: kullanimlar(m)\n"
       "    eğer fonksiyon(k)\n"
       "      yaz \"    $k\", ad(fonksiyon(k)), \" \", satir(k)\n"
       "    son\n"
       "  son\n"
       "son\n"},
      {"Bütün çağrıların değerlerini topla",
       "# Program çalışır; main'deki her çağrıda durur, ilk iki değeri yazar\n"
       "yerler = []\n"
       "her k: komutlar(\"main\")\n"
       "  eğer parca(satir(k), 0, 5) == \"call \"\n"
       "    komut(\"kes $k\")\n"
       "    yerler += k\n"
       "  son\n"
       "son\n"
       "komut(\"baslat\")\n"
       "komut(\"devam\")\n"
       "iken durdu()\n"
       "  yaz deger(\"cip\"), \"rcx =\", deger(\"ccx\"), \"rdx =\", deger(\"cdx\")\n"
       "  komut(\"devam\")\n"
       "son\n"
       "her k: yerler\n"
       "  komut(\"kes-sil $k\")\n"
       "son\n"},
  };
  return v;
}

}  // namespace nester
