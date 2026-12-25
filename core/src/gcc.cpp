#include "gcc.h"

namespace nester::gcc {
namespace {

// Değişken boylu sayılar ve şifreli işaretçiler (DW_EH_PE_*)
struct Cursor {
  const Image& I;
  u64 at = 0;
  bool ok = true;

  template <class T>
  T get() {
    T v{};
    if (!I.read(at, v)) ok = false;
    at += sizeof v;
    return v;
  }
  u64 uleb() {
    u64 v = 0;
    for (int sh = 0; sh < 64; sh += 7) {
      const u8 b = get<u8>();
      v |= (u64)(b & 0x7F) << sh;
      if (!(b & 0x80) || !ok) return v;
    }
    ok = false;
    return v;
  }
  i64 sleb() {
    u64 v = 0;
    for (int sh = 0; sh < 64;) {
      const u8 b = get<u8>();
      v |= (u64)(b & 0x7F) << sh, sh += 7;
      if (b & 0x80 && ok) continue;
      if (b & 0x40 && sh < 64) v |= ~0ull << sh;
      return (i64)v;
    }
    ok = false;
    return 0;
  }
  // Dosyadan okunan uzunluk 64 bitte taşıp geri sardırabilir: ilerleme görüntünün içinde kalmalı
  void skip(u64 n) {
    if (n > I.available(at)) ok = false;
    else at += n;
  }
  // Biçim alt dört bitte, neye göre olduğu üst üç bitte; 0x80: değer, adresin durduğu hücreyi gösterir
  u64 pointer(u8 enc, u64 func = 0, bool follow = true) {
    if (enc == 0xFF) return 0;
    if ((enc & 0x70) == 0x50) at = (at + (u64)I.ptrSize() - 1) & ~((u64)I.ptrSize() - 1);
    const u64 here = at;
    u64 v = 0;
    switch (enc & 15) {
      case 0: v = I.x64 ? get<u64>() : get<u32>(); break;
      case 1: v = uleb(); break;
      case 2: v = get<u16>(); break;
      case 3: v = get<u32>(); break;
      case 4: case 12: v = get<u64>(); break;
      case 9: v = (u64)sleb(); break;
      case 10: v = (u64)(i64)get<i16>(); break;
      case 11: v = (u64)(i64)get<i32>(); break;
      default: ok = false; return 0;
    }
    if (!v || !ok) return 0;
    switch (enc & 0x70) {
      case 0x10: v += here; break;
      case 0x40: v += func; break;
      default: break;
    }
    if (!I.x64) v = (u32)v;
    if (enc & 0x80 && follow && !I.readPtr(v, v)) ok = false;
    return v;
  }
};
bool encoding(u8 e) {
  const int f = e & 15, b = e & 0x70;
  return e == 0xFF || ((f <= 4 || (f >= 9 && f <= 12)) && (b == 0 || b == 0x10 || b == 0x30 || b == 0x40 || b == 0x50));
}

struct Cfa {
  int reg = 4;  // i386: 4 esp, 5 ebp
  i64 off = 4;
};
// Yığını anlatan komutları pc'ye kadar işler
bool run(const Image& I, const Frame& f, u64 from, u64 to, u64 pc, u64& loc, Cfa& c, std::vector<Cfa>& stack) {
  Cursor q{I, from};
  while (q.at < to && q.ok) {
    const u8 op = q.get<u8>();
    u64 step = 0;
    switch (op >> 6) {
      case 1: step = (u64)(op & 63) * f.codeAlign; break;
      case 2: q.uleb(); continue;
      case 3: continue;
      default:
        switch (op) {
          case 0x00: case 0x2D: continue;
          case 0x01: q.pointer(0); return false;
          case 0x02: step = (u64)q.get<u8>() * f.codeAlign; break;
          case 0x03: step = (u64)q.get<u16>() * f.codeAlign; break;
          case 0x04: step = (u64)q.get<u32>() * f.codeAlign; break;
          case 0x05: case 0x09: case 0x14: case 0x2F: q.uleb(), q.uleb(); continue;
          case 0x06: case 0x07: case 0x08: case 0x2E: q.uleb(); continue;
          case 0x0A:
            if (stack.size() > 100) return false;
            stack.push_back(c);
            continue;
          case 0x0B:
            if (stack.empty()) return false;
            c = stack.back(), stack.pop_back();
            continue;
          case 0x0C: c.reg = (int)q.uleb(), c.off = (i64)q.uleb(); continue;
          case 0x0D: c.reg = (int)q.uleb(); continue;
          case 0x0E: c.off = (i64)q.uleb(); continue;
          case 0x0F: c.reg = -1, q.skip(q.uleb()); continue;
          case 0x10: case 0x16: q.uleb(), q.skip(q.uleb()); continue;
          case 0x11: case 0x15: q.uleb(), q.sleb(); continue;
          case 0x12: c.reg = (int)q.uleb(), c.off = q.sleb() * f.dataAlign; continue;
          case 0x13: c.off = q.sleb() * f.dataAlign; continue;
          default: return false;
        }
    }
    if (loc + step > pc) return true;
    loc += step;
  }
  return q.ok;
}
}  // namespace

std::vector<Frame> frames(const Image& I) {
  std::vector<Frame> best;
  for (auto& s : I.sections) {
    if (s.exec() || !s.read()) continue;
    // Bölümün adı kısaltılmış olabilir ("/4"): ortak kaydın biçiminden tanınır
    struct Cie {
      u64 insn = 0, end = 0;
      u32 codeAlign = 1;
      i32 dataAlign = -4;
      u8 fde = 0, lsda = 0xFF;
      bool aug = false;
    };
    std::unordered_map<u64, Cie> cies;
    std::vector<Frame> v;
    const u64 start = I.base + s.rva, stop = start + std::min<u64>(s.vsize, I.available(start));
    for (u64 at = start; at + 8 < stop;) {
      Cursor q{I, at};
      const u32 len = q.get<u32>();
      if (!len) {  // nesne dosyalarının sonları
        at += 4;
        if (cies.empty()) break;
        continue;
      }
      const u64 body = q.at, end = body + len;
      if (len < 8 || end > stop) break;
      const u32 id = q.get<u32>();
      if (!id) {
        const u8 ver = q.get<u8>();
        std::string aug;
        for (char c; aug.size() < 12 && (c = (char)q.get<u8>()) != 0;) aug += c;
        if ((ver != 1 && ver != 3) || (!aug.empty() && aug[0] != 'z') || !q.ok) break;
        Cie c;
        c.codeAlign = (u32)q.uleb(), c.dataAlign = (i32)q.sleb();
        ver == 1 ? (void)q.get<u8>() : (void)q.uleb();
        c.aug = !aug.empty();
        const u64 n = c.aug ? q.uleb() : 0;
        if (q.at > end || n > end - q.at) break;
        c.insn = q.at + n, c.end = end;
        for (char k : aug) {
          if (k == 'L') c.lsda = q.get<u8>();
          else if (k == 'R') c.fde = q.get<u8>();
          else if (k == 'P') q.pointer(q.get<u8>(), 0, false);
        }
        // Ortak komutlar her fonksiyon için yeniden işlenir; derleyicinin yazdığı birkaç on bayttır
        if (!q.ok || c.insn > end || end - c.insn > 512 || !c.codeAlign || !encoding(c.fde) || !encoding(c.lsda)) break;
        cies[at] = c;
      } else {
        const auto it = cies.find(body - id);
        if (it == cies.end()) break;
        const Cie& c = it->second;
        Frame f;
        f.begin = q.pointer(c.fde), f.end = f.begin + q.pointer(c.fde & 15);
        if (!q.ok) break;
        if (c.aug) {
          const u64 n = q.uleb();
          if (q.at > end || n > end - q.at) break;
          f.code = q.at + n;
          if (n && c.lsda != 0xFF) f.lsda = q.pointer(c.lsda, f.begin);
        } else {
          f.code = q.at;
        }
        f.codeEnd = end, f.cie = c.insn, f.cieEnd = c.end, f.codeAlign = c.codeAlign, f.dataAlign = c.dataAlign;
        if (f.begin && I.isCode(f.begin) && f.end > f.begin && I.isCode(f.end - 1)) v.push_back(f);
      }
      at = end;
    }
    if (v.size() > best.size()) best = std::move(v);
  }
  std::sort(best.begin(), best.end(), [](auto& a, auto& b) { return a.begin < b.begin; });
  best.erase(std::unique(best.begin(), best.end(), [](auto& a, auto& b) { return a.begin == b.begin; }), best.end());
  return best;
}

bool frameAt(const Image& I, const Frame& f, u64 pc, UnwindFrame& out) {
  Cfa c;
  std::vector<Cfa> stack;
  u64 loc = f.begin;
  if (!run(I, f, f.cie, f.cieEnd, pc, loc, c, stack)) return false;
  loc = f.begin;
  if (!run(I, f, f.code, f.codeEnd, pc, loc, c, stack)) return false;
  out = {};
  // CFA, dönüş adresinin üstüdür: girişteki esp + 4
  if (c.reg == 4) return out.sp = (i32)(4 - c.off), true;
  if (c.reg != 5) return false;
  out.reg = 5, out.regOff = (i32)(4 - c.off), out.sp = out.regOff;
  return true;
}

Tables::Tables(const Image& i) : I(i), left_(i) {
  for (auto& m : I.imports) iat_[m.iat] = &m.name;
}

std::string Tables::typeAt(u64 t) const {
  const auto [it, fresh] = types_.try_emplace(t);
  if (fresh) {
    if (left_.left) it->second = readType(t);
    left_.take(it->second.size() * 8 + 256);  // adın çözülmesi okunmasından uzun sürer
  }
  return it->second;
}

std::string Tables::readType(u64 t) const {
  auto import = [&](u64 a) -> std::string {
    const auto it = iat_.find(a);
    if (it == iat_.end()) return "";
    const size_t k = it->second->find("_ZTI");
    return k == std::string::npos ? "" : demangleItaniumType(std::string_view(*it->second).substr(k + 4));
  };
  if (std::string s = import(t); !s.empty()) return s;
  u64 n = 0;
  if (!I.readPtr(t, n)) return "";
  if (std::string s = import(n); !s.empty()) return s;  // başka DLL'deki tip kaydı
  if (!I.readPtr(t + (u64)I.ptrSize(), n) || !I.contains(n)) return "";
  const std::string s = I.readCString(n, 4096);
  if (s.empty() || !std::all_of(s.begin(), s.end(), [](char c) { return (u8)c > 32 && (u8)c < 127; })) return "";
  return demangleItaniumType(s);
}

Table Tables::read(u64 at, u64 func, u64 begin, u64 end) const {
  Table r;
  Cursor q{I, at};
  const u8 startEnc = q.get<u8>();
  if (!q.ok || !encoding(startEnc) || (startEnc != 0xFF && (startEnc & 15) == 1)) return r;
  const u64 start = startEnc == 0xFF ? begin : q.pointer(startEnc, begin);
  const u8 typeEnc = q.get<u8>();
  if (!encoding(typeEnc)) return r;
  u64 types = 0;
  if (typeEnc != 0xFF) types = q.uleb(), types += q.at;
  const u8 siteEnc = q.get<u8>();
  const u64 len = q.uleb();
  if (!q.ok || (siteEnc != 1 && siteEnc != 3 && siteEnc != 0x0B) || len > 0x400000 || !I.contains(q.at, (size_t)len)) return r;
  const u64 sites = q.at, actions = sites + len;
  if (typeEnc != 0xFF && types < actions) return r;
  const int size = (typeEnc & 15) == 0 ? I.ptrSize() : (typeEnc & 7) == 2 ? 2 : (typeEnc & 7) == 4 ? 8 : 4;
  auto type = [&](i64 k) -> std::string {
    if (typeEnc == 0xFF || k <= 0 || k > 100000) return "?";
    Cursor c{I, types - (u64)k * (u64)size};
    const u64 t = c.pointer(typeEnc, begin);
    if (!t) return "...";
    const std::string s = typeAt(t);
    return s.empty() ? "?" : s;
  };
  std::map<std::tuple<u64, u8, std::string>, size_t> made;  // aynı yere giden, aynı tipi yakalayan aralıklar birleşir
  u64 last = 0;
  while (q.at < actions) {
    const u64 a = q.pointer(siteEnc), n = q.pointer(siteEnc), pad = q.pointer(siteEnc), act = q.uleb();
    if (!q.ok || a < last || end < begin || a > end - begin || n > end - begin - a || !left_.take(4)) return r;
    last = a + n;
    if (!pad) continue;
    const u64 to = start + pad;
    if (!I.isCode(to)) return r;
    auto add = [&](EhBlock::Kind k, const std::string& t, int index) {
      if (!left_.take(16 + t.size())) return;
      const auto [it, fresh] = made.try_emplace({to, (u8)k, t}, r.blocks.size());
      if (!fresh) {
        EhBlock& b = r.blocks[it->second];
        b.begin = std::min(b.begin, begin + a), b.end = std::max(b.end, begin + a + n);
        return;
      }
      EhBlock b;
      b.kind = k, b.func = func, b.handler = to, b.begin = begin + a, b.end = begin + a + n, b.type = t, b.pad = true, b.index = index;
      left_.take(2 * sizeof b + t.size());
      r.blocks.push_back(std::move(b));
    };
    bool caught = false;
    Cursor c{I, actions + act - 1};
    for (int g = 0; act && g < 64; g++) {
      const i64 filter = c.sleb();
      const u64 here = c.at;
      const i64 next = c.sleb();
      if (!c.ok) return r;
      if (filter > 0) add(EhBlock::Catch, type(filter), (int)filter), caught = true;
      if (!next) break;
      c.at = here + (u64)next;
    }
    if (!caught) add(EhBlock::Cleanup, "", 0);
  }
  r.valid = q.at == actions;
  return r;
}

void joinColdParts(Image& I) {
  if (!I.rich.empty() || I.unwind.empty()) return;
  // Parça, giriş kodu olmadan kurulu bir yığınla başlar
  std::vector<u32> parts;
  std::vector<Frame> fr;
  if (!I.x64) fr = frames(I);
  for (u32 i = 0; i < I.unwind.size(); i++) {
    const UnwindEntry& u = I.unwind[i];
    if (u.root != u.begin) continue;
    if (!I.x64) {
      const auto it = std::lower_bound(fr.begin(), fr.end(), I.base + u.begin, [](const Frame& f, u64 v) { return f.begin < v; });
      UnwindFrame s;
      if (it != fr.end() && it->begin == I.base + u.begin && frameAt(I, *it, it->begin, s) && (s.sp || s.reg >= 0)) parts.push_back(i);
      continue;
    }
    u8 h[4]{};
    if (!u.info || !I.read(I.base + u.info, h) || h[1] || !h[2]) continue;
    bool plain = true;
    for (int k = 0; k < h[2]; k++) {
      u16 c = 0;
      I.read(I.base + u.info + 4 + 2ull * (u32)k, c);
      const int op = c >> 8 & 15;
      plain &= op != 10;  // işletim sisteminin girdiği yerler
      k += op == 1 ? (c >> 12 ? 2 : 1) : op == 4 || op == 8 ? 1 : op == 5 || op == 9 ? 2 : 0;
    }
    if (plain) parts.push_back(i);
  }
  if (parts.empty()) return;
  std::vector<u8> cold(I.unwind.size(), 0);
  for (u32 k : parts) cold[k] = 1;
  auto index = [&](u64 rva) -> int {
    auto it = std::upper_bound(I.unwind.begin(), I.unwind.end(), rva, [](u64 v, const UnwindEntry& e) { return v < e.begin; });
    return it == I.unwind.begin() || rva >= (--it)->end ? -1 : (int)(it - I.unwind.begin());
  };
  // Parçaya atlayan ya da parçanın geri atladığı fonksiyon
  std::map<u32, std::map<u32, int>> votes;
  for (auto& s : I.sections) {
    if (!s.exec()) continue;
    const u64 b = I.base + s.rva;
    const u8* p = I.at(b);
    const size_t n = p ? std::min<size_t>(s.vsize, I.available(b)) : 0;
    for (size_t i = 0; i + 6 <= n; i++) {
      const int at = p[i] == 0xE9 ? 1 : p[i] == 0x0F && (p[i + 1] & 0xF0) == 0x80 ? 2 : 0;
      if (!at) continue;
      i32 rel = 0;
      std::memcpy(&rel, p + i + at, 4);
      const i64 to = (i64)s.rva + (i64)i + at + 4 + rel;
      if (to <= 0 || (u64)to >= I.mem.size()) continue;
      const int k = index((u64)to), from = index(s.rva + i);
      if (k < 0 || from < 0 || k == from || cold[(size_t)k] == cold[(size_t)from]) continue;
      if (cold[(size_t)k]) votes[(u32)k][I.unwind[(size_t)from].begin]++;
      else if ((u64)to != I.unwind[(size_t)k].begin) votes[(u32)from][I.unwind[(size_t)k].begin]++;
    }
  }
  for (auto& [k, v] : votes) {
    const auto best = std::max_element(v.begin(), v.end(), [](auto& a, auto& b) { return a.second < b.second; });
    I.unwind[k].root = best->first, I.unwind[k].cold = true;
  }
}

void findStackGuard(Program& p) {
  const Image& I = *p.img;
  if (!I.rich.empty() || I.managed) return;
  // __stack_chk_fail: adı silinmişse yazdığı iletiden bulunur
  u64 fail = 0;
  for (auto& f : p.funcs)
    if (p.symbol(f.va) == "__stack_chk_fail") fail = f.va;
  const std::string_view all((const char*)I.mem.data(), I.mem.size());
  if (const size_t k = fail ? all.npos : all.find("*** stack smashing detected ***"); k != all.npos)
    for (auto& x : p.xrefsTo(I.base + k))
      if (const int f = p.functionContaining(x.from); f >= 0) fail = p.funcs[(size_t)f].va;
  if (!fail) return;
  // Çağıranlar: "mov rax, [yerel]; sub rax, [nöbetçi]; jne hata". Nöbetçiye bir işaretçi üzerinden de gidilir (.refptr)
  std::map<u64, int> votes;
  int total = 0;
  for (auto& x : p.xrefsTo(fail)) {
    if (x.kind != XrefKind::Call || total >= 64) continue;
    const int k = p.functionContaining(x.from);
    if (k < 0) continue;
    const Function& f = p.funcs[(size_t)k];
    const int b = f.blockAt(x.from);
    if (b < 0) continue;
    for (u32 q : f.blocks[(size_t)b].pred) {
      x86::Insn in;
      const x86::Operand* cell = nullptr;
      x86::Operand keep;
      for (u64 a = f.blocks[q].start; a < f.blocks[q].end && p.decode(a, in); a = in.next())
        if (in.mn == x86::I_sub || in.mn == x86::I_xor || in.mn == x86::I_cmp) {
          cell = nullptr;
          for (int i = 0; i < 2; i++)
            if (in.op[i].isMem() && in.op[i].size == I.ptrSize()) keep = in.op[i], cell = &keep;
        }
      if (!cell) continue;
      total++;
      if (cell->absMem()) { votes[(u64)cell->imm]++; continue; }
      if (cell->index || cell->disp || cell->base.cls != x86::RC::Gpr) continue;
      const u8 reg = cell->base.idx;
      std::set<u64> to;
      for (auto& bl : f.blocks)
        for (u64 a = bl.start; a < bl.end && p.decode(a, in); a = in.next()) {
          u64 v = 0;
          if (in.mn != x86::I_mov || !in.op[0].isGpr() || in.op[0].reg.idx != reg || !in.op[1].absMem()) continue;
          const Section* s = I.sectionAt((u64)in.op[1].imm);
          if (s && !s->write() && I.readPtr((u64)in.op[1].imm, v) && I.contains(v)) to.insert(v);
        }
      for (u64 v : to) votes[v]++;
    }
  }
  if (votes.empty()) return;
  const auto best = std::max_element(votes.begin(), votes.end(), [](auto& a, auto& b) { return a.second < b.second; });
  const Section* s = I.sectionAt(best->first);
  if (best->second * 10 < total * 7 || !s || s->exec()) return;
  p.stackGuard = best->first;
  p.setAutoName(best->first, "__stack_chk_guard"), p.setAutoName(fail, "__stack_chk_fail");
  if (const int k = p.functionIndex(fail); k >= 0) p.funcs[(size_t)k].library = p.funcs[(size_t)k].noreturn = true;
}

}  // namespace nester::gcc
