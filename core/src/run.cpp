// Çalışırken görülenler: yardımcı programın satırlarını okur, dosya adreslerine çevirir, C koduna işler
#include "nester/run.h"

#include <windows.h>

#include <chrono>

#include "helpers.h"
#include "live.h"

namespace nester {
namespace {

u64 num(std::string_view s) {
  u64 r = 0;
  for (char c : s) {
    const int d = c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
    if (d < 0) break;
    r = r << 4 | (u64)d;
  }
  return r;
}
std::string plain(std::string_view s) {
  std::string r;
  r.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] != '\\' || i + 1 >= s.size()) { r += s[i]; continue; }
    const char c = s[++i];
    r += c == 't' ? '\t' : c == 'n' ? '\n' : c == 'r' ? '\r' : c;
  }
  return r;
}
std::string bytes(std::string_view s) {
  std::string r;
  for (size_t i = 0; i + 1 < s.size(); i += 2) r += (char)num(s.substr(i, 2));
  return r;
}
std::vector<std::string_view> split(std::string_view s, char c) {
  std::vector<std::string_view> v;
  for (size_t i = 0;;) {
    const size_t k = s.find(c, i);
    v.push_back(s.substr(i, k == s.npos ? k : k - i));
    if (k == s.npos) return v;
    i = k + 1;
  }
}
double seconds() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

std::string cut(const std::string& s, size_t max) {
  if (s.size() <= max) return s;
  size_t k = max;
  while (k && ((u8)s[k] & 0xC0) == 0x80) k--;
  return s.substr(0, k) + "…";
}

// Parametrenin yeri: çağrı komutunda ve fonksiyonun girişinde aynı harf
char placeOf(const ParamInfo& p, bool x64) {
  if (p.kind == ParamInfo::Gpr) return p.where >= 0 && p.where < 16 ? (char)('A' + p.where) : 0;
  if (p.kind == ParamInfo::Xmm) return p.where >= 0 && p.where < 16 ? (char)('a' + p.where) : 0;
  const int n = p.where / (x64 ? 8 : 4) - 1;
  return n >= 0 && n < 16 ? (char)('0' + n) : 0;
}
char typeOf(const std::string& c, int size, bool isFloat, bool x64) {
  if (isFloat || (!c.empty() && c[0] == 'f')) return (c.size() > 1 ? c[1] == '4' : size == 4) ? 'f' : 'd';
  if (c.empty()) return size == (x64 ? 8 : 4) || !size ? '?' : size == 8 ? 'q' : 'i';
  if (c[0] == 'p') return c == "pc1" ? 's' : c == "pw2" ? 'w' : c == "pf" ? 'i' : 'p';
  return !x64 && ApiParam::sizeOfCode(c, false) == 8 ? 'q' : 'i';
}
}  // namespace
char returnOf(const Signature& g, bool x64) {
  if (g.retCode == "v") return 'v';
  if (g.conv == 'g' && g.retCode == "pc1" && !g.more.empty() && !g.more[0].isFloat && g.more[0].where == 3) return 'g';  // Go metni: adres rax'te, uzunluk rbx'te
  if (g.retFloat && g.retSize >= 16) return 'm';
  if (g.retFloat) return !x64 && g.inXmm ? (g.retSize == 4 ? 'y' : 'x') : g.retSize == 4 ? 'f' : 'd';
  if (!g.retSize && g.retCode.empty()) return g.known || !g.guessed ? 'v' : '?';
  return typeOf(g.retCode, g.retSize, false, x64);
}
namespace {
std::string places(const Signature& g, bool x64) {
  std::string r;
  for (auto& p : g.params)
    if (const char k = placeOf(p, x64)) r += k, r += p.kind == ParamInfo::Xmm && p.size >= 16 ? 'm' : typeOf(p.code, p.size, p.isFloat, x64);
  return r;
}

// Kod aralığı: yazılamayan kod bölümleri. Paketlenmiş dosyanın kodu çalışırken yazılır, oraya nokta konmaz
std::vector<const Section*> codeSections(const Image& I) {
  std::vector<const Section*> v;
  for (auto& s : I.sections)
    if (s.exec() && !s.write() && s.vsize) v.push_back(&s);
  return v;
}

// Göstergenin gösterdiği yerde rastgele sayılar da "geniş metin" gibi görünebilir: gerçek metin tek bir yazıyla yazılmıştır
bool readable(const std::string& t) {
  const std::wstring w = toWide(t);
  size_t plainOnes = 0, letters = 0;
  std::set<int> kinds;
  for (wchar_t c : w) {
    if (c < 0x80) { plainOnes++, letters += iswalnum(c) != 0; continue; }
    if (c >= 0xD800 && c < 0xE000) { kinds.insert(-1); continue; }
    letters++;
    kinds.insert(c >= 0x3000 && c < 0xA000 || c >= 0xF900 && c < 0xFB00 ? 0x4E : c >= 0xAC00 && c < 0xD7B0 ? 0xAC : c < 0x250 ? 0 : c >> 8);
  }
  if (letters * 3 < w.size()) return false;
  // 32 bitlik adresler dizisi: her ikinci harf aynı ("ꥸf꧓f")
  bool same = w.size() >= 4, high = same;
  for (size_t i = 0; i < w.size() && same; i++) i & 1 ? (void)(same = w[i] == w[1]) : (void)(high &= w[i] >= 0x100);
  if (same && high) return false;
  return plainOnes * 5 >= w.size() * 4 || kinds.size() <= (plainOnes * 2 >= w.size() ? 2u : 1u);
}

std::string lowerName(const std::wstring& path, const std::string& name) {
  std::string n = path.empty() ? name : toUtf8(path);
  if (const size_t k = n.find_last_of("\\/"); k != n.npos) n.erase(0, k + 1);
  for (char& c : n)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return n;
}

bool constant(const CallUse::Arg& a) { return a.known || a.text.starts_with('"') || a.text.starts_with("L\""); }
bool shortName(const std::string& s) {
  return !s.empty() && s.size() <= 28 && s != "?" && std::all_of(s.begin(), s.end(), [](char c) { return isalnum((u8)c) || c == '_' || c == '.' || c == '>' || c == '-' || c == '&' || c == '*' || c == '[' || c == ']' || (u8)c >= 0x80; });
}
}  // namespace

std::string textIn(std::span<const u8> b, bool* wide, size_t least) {
  auto shows = [](u32 c) { return c >= 0x20 || c == '\t' || c == '\n' || c == '\r'; };
  if (wide) *wide = false;
  size_t n = 0;
  while (n < b.size() && b[n] && shows(b[n])) n++;
  if (n >= std::max<size_t>(least, 1) && (n == b.size() || !b[n])) {
    std::string t((const char*)b.data(), n);
    std::wstring w(n + 1, 0);
    int k = MultiByteToWideChar(CP_UTF8, n == b.size() ? 0 : MB_ERR_INVALID_CHARS, t.data(), (int)n, w.data(), (int)w.size());
    if (k <= 0) {  // UTF-8 değil: harflerin çoğu ASCII dışındaysa metin değil, rastgele baytlardır
      if (std::count_if(t.begin(), t.end(), [](char c) { return (u8)c >= 0x80; }) * 2 > (ptrdiff_t)n) k = 0;
      else k = MultiByteToWideChar(CP_ACP, 0, t.data(), (int)n, w.data(), (int)w.size());
    }
    w.resize(k > 0 ? (size_t)k : 0);
    if (n == b.size() && !w.empty() && w.back() == 0xFFFD) w.pop_back();
    t = toUtf8(w);
    if (!t.empty() && (n < 4 ? std::all_of(t.begin(), t.end(), [](char c) { return (u8)c < 0x7F; }) : readable(t))) return t;
  }
  std::wstring w;
  size_t i = 0;
  for (; i + 1 < b.size(); i += 2) {
    const wchar_t c = (wchar_t)(b[i] | b[i + 1] << 8);
    if (!c) break;
    if (!shows(c)) return {};
    w += c;
  }
  if (w.size() < std::max<size_t>(least, 1)) return {};
  const std::string t = toUtf8(w);
  if (!readable(t)) return {};
  if (wide) *wide = true;
  return t;
}
std::string quotedText(std::span<const u8> b) {
  bool wide = false;
  const std::string t = textIn(b, &wide);
  return t.empty() ? t : (wide ? "L\"" : "\"") + cEscape(t) + "\"";
}

// ---------------------------------------------------------------- plan

std::vector<std::string> runPlan(const Session& s) {
  const Program& P = *s.program;
  const Signatures& S = *s.sigs;
  const Image& I = *s.img;
  const bool x64 = I.x64;
  std::vector<std::string> out;
  const auto code = codeSections(I);
  u32 lo = ~0u, hi = 0;
  for (auto* c : code) lo = std::min(lo, c->rva), hi = std::max(hi, c->rva + c->vsize);
  if (code.empty()) lo = 0;
  // Küçük programda her yerden daha çok örnek alınır; büyüğünde sayı azalır ki çalışma yavaşlamasın
  const size_t own = (size_t)std::count_if(P.funcs.begin(), P.funcs.end(), [](const Function& f) { return !f.library && !f.thunk && !f.virt; });
  const int samples = own < 400 ? 12 : own < 3000 ? 6 : own < 12000 ? 3 : 2;
  out.push_back(std::format("plan\t{}\t{:X}\t{:X}\t{:X}\t{:X}", lowerName(I.path, I.name), lo, hi, samples, I.base));
  std::string data;
  for (auto& c : I.sections)
    if (c.write() && !c.exec() && c.vsize) data += std::format("{:X}:{:X} ", c.rva, c.vsize);
  if (!data.empty()) out.push_back("plan-veri\t" + data);
  std::string patches;
  for (auto& p : s.patches()) {
    patches += std::format("{:X}:", p.rva);
    for (u8 b : p.after) patches += std::format("{:02X}", b);
    patches += ' ';
  }
  if (!patches.empty()) out.push_back("plan-yama\t" + patches);
  // Yamanın içinde kalan adres hücreleri: yükleyicinin yaptığı düzeltme yeniden yapılır
  std::string cells;
  for (u32 r : I.relocs)
    if (std::any_of(s.patches().begin(), s.patches().end(), [&](const Patch& p) { return p.rva < r + (u32)I.ptrSize() && r < p.end(); })) cells += std::format("{:X} ", r);
  if (!cells.empty()) out.push_back("plan-adres\t" + cells);
  if (code.empty()) return out;

  auto inCode = [&](u64 va) {
    const Section* c = I.sectionAt(va);
    return c && c->exec() && !c->write();
  };
  struct Part {
    std::vector<u32> blocks;
    std::string func;                                  // "args:dönüş"
    std::vector<std::pair<u32, std::string>> calls;    // rva, "boy:args:dönüş:en çok:bayrak"
  };
  std::vector<Part> part(P.funcs.size());
  parallelFor(P.funcs.size(), [&](size_t i) {
    const Function& f = P.funcs[i];
    if (f.virt || f.badCode || f.guessed || f.blocks.empty() || !inCode(f.va) || P.isVmCode(f.va)) return;
    Part& r = part[i];
    const auto& uses = s.map->info[i].calls;
    x86::Insn in;
    for (auto& b : f.blocks) {
      if (!inCode(b.start)) continue;
      r.blocks.push_back((u32)(b.start - I.base));
      if (f.thunk) continue;
      for (u64 a = b.start; a < b.end && P.decode(a, in); a = in.next()) {
        if (in.flow != x86::Flow::Call && in.flow != x86::Flow::Jump) continue;
        const x86::Operand& o = in.op[0];
        const auto u = std::lower_bound(uses.begin(), uses.end(), a, [](const CallUse& x, u64 v) { return x.at < v; });
        const CallUse* use = u != uses.end() && u->at == a ? &*u : nullptr;
        const bool tail = in.flow == x86::Flow::Jump;
        if (tail && (!use || !use->tail)) continue;
        int flags = tail ? 1 : 0, max = 4;
        i32 import = use ? use->import : -1;
        u64 func = in.target();
        const Signature* g = nullptr;
        Signature own;
        if (func) {
          const Function* t = P.functionAt(func);
          if (!t) continue;
          if (t->helper == (u8)Helper::GuardDispatch) func = 0, flags |= 2;
          else if (t->helper) continue;  // derleyicinin araya eklediği denetimler
          else if (t->thunkImport >= 0) import = t->thunkImport, func = 0;
          else if (tail) continue;  // hedefin girişi zaten izleniyor
        } else if (o.absMem()) {
          if ((u64)o.imm == I.guardCheckPtr && o.imm) continue;
          if ((u64)o.imm == I.guardDispatchPtr && o.imm) flags |= 2;
          else if (const int k = P.importIndex((u64)o.imm); k >= 0) import = k;
        }
        if (import >= 0) own = S.forImport((u32)import), g = &own, max = f.library ? 2 : std::max(8, samples);
        else if (func) g = &S.of(func), max = samples;
        else g = S.virtualAt(a);
        if (f.library && import < 0) continue;
        std::string args;
        char ret = '?';
        const size_t given = use ? use->args.size() : 0;
        if (g && (import < 0 || g->known || !g->params.empty())) {
          args = places(*g, x64), ret = returnOf(*g, x64);
          if (g->varargs)  // sayısı belli olmayan argümanlar: sıradaki yerler
            for (size_t k = g->params.size(); k < given && args.size() < 32; k++)
              args += x64 && k < 4 ? "BCIJ"[k] : (char)('0' + std::min<size_t>(k, 15)), args += '?';
        } else {
          static const char* const regs[2] = {"B?", "B?C?I?J?4?5?6?7?"};
          args = regs[x64];
          if (!x64) args += "0?1?2?3?4?5?6?7?";
          if (use) args.resize(std::min(args.size(), (given + (x64 ? 0 : 1)) * 2));
        }
        r.calls.push_back({(u32)(a - I.base), std::format("{:X}:{}:{}:{:X}:{:X}", in.len, args, ret, max, flags)});
      }
    }
    if (!f.thunk && !f.helper) {
      const Signature& g = S.of(f.va);
      r.func = places(g, x64) + ":" + returnOf(g, x64);
    }
  });
  // Satırlar uzun olmasın diye parça parça; adresler bir öncekinden farkıyla
  std::vector<u32> blocks;
  std::vector<std::pair<u32, std::string>> funcs, calls;
  for (size_t i = 0; i < part.size(); i++) {
    blocks.insert(blocks.end(), part[i].blocks.begin(), part[i].blocks.end());
    if (!part[i].func.empty()) funcs.push_back({(u32)(P.funcs[i].va - I.base), part[i].func});
    calls.insert(calls.end(), std::make_move_iterator(part[i].calls.begin()), std::make_move_iterator(part[i].calls.end()));
  }
  std::sort(blocks.begin(), blocks.end()), std::sort(funcs.begin(), funcs.end()), std::sort(calls.begin(), calls.end());
  blocks.erase(std::unique(blocks.begin(), blocks.end()), blocks.end());
  calls.erase(std::unique(calls.begin(), calls.end(), [](auto& a, auto& b) { return a.first == b.first; }), calls.end());
  auto write = [&](const char* what, size_t n, const std::function<std::string(size_t, u32&)>& item) {
    for (size_t i = 0; i < n;) {
      std::string l = std::string(what) + "\t";
      u32 at = 0;
      for (; i < n && l.size() < 60000; i++) l += item(i, at), l += ' ';
      out.push_back(std::move(l));
    }
  };
  auto step = [](u32 rva, u32& at) { const u32 d = rva - at; return at = rva, std::format("{:X}", d); };
  write("plan-blok", blocks.size(), [&](size_t i, u32& at) { return step(blocks[i], at); });
  write("plan-fonk", funcs.size(), [&](size_t i, u32& at) { return step(funcs[i].first, at) + ":" + funcs[i].second; });
  write("plan-cagri", calls.size(), [&](size_t i, u32& at) { return step(calls[i].first, at) + ":" + calls[i].second; });
  return out;
}

// ---------------------------------------------------------------- kayıt

u64 RunData::toFile(u64 a) const { return live_ && a >= live_ && a - live_ < size_ ? a - live_ + base_ : 0; }

RunValue RunData::value(std::string_view s, char place, char type) const {
  RunValue r;
  r.place = place, r.type = type;
  const size_t k = s.find(';');
  r.v = num(s.substr(0, k));
  if (k != s.npos && k + 2 < s.size()) {
    r.kind = s[k + 1];
    const std::string_view t = s.substr(std::min(k + 3, s.size()));
    r.text = r.kind == 'b' ? bytes(t) : plain(t);
  }
  if (type != 'f' && type != 'd' && type != 'x' && type != 'y' && type != 'm' && type != 'q')
    if (const u64 a = toFile(r.v)) r.v = a, r.inside = true;
  return r;
}
void RunData::put(RunEvent e) {
  if (events_.size() < 400000) events_.push_back(std::move(e));
}

void RunData::begin(const std::string& title) {
  std::unique_lock l(m_);
  // En çok son 8 çalıştırma saklanır
  size_t n = 0;
  for (size_t k = 0; (k = log_.find("#\t", k)) != log_.npos; k += 2) n += !k || log_[k - 1] == '\n';
  while (n-- >= 8) {
    const size_t k = log_.find("\n#\t");
    log_.erase(0, k == log_.npos ? log_.size() : k + 1);
  }
  titles_.push_back(title);
  open_.clear(), names_.clear(), live_ = 0, sieve_ = {};
  log_ += "#\t" + title + "\n";
  put({RunEvent::Start, 0, 0, 0, 0, title});
  changed_ = true;
}

void RunData::onward() {
  std::unique_lock l(m_);
  if (titles_.empty() || !titles_.back().ends_with(kAside)) return;
  auto change = [](std::string& s, size_t end) { s.replace(end - strlen(kAside), strlen(kAside), "elle sürdürüldü"); };
  change(titles_.back(), titles_.back().size());
  if (const size_t k = log_.rfind("#\t"); k != log_.npos)
    if (const size_t e = log_.find('\n', k); e != log_.npos && std::string_view(log_).substr(0, e).ends_with(kAside)) change(log_, e);
}
bool RunData::full() const {
  std::shared_lock l(m_);
  return std::any_of(titles_.begin(), titles_.end(), [](const std::string& t) { return !t.ends_with(kAside); });
}

void RunData::drop() {
  std::unique_lock l(m_);
  if (titles_.empty()) return;
  titles_.pop_back();
  if (!events_.empty() && events_.back().kind == RunEvent::Start) events_.pop_back();
  if (const size_t k = log_.rfind("#\t"); k != log_.npos && (!k || log_[k - 1] == '\n')) log_.erase(k);
}

bool RunData::feed(std::string_view line) {
  if (line.size() < 1 || (line.size() > 1 && line[1] != '\t')) return false;
  const char k = line[0];
  if (k == '#') return begin(std::string(line.substr(std::min<size_t>(2, line.size())))), true;
  if (!strchr("PpHhMmTtXSOCFRBAGWZ", k)) return false;
  const auto f = split(line, '\t');
  auto at = [&](size_t i) { return i < f.size() ? f[i] : std::string_view(); };
  std::unique_lock l(m_);
  const u32 run = (u32)titles_.size();
  const double now = events_.empty() ? 0 : events_.back().ms;
  auto sample = [&](u32 id) -> RunSample* {
    auto it = open_.find(id);
    if (it == open_.end()) return nullptr;
    auto& v = (it->second.second >> 31 ? funcs_ : calls_)[it->second.first].s;
    const u32 i = it->second.second & 0x7FFFFFFF;
    return i < v.size() ? &v[i] : nullptr;
  };
  switch (k) {
    case 'H': live_ = num(at(1)); break;
    case 'h': break;
    case 'P': put({RunEvent::Module, now, 0, num(at(2)), 0, plain(at(3))}); break;
    case 'M': put({RunEvent::Module, now, 0, num(at(1)), 0, plain(at(3))}); break;
    case 'm': put({RunEvent::Unload, now, 0, num(at(1)), 0, {}}); break;
    case 'p': put({RunEvent::Exit, now, 0, num(at(1)), 0, {}}); break;
    case 'T': put({RunEvent::Thread, now, (u32)num(at(1)), toFile(num(at(2))) ? toFile(num(at(2))) : num(at(2)), 0, {}}); break;
    case 't': put({RunEvent::ThreadEnd, now, (u32)num(at(1)), num(at(2)), 0, {}}); break;
    case 'X': {
      const u64 a = num(at(2)), own = toFile(a);
      put({RunEvent::Exception, now, (u32)num(at(4)), own ? own : a, own ? 1u : 0u, std::string(at(1)) + (at(3) == "0" ? "!" : "") + ";" + std::string(at(5)) + ";" + std::string(at(6))});
      break;
    }
    case 'S': put({RunEvent::Debug, now, 0, 0, 0, plain(at(1))}); break;
    case 'Z': sieve_.feed(line.substr(std::min<size_t>(2, line.size()))); break;
    case 'O':
      output_ += plain(at(1));
      if (output_.size() > (4u << 20)) output_.erase(0, output_.size() - (3u << 20));
      put({RunEvent::Output, now, 0, 0, 0, plain(at(1))});
      break;
    case 'W': {
      const u64 a = num(at(1)), ip = num(at(2));
      put({RunEvent::Watch, now, (u32)num(at(4)), toFile(ip) ? toFile(ip) : ip, (u32)num(at(3)), std::format("{:X}{}", toFile(a) ? toFile(a) : a, at(5) == "1" ? ";r" : at(5) == "3" ? ";rw" : "")});
      break;
    }
    case 'A': names_[num(at(1))] = plain(at(2)) + (at(3).empty() ? std::string() : "." + plain(at(3))); break;
    case 'B':
      for (auto r : split(at(1), ' '))
        if (!r.empty()) blocks_.insert(base_ + num(r));
      break;
    case 'G':
      for (auto r : split(at(1), ' '))
        if (const size_t c = r.find(':'); c != r.npos)
          if (const u64 a = toFile(num(r.substr(0, c)))) {
            const std::string b = bytes(r.substr(c + 1));
            globals_[a].assign(b.begin(), b.end());
          }
      break;
    case 'C':
    case 'F': {
      RunSample x;
      x.id = (u32)num(at(1)), x.tid = (u32)num(at(3)), x.ms = (double)num(at(4)) / 1000, x.run = run;
      const u64 va = base_ + num(at(2)), to = num(at(5));
      const std::string_view d = at(6);
      if (const u64 a = toFile(to)) x.to = a, x.inside = true;
      else {
        x.to = to;
        if (auto it = names_.find(to); it != names_.end()) x.name = it->second;
      }
      for (size_t i = 0; i * 2 + 1 < d.size(); i++) x.args.push_back(value(at(7 + i), d[i * 2], d[i * 2 + 1]));
      if (counted_ && (k == 'F' || x.inside))
        for (size_t i = 0; i + 1 < x.args.size(); i++)
          if (RunValue& t = x.args[i]; t.kind == 'a' && !x.args[i + 1].inside && x.args[i + 1].v < t.text.size()) {
            size_t n = (size_t)x.args[i + 1].v;
            while (n && ((u8)t.text[n] & 0xC0) == 0x80) n--;
            t.text.resize(n);
          }
      auto& v = (k == 'C' ? calls_ : funcs_)[va].s;
      if (v.size() >= 400) break;
      open_[x.id] = {va, (u32)v.size() | (k == 'F' ? 0x80000000u : 0)};
      put({k == 'C' ? RunEvent::Call : RunEvent::Enter, x.ms, x.tid, va, (u32)v.size(), {}});
      v.push_back(std::move(x));
      break;
    }
    case 'R':
      if (RunSample* x = sample((u32)num(at(1)))) {
        x->back = true;
        x->ret = value(at(3), 0, at(2).empty() ? '?' : at(2)[0] == 'g' ? 's' : at(2)[0]);
        for (size_t i = 4; i < f.size(); i++) {
          const size_t c = f[i].find(';');
          const u32 n = (u32)num(f[i].substr(0, c));
          if (c == f[i].npos || n >= x->args.size()) continue;
          RunValue v = value(std::string("0") + std::string(f[i].substr(c)), x->args[n].place, x->args[n].type);
          v.v = x->args[n].v, v.inside = x->args[n].inside;
          x->out.push_back({n, std::move(v)});
        }
        open_.erase(x->id);
      }
      break;
    default: break;
  }
  changed_ = true;
  if (k == 'B' || k == 'C' || k == 'F') has_ = true;
  if (!loading_ && k != 'm' && !(k == 'Z' && at(1) == "I") && log_.size() < (24u << 20)) log_.append(line), log_ += '\n';
  return true;
}

void RunData::pulse(bool now) {
  std::unique_lock l(m_);
  const double t = seconds();
  if (!changed_ || (!now && t - lastPulse_ < 0.35)) return;
  changed_ = false, lastPulse_ = t, version_++;
}

bool RunData::save(const std::wstring& path) const {
  std::shared_lock l(m_);
  return !log_.empty() && writeFile(path, "nester-calisma 1\n" + log_);
}
bool RunData::load(const std::wstring& path) {
  std::vector<u8> d;
  std::string err;
  if (!readFile(path, d, err)) return false;
  std::string_view s((const char*)d.data(), d.size());
  if (!s.starts_with("nester-calisma 1\n")) return false;
  s.remove_prefix(17);
  loading_ = true;
  for (size_t i = 0; i < s.size();) {
    const size_t j = std::min(s.find('\n', i), s.size());
    feed(s.substr(i, j - i));
    i = j + 1;
  }
  loading_ = false;
  {
    std::unique_lock l(m_);
    log_.assign(s), live_ = 0;
  }
  pulse(true);
  return true;
}
void RunData::clear() {
  {
    std::unique_lock l(m_);
    calls_.clear(), funcs_.clear(), blocks_.clear(), names_.clear(), open_.clear(), globals_.clear(), events_.clear(), titles_.clear(), output_.clear(), log_.clear(), sieve_ = {};
    changed_ = true, has_ = false;
  }
  pulse(true);
}

// ---------------------------------------------------------------- okuma

SieveScan RunData::sieve() const {
  std::shared_lock l(m_);
  return sieve_;
}
std::vector<RunSample> RunData::callsAt(u64 at) const {
  std::shared_lock l(m_);
  auto it = calls_.find(at);
  return it == calls_.end() ? std::vector<RunSample>() : it->second.s;
}
std::vector<RunSample> RunData::entriesOf(u64 func) const {
  std::shared_lock l(m_);
  auto it = funcs_.find(func);
  return it == funcs_.end() ? std::vector<RunSample>() : it->second.s;
}
bool RunData::ran(u64 b) const {
  std::shared_lock l(m_);
  return blocks_.count(b) != 0;
}
std::pair<u32, u32> RunData::coverage(const Function& f) const {
  std::shared_lock l(m_);
  u32 n = 0;
  for (auto& b : f.blocks) n += blocks_.count(b.start) != 0;
  return {n, (u32)f.blocks.size()};
}
size_t RunData::blocks() const {
  std::shared_lock l(m_);
  return blocks_.size();
}
int RunData::runs() const {
  std::shared_lock l(m_);
  return (int)titles_.size();
}
std::vector<std::string> RunData::titles() const {
  std::shared_lock l(m_);
  return titles_;
}
std::string RunData::output() const {
  std::shared_lock l(m_);
  return output_;
}
size_t RunData::eventCount() const {
  std::shared_lock l(m_);
  return events_.size();
}
std::string watchText(const RunEvent& e) {
  const size_t k = e.text.find(';');
  return e.text.substr(0, k) + (k == e.text.npos ? " adresine yazdı" : e.text.ends_with("rw") ? " adresini okuyup yazdı" : " adresini okudu") + std::format(", {} kez", e.sample);
}
std::vector<RunEvent> RunData::events(size_t from, size_t max) const {
  std::shared_lock l(m_);
  if (from >= events_.size()) return {};
  return {events_.begin() + (ptrdiff_t)from, events_.begin() + (ptrdiff_t)std::min(events_.size(), max > events_.size() - from ? events_.size() : from + max)};
}

bool RunData::own(const Session& s, u64 at) {
  const int f = s.program->functionContaining(at);
  if (f < 0) return false;
  const FuncKind k = s.map->info[(size_t)f].kind;
  return !s.program->funcs[(size_t)f].library && k != FuncKind::Library && k != FuncKind::Startup;
}

std::vector<RunText> RunData::texts(const Session& s) const {
  std::unordered_set<std::string_view> known;
  for (auto& t : s.program->strings) known.insert(t.text);
  std::vector<RunText> r;
  std::unordered_map<std::string, size_t> at;
  std::shared_lock l(m_);
  auto add = [&](const RunValue& v, u64 where) {
    if ((v.kind != 'a' && v.kind != 'w') || v.text.size() < 4 || known.count(v.text) || !readable(v.text)) return;
    auto [it, fresh] = at.try_emplace(v.text, r.size());
    if (fresh) r.push_back({v.text, v.kind == 'w', where, 0});
    r[it->second].count++;
  };
  for (auto& e : events_) {
    if ((e.kind != RunEvent::Call && e.kind != RunEvent::Enter) || !own(s, e.at)) continue;
    const auto& m = e.kind == RunEvent::Call ? calls_ : funcs_;
    auto it = m.find(e.at);
    if (it == m.end() || e.sample >= it->second.s.size()) continue;
    const RunSample& x = it->second.s[e.sample];
    for (auto& v : x.args) add(v, e.at);
    for (auto& [n, v] : x.out) add(v, e.at);
    add(x.ret, e.at);
  }
  return r;
}

// ---------------------------------------------------------------- yazıya çevirme

namespace {
std::string guidText(const u8* b) {
  u32 a;
  u16 c, d;
  std::memcpy(&a, b, 4), std::memcpy(&c, b + 4, 2), std::memcpy(&d, b + 6, 2);
  std::string s = std::format("{{{:08X}-{:04X}-{:04X}-{:02X}{:02X}-", a, c, d, b[8], b[9]);
  for (int i = 10; i < 16; i++) s += std::format("{:02X}", b[i]);
  return s + "}";
}
std::string numberOf(u64 v, int size, bool sign) {
  if (size > 0 && size < 8) v &= maskOf(size);
  if (sign && size > 0) {
    const i64 x = signExt(v, size);
    if (x < 0 && x > -65536) return std::to_string(x);
  }
  return v < 10000 ? std::to_string(v) : std::format("0x{:X}", v);
}
std::string structText(const ApiStruct& t, const std::string& b, bool x64) {
  const int w = x64 ? 0 : 1;
  std::string r;
  int n = 0;
  for (auto& q : t.f) {
    if (q.off[w] < 0 || (size_t)q.off[w] + q.size[w] > b.size() || q.size[w] > 8 || !q.size[w] || q.array) continue;
    u64 v = 0;
    std::memcpy(&v, b.data() + q.off[w], q.size[w]);
    if (!v) continue;
    if (n++ == 6) { r += ", …"; break; }
    r += (r.empty() ? "" : ", ") + q.name + " = " + numberOf(v, (int)q.size[w], !q.code.empty() && q.code[0] == 'i');
  }
  return r.empty() ? "{0}" : "{" + r + "}";
}
// Bütün bir xmm: dört float, iki double ya da dört tam sayı. Türü bilinmiyorsa değerlerin hangisine benzediğine bakılır
std::string vectorText(const std::string& b, const std::string& type) {
  float f[4];
  double d[2];
  u32 n[4];
  std::memcpy(f, b.data(), 16), std::memcpy(d, b.data(), 16), std::memcpy(n, b.data(), 16);
  auto fair = [](double x) { return x == 0 || (std::abs(x) > 1e-7 && std::abs(x) < 1e12); };
  const bool four = type.empty() ? std::all_of(f, f + 4, fair) : type == "__m128", two = type.empty() ? std::all_of(d, d + 2, fair) : type == "__m128d";
  if (four) return std::format("({:g}, {:g}, {:g}, {:g})", f[0], f[1], f[2], f[3]);
  if (two) return std::format("({:g}, {:g})", d[0], d[1]);
  return std::format("(0x{:X}, 0x{:X}, 0x{:X}, 0x{:X})", n[0], n[1], n[2], n[3]);
}
}  // namespace

std::string RunData::show(const Session& s, const RunValue& v, const ParamInfo* p, const std::string& api, int param) const {
  const Program& P = *s.program;
  const std::string code = p ? p->code : std::string(), type = p ? p->type : std::string();
  const bool pointer = v.type == 'p' || v.type == 's' || v.type == 'w' || (!code.empty() && (code[0] == 'p' || code[0] == 'h'));
  if ((v.kind == 'a' || v.kind == 'w') && (v.type == 's' || v.type == 'w' || readable(v.text))) return (v.kind == 'w' ? "L\"" : "\"") + cEscape(cut(v.text, 200)) + "\"";
  if (v.type == 'm') return v.text.size() >= 16 ? vectorText(v.text, type) : "?";
  if (v.type == 'f' || v.type == 'y') {
    if (!x64_ && v.type == 'f' && !v.place) return std::format("{:g}", std::bit_cast<double>(v.v));  // st(0)
    return std::format("{:g}f", std::bit_cast<float>((u32)v.v));
  }
  if (v.type == 'd' || v.type == 'x') return std::format("{:g}", std::bit_cast<double>(v.v));
  int size = code.empty() ? (p ? p->size : 0) : ApiParam::sizeOfCode(code, x64_);
  if (size <= 0 || size > 8) size = v.type == 'q' ? 8 : x64_ ? 8 : 4;
  if (!pointer && !api.empty())
    if (const std::string c = constantName(api, param, v.v & maskOf(size)); !c.empty()) return c;
  if (!v.v && (pointer || v.type == '?')) return pointer ? "NULL" : "0";
  if (code == "h") return std::format("0x{:X}", v.v);
  if (v.inside && (pointer || v.type == '?' || size == (x64_ ? 8 : 4))) {
    const int f = P.functionIndex(v.v);
    const std::string n = f >= 0 ? P.functionName(P.funcs[(size_t)f]) : P.importIndex(v.v) >= 0 || !P.img->isCode(v.v) ? "&" + P.label(v.v) : P.label(v.v);
    if (f < 0 && v.kind == 'b' && !type.empty())
      if (const ApiStruct* t = findStruct(type)) return n + " " + structText(*t, v.text, x64_);
    return n;
  }
  if (code == "b4" || code == "b1") return v.v & maskOf(size) ? "TRUE" : "FALSE";
  if (v.kind == 'b') {
    const std::string& b = v.text;
    const std::string low = [&] { std::string q = type; for (char& c : q) if (c >= 'A' && c <= 'Z') c = (char)(c + 32); return q; }();
    if (low.find("sockaddr") != low.npos && b.size() >= 8 && b[1] == 0) {
      const u8* q = (const u8*)b.data();
      if (q[0] == 2) return std::format("{}.{}.{}.{}:{}", q[4], q[5], q[6], q[7], q[2] << 8 | q[3]);
    }
    if ((low.find("guid") != low.npos || low.find("iid") != low.npos || low.find("clsid") != low.npos) && b.size() >= 16) return guidText((const u8*)b.data());
    if (!type.empty() && code.starts_with("pz"))
      if (const ApiStruct* t = findStruct(type)) return structText(*t, b, x64_);
    if (code.size() == 3 && code[0] == 'p' && strchr("iub", code[1]) && code[2] >= '1' && code[2] <= '8') {  // int*: gösterdiği sayı
      const int n = code[2] - '0';
      u64 x = 0;
      if (b.size() >= (size_t)n && n > 1) return std::memcpy(&x, b.data(), (size_t)n), "&(" + numberOf(x, n, code[1] == 'i') + ")";
    }
    if (const size_t k = type.find("__m128"); k != type.npos && b.size() >= 16) return "&" + vectorText(b, type.substr(k, type.find_first_of(" *", k) - k));
    if (code == "ph" || code.starts_with("pp")) {  // göstergenin göstergesi: içindeki adres ya da tutamaç
      const size_t n = x64_ ? 8 : 4;
      RunValue q;
      if (b.size() >= n) {
        std::memcpy(&q.v, b.data(), n);
        if (const u64 a = toFile(q.v)) q.v = a, q.inside = true;
        return "&(" + (q.inside ? P.label(q.v) : q.v ? std::format("0x{:X}", q.v) : std::string("NULL")) + ")";
      }
    }
    std::string h;
    const size_t n = std::min<size_t>(b.size(), 12);
    for (size_t i = 0; i < n; i++) h += std::format("{}{:02X}", i ? " " : "", (u8)b[i]);
    return std::format("0x{:X} [{}{}]", v.v, h, b.size() > n ? " …" : "");
  }
  return numberOf(v.v, size, code.empty() || code[0] == 'i');
}

std::string RunData::targetName(const Session& s, const RunSample& x) const {
  if (!x.inside) return x.name.empty() ? std::format("{:X}", x.to) : x.name;
  const int f = s.program->functionIndex(x.to);
  return f >= 0 ? s.program->functionName(s.program->funcs[(size_t)f]) : std::format("{:X}", x.to);
}

namespace {
// Hedefin imzası: bilinen içe aktarma, programın kendi fonksiyonu ya da çalışırken adı öğrenilen API
struct Target {
  Signature g;
  std::string api;  // sabit adları için
  bool known = false;
};
Target targetOf(const Session& s, const CallUse* c, const RunSample& x) {
  Target t;
  const Program& P = *s.program;
  if (c && c->import >= 0) return t.g = s.sigs->forImport((u32)c->import), t.api = P.img->imports[(size_t)c->import].name, t.known = true, t;
  if (c && c->func) return t.g = s.sigs->of(c->func), t.known = true, t;
  if (x.inside) {
    const Function* f = P.functionAt(x.to);
    if (f && f->thunkImport >= 0) return t.g = s.sigs->forImport((u32)f->thunkImport), t.api = P.img->imports[(size_t)f->thunkImport].name, t.known = true, t;
    if (f) return t.g = s.sigs->of(x.to), t.known = true, t;
  }
  if (const size_t k = x.name.rfind('.'); k != x.name.npos)
    if (const ApiProto* a = findApi(x.name.substr(k + 1))) return t.g = Signatures::forApi(*a, P.img->x64), t.api = a->name, t.known = true, t;
  return t;
}
const RunValue* valueAt(const RunSample& x, char place) {
  for (auto& v : x.args)
    if (v.place == place) return &v;
  return nullptr;
}
const CallUse* useAt(const Session& s, u64 at) {
  const int f = s.program->functionContaining(at);
  if (f < 0) return nullptr;
  const auto& v = s.map->info[(size_t)f].calls;
  const auto u = std::lower_bound(v.begin(), v.end(), at, [](const CallUse& c, u64 a) { return c.at < a; });
  return u != v.end() && u->at == at ? &*u : nullptr;
}
// Çağrının argümanları sırasıyla: yalnız hedefin gerçekten aldıkları
std::vector<std::pair<const RunValue*, const ParamInfo*>> argsOf(const Session& s, const CallUse* c, const RunSample& x, const Target& t) {
  std::vector<std::pair<const RunValue*, const ParamInfo*>> r;
  const bool x64 = s.img->x64;
  if (t.known) {
    std::unordered_set<const RunValue*> used;
    for (auto& p : t.g.params) {
      const RunValue* v = valueAt(x, placeOf(p, x64));
      r.push_back({v, &p}), used.insert(v);
    }
    if (t.g.varargs)
      for (auto& v : x.args)
        if (!used.count(&v)) r.push_back({&v, nullptr});
    return r;
  }
  const size_t n = c ? c->args.size() : 4;
  for (auto& v : x.args)
    if (r.size() < n && (x64 || v.place != 'B')) r.push_back({&v, nullptr});
  return r;
}
}  // namespace

std::string RunData::callPlaces(const Session& s, u64 at, const std::string& api) {
  RunSample x;
  x.name = api.empty() ? "" : "." + api;
  const CallUse* c = useAt(s, at);
  const Target t = targetOf(s, c, x);
  if (!t.known) return {};
  std::string r = places(t.g, s.img->x64);
  if (t.g.varargs && c)
    for (size_t k = t.g.params.size(); k < c->args.size() && r.size() < 32; k++) r += s.img->x64 && k < 4 ? "BCIJ"[k] : (char)('0' + std::min<size_t>(k, 15)), r += '?';
  return r;
}
std::string RunData::showCall(const Session& s, u64 at, const RunSample& x) const {
  const CallUse* c = useAt(s, at);
  const Target t = targetOf(s, c, x);
  std::string r = (c && !c->name.empty() ? c->name : targetName(s, x)) + "(";
  int i = 0;
  for (auto& [v, p] : argsOf(s, c, x, t)) r += (i ? ", " : "") + (v ? show(s, *v, p, t.api, i) : std::string("?")), i++;
  r += ")";
  if (x.back && x.ret.type != 'v') {
    ParamInfo q;
    q.code = t.g.retCode, q.type = t.g.retType, q.size = t.g.retSize;
    r += " = " + show(s, x.ret, &q, t.api, -1);
  }
  return r;
}

CallUse RunData::callUse(const Session& s, u64 at, const RunSample& x) const {
  const CallUse* c = useAt(s, at);
  const Target t = targetOf(s, c, x);
  CallUse u;
  u.at = at, u.import = c ? c->import : -1, u.func = c ? c->func : 0;
  u.name = c && !c->name.empty() ? c->name : t.api;
  int i = 0;
  for (auto& [v, p] : argsOf(s, c, x, t)) {
    CallUse::Arg a;
    if (v) {
      a.text = show(s, *v, p, t.api, i), a.value = v->v, a.known = v->kind != 'b';
      // Sonuç bu argümana yazılıyorsa (GetTempPath ...) çıkıştaki hâli daha anlamlı
      for (auto& [n, o] : x.out)
        if (&x.args[n] == v && (o.kind == 'a' || o.kind == 'w') && v->kind != 'a' && v->kind != 'w') a.text = show(s, o, p, t.api, i);
    }
    u.args.push_back(std::move(a)), i++;
  }
  return u;
}
Step RunData::describe(const Session& s, u64 at, const RunSample& x) const { return describeCall(*s.program, callUse(s, at, x)); }

std::vector<std::pair<u64, RunSample>> RunData::callList(u64 from) const {
  std::vector<std::pair<u64, RunSample>> v;
  std::shared_lock l(m_);
  bool in = !from || !funcs_.count(from);
  for (auto& e : events_)
    if (e.kind == RunEvent::Start) in = !from || !funcs_.count(from);
    else if (e.kind == RunEvent::Enter && e.at == from) in = true;
    else if (e.kind == RunEvent::Call && in)
      if (auto it = calls_.find(e.at); it != calls_.end() && e.sample < it->second.s.size()) v.push_back({e.at, it->second.s[e.sample]});
  return v;
}

std::vector<RunData::LiveTrick> RunData::tricks(const Session& s) const {
  std::vector<LiveTrick> r;
  const Program& P = *s.program;
  std::set<std::pair<u64, std::string>> have;
  for (auto& t : s.tricks) {
    have.insert({t.at, t.title});
    const int f = P.functionContaining(t.at);
    if (f < 0) continue;
    const Function& fn = P.funcs[(size_t)f];
    if (const int b = fn.blockAt(t.at); b >= 0 && ran(fn.blocks[(size_t)b].start)) r.push_back({t, false});
  }
  std::map<u64, std::vector<CallUse>> calls;
  for (auto& [at, x] : callList())
    if (const int f = P.functionContaining(at); f >= 0 && own(s, at)) calls[P.funcs[(size_t)f].va].push_back(callUse(s, at, x));
  std::vector<std::pair<std::string, u64>> seen;
  for (auto& t : texts(s)) seen.push_back({t.text, t.at});
  for (auto& t : findLiveTricks(P, *s.map, calls, seen))
    if (have.insert({t.at, t.title}).second) r.push_back({std::move(t), true});
  return r;
}

std::vector<Step> RunData::behaviour(const Session& s, u8 least, size_t max) const {
  std::vector<Step> r;
  std::unordered_set<std::string> seen;
  for (auto& [at, x] : callList(s.program->mainVa)) {  // main'den öncesi derleyicinin hazırlığıdır
    if (r.size() >= max) break;
    Step t = describe(s, at, x);
    if (t.text.empty() || t.weight < least + !own(s, at) || !seen.insert(t.text).second) continue;
    r.push_back(std::move(t));
  }
  return r;
}

// ---------------------------------------------------------------- C koduna işleme

// Bir çağrının görülen değerleri, kısa: "yol = "C:\\a.txt" -> 0x1C8"
std::vector<std::string> RunData::remarks(const Session& s, const CallUse& c, const std::vector<RunSample>& v) const {
  std::vector<std::string> r;
  const bool indirect = c.import < 0 && !c.func;
  if (indirect) {  // hedefi kodda belli değildi
    std::vector<std::string> to;
    for (auto& x : v)
      if (std::string n = targetName(s, x); std::find(to.begin(), to.end(), n) == to.end()) to.push_back(std::move(n));
    std::string t = "hedef ";
    for (size_t i = 0; i < to.size() && i < 4; i++) t += (i ? ", " : "") + to[i];
    if (to.size() > 4) t += std::format(" ve {} hedef daha", to.size() - 4);
    r.push_back(t);
  }
  std::vector<std::string> seen;
  for (auto& x : v) {
    const Target t = targetOf(s, &c, x);
    std::string q;
    size_t i = 0;
    const auto args = argsOf(s, &c, x, t);
    auto nameOf = [&](size_t k) {
      if (k < c.args.size() && shortName(c.args[k].text)) return c.args[k].text;
      if (k < args.size() && args[k].second && !args[k].second->name.empty()) return args[k].second->name;
      return std::format("{}. değer", k + 1);
    };
    for (auto& [val, p] : args) {
      const size_t k = i++;
      if (!val || (k < c.args.size() && constant(c.args[k]))) continue;
      if ((val->text.empty() || (val->kind != 'a' && val->kind != 'w')) && std::any_of(x.out.begin(), x.out.end(), [&](auto& o) { return &x.args[o.first] == val; })) continue;  // çıkışta yazılan yer
      if (k < c.args.size() && c.args[k].text.starts_with('&') && val->kind == 'b' && !val->text.empty()) {
        const std::string w = show(s, *val, p, t.api, (int)k);
        if (w.starts_with("0x") || w.starts_with('&')) continue;  // yığındaki yapının adresi bir şey anlatmaz
      }
      q += (q.empty() ? "" : ", ") + nameOf(k) + " = " + show(s, *val, p, t.api, (int)k);
    }
    for (auto& [n, o] : x.out)
      for (size_t k = 0; k < args.size(); k++) {
        if (args[k].first != &x.args[n]) continue;
        std::string w = show(s, o, args[k].second, t.api, (int)k), m = nameOf(k);
        if (m.starts_with('&') && w.starts_with("&(")) m.erase(0, 1), w = w.substr(2, w.size() - 3);  // &sayac = &(7) -> sayac = 7
        else if (m.starts_with('&') && w.starts_with('{')) m.erase(0, 1);
        q += (q.empty() ? "" : ", ") + std::string("çıkışta ") + m + " = " + w;
      }
    if (x.back && x.ret.type != 'v' && (t.g.retSize || !t.known)) {
      ParamInfo p;
      p.code = t.g.retCode, p.type = t.g.retType, p.size = t.g.retSize;
      q += (q.empty() ? "" : " ") + std::string("-> ") + show(s, x.ret, &p, t.api, -1);
    }
    if (!q.empty() && std::find(seen.begin(), seen.end(), q) == seen.end()) seen.push_back(std::move(q));
  }
  for (size_t i = 0; i < seen.size() && i < 3; i++) r.push_back(seen[i]);
  if (seen.size() > 3) r.push_back(std::format("{} değişik değer daha", seen.size() - 3));
  return r;
}

u64 RunData::stamp(const Function& f, const Decompiled& d) const {
  std::shared_lock l(m_);
  u64 h = titles_.size();
  auto mix = [&](u64 x) { h = (h ^ x) * 0x9E3779B97F4A7C15ull, h ^= h >> 29; };
  for (auto& b : f.blocks)
    if (blocks_.count(b.start)) mix(b.start);
  auto take = [&](const std::unordered_map<u64, Hot>& m, u64 at) {
    if (auto it = m.find(at); it != m.end())
      for (auto& x : it->second.s) mix((u64)x.run << 32 | x.id), mix(x.back);
  };
  take(funcs_, f.va);
  for (auto& c : d.calls) take(calls_, c.at);
  return h;
}

std::shared_ptr<const Decompiled> RunData::annotate(const Session& s, const Function& f, const Decompiled& d) const {
  auto r = std::make_shared<Decompiled>(d);
  auto note = [](CodeLine& l, const std::string& t) {
    const bool more = !l.tokens.empty() && l.tokens.back().kind == Tok::Live;
    const std::string x = more ? " | " + t : (l.text.empty() ? "" : "  ") + std::string("//> ") + t;
    const u32 at = (u32)l.text.size() + (more || l.text.empty() ? 0 : 2);
    l.text += x;
    if (more) l.tokens.back().len = (u32)l.text.size() - l.tokens.back().pos;
    else l.tokens.push_back({at, (u32)l.text.size() - at, Tok::Live});
  };
  auto head = [&](size_t& at, const std::string& t) {
    CodeLine l;
    l.va = f.va;
    note(l, t);
    r->lines.insert(r->lines.begin() + (ptrdiff_t)at++, std::move(l));
  };
  const auto [n, all] = coverage(f);
  size_t top = 0;
  if (!n) return full() ? head(top, "Bu fonksiyon çalışmadı") : void(), r;
  // Çağrılar
  std::unordered_map<u64, size_t> line;
  for (size_t i = 0; i < r->lines.size(); i++)
    for (auto& t : r->lines[i].tokens)
      if (t.at) line.try_emplace(t.at, i);
  for (auto& c : d.calls) {
    const auto v = callsAt(c.at);
    if (v.empty()) continue;
    size_t i = SIZE_MAX;
    if (auto it = line.find(c.at); it != line.end()) i = it->second;
    else {  // çağrının adı satırda işaretli değil: ondan önceki en yakın satır
      u64 best = 0;
      for (size_t k = 0; k < r->lines.size(); k++)
        if (const u64 a = r->lines[k].va; a && a <= c.at && a > best) best = a, i = k;
    }
    if (i == SIZE_MAX) continue;
    std::string t;
    for (auto& q : remarks(s, c, v)) t += (t.empty() ? "" : "; ") + q;
    if (!t.empty()) note(r->lines[i], cut(t, 400));
  }
  // Hiç girilmeyen dallar: her birinin ilk satırı
  if (n < all) {
    bool off = false;
    for (auto& l : r->lines) {
      if (!l.va) continue;
      const int b = f.blockAt(l.va);
      if (b < 0) continue;
      const bool on = ran(f.blocks[(size_t)b].start);
      l.run = on ? 1 : 2;
      if (!on && !off) note(l, "çalışmadı");
      off = !on;
    }
  } else {
    for (auto& l : r->lines)
      if (l.va) l.run = 1;
  }
  // Baştaki özet
  std::string t = n < all ? std::format("Çalıştı: {} bloktan {}'i yürüdü", all, n) : std::string("Çalıştı: bütün dallarına girildi");
  head(top, t);
  const auto runs = entriesOf(f.va);
  std::vector<std::string> shown;
  const Signature& g = s.sigs->of(f.va);
  for (auto& x : runs) {
    std::string q = s.program->functionName(f) + "(";
    for (size_t i = 0; i < g.params.size(); i++) {
      const RunValue* v = valueAt(x, placeOf(g.params[i], x64_));
      q += (i ? ", " : "") + (v ? show(s, *v, &g.params[i]) : std::string("?"));
    }
    q += ")";
    if (x.back && x.ret.type != 'v') {
      ParamInfo p;
      p.code = g.retCode, p.type = g.retType, p.size = g.retSize;
      q += " -> " + show(s, x.ret, &p);
    }
    if (x.inside)
      if (const int k = s.program->functionContaining(x.to - 1); k >= 0) q += "   çağıran " + s.program->functionName(s.program->funcs[(size_t)k]);
    if (std::find(shown.begin(), shown.end(), q) == shown.end()) shown.push_back(std::move(q));
  }
  for (size_t i = 0; i < shown.size() && i < 4; i++) head(top, cut(shown[i], 300));
  // Fonksiyonun kullandığı genel değişkenlerin son hâli
  std::map<u64, std::string> seen;
  for (auto& l : d.lines)
    for (auto& k : l.tokens)
      if (k.kind == Tok::Global && k.ref && seen.size() < 200) seen.try_emplace(k.ref, l.text.substr(k.pos, k.len));
  std::string last;
  int count = 0;
  {
    std::shared_lock l(m_);
    for (auto& [va, name] : seen) {
      auto it = globals_.upper_bound(va);
      if (it == globals_.begin()) continue;
      --it;
      const size_t off = (size_t)(va - it->first);
      if (off >= it->second.size() || count >= 8) continue;
      const u8* b = it->second.data() + off;
      const size_t left = it->second.size() - off, ps = x64_ ? 8 : 4;
      size_t txt = 0;
      while (txt < left && txt < 80 && b[txt] >= 0x20 && b[txt] < 0x7F) txt++;
      std::string w;
      if (txt >= 4 && (txt == left || !b[txt])) w = "\"" + cEscape(std::string((const char*)b, txt)) + "\"";
      else if (left >= ps) {
        u64 x = 0;
        std::memcpy(&x, b, ps);
        if ((x >> 32) && !toFile(x) && x64_ && (x >> 47)) x &= 0xFFFFFFFF;
        w = numberOf(x, (int)ps, false);
      } else continue;
      last += (last.empty() ? "" : ", ") + name + " = " + w, count++;
    }
  }
  if (!last.empty()) head(top, "Çalışma sonunda: " + cut(last, 300));
  return r;
}

}  // namespace nester
