#include "rebuild.h"

#include <map>

#include "nester/x86.h"

namespace nester {
using namespace x86;

namespace {

constexpr u64 kSentinel = 0x7DFE0000;  // yönlendirmenin döneceği sahte adres: jmp biçimini ayırt eder
constexpr u32 kPage = 0x1000;

u32 up(u32 v, u32 a) { return (v + a - 1) & ~(a - 1); }

struct Ref {
  std::string dll, name;  // dll küçük harfle; sıra numarasıyla dışa verilenlerde name "#12"
  u32 ordinal = 0;
  bool operator<(const Ref& o) const { return std::tie(dll, name) < std::tie(o.dll, o.name); }
  bool operator==(const Ref& o) const { return dll == o.dll && name == o.name; }
};

struct Desc {
  std::string dll;
  u32 iat = 0;  // FirstThunk
  std::vector<Ref> refs;
};

bool vmpSection(const Section& s) { return s.name.rfind(".vmp", 0) == 0; }

template <class T>
void put(std::vector<u8>& b, size_t at, T v) {
  if (at + sizeof v <= b.size()) std::memcpy(&b[at], &v, sizeof v);
}
template <class T>
T get(const std::vector<u8>& b, size_t at) {
  T v{};
  if (at + sizeof v <= b.size()) std::memcpy(&v, &b[at], sizeof v);
  return v;
}

}  // namespace

Rebuilt rebuild(Emulator& E, FakeWindows& W, const Image& img, u64 oep) {
  Rebuilt r;
  const bool x64 = img.x64;
  const u32 p = x64 ? 8 : 4;
  const u64 base = img.base;
  if (img.file.empty() || img.sections.empty()) return r.why = "özgün dosya yok", r;
  const u32 size = up((u32)img.mem.size(), kPage);

  // ---- döküm ----
  std::vector<u8> mem(size);
  size_t missing = 0;
  for (u32 o = 0; o < size; o += kPage)
    if (!E.read(base + o, &mem[o], kPage)) missing++;
  if (missing) r.notes.push_back(std::format("dökümde okunamayan {} sayfa sıfırla dolduruldu", missing));

  auto apiOf = [&](u64 v, Ref& out) {
    FakeWindows::Module* m = nullptr;
    const FakeWindows::Fn* f = W.fnAt(v, &m);
    if (!f || !m || m->target) return false;
    out = {m->name, f->name, f->ordinal};
    return true;
  };

  // ---- IAT taraması: API adresi tutan hücreler ----
  std::map<u32, Ref> slots;  // rva -> API
  for (u32 o = kPage; o + p <= size; o += p) {
    const u64 v = x64 ? get<u64>(mem, o) : get<u32>(mem, o);
    if (Ref a; v > 0xFFFF && apiOf(v, a)) slots[o] = a;
  }
  r.slots = slots.size();

  // ---- dolaylı içe aktarma çağrıları: paketin bölümüne giden call'lar emülatörde yürütülüp vardıkları API bulunur ----
  struct Site {
    u32 rva = 0;
    u8 len = 0;       // üzerine yazılabilecek bayt
    u8 kind = 0;      // 0 call, 1 jmp, 2 mov reg
    u8 reg = 0;
    Ref api;
  };
  std::vector<Site> sites;
  auto inVmp = [&](u64 va) {
    const Section* s = img.contains(va) ? img.sectionAt(va) : nullptr;
    return s && vmpSection(*s);
  };
  auto inCode = [&](u64 va) {
    const Section* s = img.contains(va) ? img.sectionAt(va) : nullptr;
    return s && !vmpSection(*s) && s->exec();
  };
  {
    const Emulator::Cpu saved = E.saveCpu();
    const auto ext = E.onExternal;
    const auto fresh = E.onFresh;
    const auto block = E.onBlock;
    const auto fault = E.onFault;
    const auto sys = E.onSyscall;
    const u64 stack = E.alloc(0x20000);
    u64 hit = 0, back = 0;
    E.onExternal = [&](Emulator& e, u64 ip) { return hit = ip, e.interrupt(), false; };
    E.onFresh = {};
    E.onFault = {}, E.onSyscall = {};
    u64 site = 0;
    E.onBlock = [&](Emulator&, u64 b) { return !(b > site && b <= site + 16 && inCode(b)) || (back = b, false); };
    for (const Section& s : img.sections) {
      if (!s.exec() || vmpSection(s) || !stack) continue;
      for (u64 va = base + s.rva, end = base + s.rva + std::min(s.vsize, size - s.rva); va < end;) {
        Insn in;
        const u32 o = (u32)(va - base);
        if (!decode(&mem[o], (size_t)(end - va), va, x64, in) || !in.len) {
          va++;
          continue;
        }
        va += in.len;
        if (in.flow != Flow::Call || in.len != 5 || !inVmp(in.target())) continue;
        // Yönlendirme özgün komutun 6 ya da 7 baytını kaplar; çağrının önünde ya da ardında paketin koyduğu bir çöp bayt
        // bulunabilir. Önce bir önceki tek baytlık komuttan başlanır: doğru başlangıçta yığın dengeli kalır.
        Site st;
        bool ok = false, odd = false;
        std::vector<u64> starts;
        if (in.va > base + s.rva && mem[o - 1] >= 0x50 && mem[o - 1] <= 0x57) starts.push_back(in.va - 1);  // push reg
        starts.push_back(in.va);
        for (u64 from : starts) {
          Emulator::Cpu c = saved;
          const u64 top = (stack + 0x1F000) & ~0xFull;
          c.reg[RSP] = top, c.ip = from;
          x64 ? (void)E.put<u64>(top, kSentinel) : (void)E.put<u32>(top, (u32)kSentinel);
          E.loadCpu(c);
          hit = back = 0, site = in.va;
          E.run(300'000);
          st = {(u32)(from - base)};
          const u64 sp = E.reg[RSP];
          if (hit && apiOf(hit, st.api)) {
            const u64 ret = x64 ? E.get<u64>(sp) : E.get<u32>(sp);
            if (sp == top && ret == kSentinel) st.kind = 1, st.len = (u8)std::max<u64>(6, in.va + 5 - from), ok = true;
            else if (sp == top - p && ret >= in.va + 5 && ret <= in.va + 7) st.kind = 0, st.len = (u8)(ret - from), ok = true;
          } else if (back && sp == top) {
            for (u8 i = 0; i < 16 && !ok; i++)
              if (i != RSP && apiOf(E.reg[i] & (x64 ? ~0ull : 0xFFFFFFFFull), st.api)) st.kind = 2, st.reg = i, st.len = (u8)(back - from), ok = true;
          }
          if (ok) break;
          const u64 ret = hit ? (x64 ? E.get<u64>(sp) : E.get<u32>(sp)) : 0;
          if (hit && (ret == kSentinel || (ret >= in.va + 5 && ret <= in.va + 7))) odd = true;  // API'ye vardı, yığın tutmadı
        }
        if (!ok && odd) r.unresolved++;
        if (ok) va = std::max(va, base + st.rva + st.len);
        if (ok) sites.push_back(st);
      }
    }
    E.onExternal = ext, E.onFresh = fresh, E.onBlock = block, E.onFault = fault, E.onSyscall = sys;
    E.loadCpu(saved);
  }

  // ---- yeni içe aktarma tablosu ----
  // Dökümdeki hücreler yerinde kalır: ardışık hücreler DLL'e göre bölünüp her biri bir tanımlayıcının IAT'si olur.
  std::vector<Desc> descs;
  for (auto it = slots.begin(); it != slots.end();) {
    Desc d{it->second.dll, it->first, {it->second}};
    auto n = std::next(it);
    for (; n != slots.end() && n->first == d.iat + d.refs.size() * p && n->second.dll == d.dll; ++n) d.refs.push_back(n->second);
    descs.push_back(std::move(d));
    it = n;
  }
  // Yönlendirmeler için yeni hücreler: her API'ye bir hücre, DLL'e göre gruplu
  std::map<std::string, std::vector<Ref>> extra;
  for (const Site& s : sites) {
    auto& v = extra[s.api.dll];
    if (std::find(v.begin(), v.end(), s.api) == v.end()) v.push_back(s.api);
  }

  const u32 secRva = size, d0 = 0;
  std::vector<u8> sec;
  auto room = [&](size_t n, size_t align) {
    sec.resize((sec.size() + align - 1) & ~(align - 1));
    const size_t at = sec.size();
    sec.resize(at + n);
    return (u32)at;
  };
  // Yerleşim: tanımlayıcılar, ILT'ler, yeni IAT'ler, dönüştürücüler, adlar
  const size_t descCount = descs.size() + extra.size();
  room((descCount + 1) * 20, 4);
  std::map<Ref, u32> cell;  // yeni hücrenin RVA'sı
  for (auto& [dll, refs] : extra) {
    Desc d{dll, 0, refs};
    d.iat = secRva + room((refs.size() + 1) * p, 8);
    for (size_t i = 0; i < refs.size(); i++) cell[refs[i]] = d.iat + (u32)(i * p);
    descs.push_back(std::move(d));
  }
  std::vector<u32> ilt(descs.size());
  for (size_t i = 0; i < descs.size(); i++) ilt[i] = secRva + room((descs[i].refs.size() + 1) * p, 8);
  std::map<Ref, u32> thunk;  // jmp [hücre]
  for (const Site& s : sites)
    if (s.kind == 0 && s.len < 6 && !thunk.count(s.api)) thunk[s.api] = secRva + room(8, 8);
  std::map<Ref, u64> hint;
  std::map<std::string, u32> dllName;
  for (auto& d : descs) {
    if (!dllName.count(d.dll)) {
      const u32 at = room(d.dll.size() + 1, 2);
      std::memcpy(&sec[at], d.dll.data(), d.dll.size());
      dllName[d.dll] = secRva + at;
    }
    for (const Ref& a : d.refs) {
      if (hint.count(a)) continue;
      if (a.name.starts_with("#") || a.name.empty()) {
        hint[a] = (x64 ? 0x8000000000000000ull : 0x80000000ull) | (a.ordinal & 0xFFFF);
        continue;
      }
      const u32 at = room(2 + a.name.size() + 1, 2);
      std::memcpy(&sec[at + 2], a.name.data(), a.name.size());
      hint[a] = secRva + at;
    }
  }
  sec.resize(up((u32)std::max<size_t>(sec.size(), 1), kPage));
  for (size_t i = 0; i < descs.size(); i++) {
    const Desc& d = descs[i];
    const size_t at = d0 + i * 20;
    put<u32>(sec, at, ilt[i]), put<u32>(sec, at + 12, dllName[d.dll]), put<u32>(sec, at + 16, d.iat);
    for (size_t j = 0; j < d.refs.size(); j++) {
      const u64 v = hint[d.refs[j]];
      const size_t lo = ilt[i] - secRva + j * p;
      x64 ? put<u64>(sec, lo, v) : put<u32>(sec, lo, (u32)v);
      const u32 c = d.iat + (u32)(j * p);  // dosyadaki IAT da adları gösterir; yükleyici üzerine yazar
      auto& buf = c >= secRva ? sec : mem;
      const size_t co = c >= secRva ? c - secRva : c;
      x64 ? put<u64>(buf, co, v) : put<u32>(buf, co, (u32)v);
    }
  }
  r.apis = hint.size();
  for (const auto& m : W.modules()) {
    if (!m || m->target || m->made) continue;
    for (const FakeWindows::Fn& f : m->fns)
      if (f.rva && f.rva < m->size) r.apiMap.push_back({m->base + f.rva, m->name, f.name});
  }
  std::sort(r.apiMap.begin(), r.apiMap.end(), [](const Image::Api& a, const Image::Api& b) { return a.va < b.va; });
  r.apiMap.erase(std::unique(r.apiMap.begin(), r.apiMap.end(), [](const Image::Api& a, const Image::Api& b) { return a.va == b.va; }), r.apiMap.end());

  // ---- çağrı yerlerinin yamanması ----
  const u64 newBase = base + secRva;
  for (auto& [a, t] : thunk) {  // FF 25: x64'te rip'e göre, x86'da mutlak
    const u32 o = t - secRva;
    sec[o] = 0xFF, sec[o + 1] = 0x25;
    put<u32>(sec, o + 2, x64 ? (u32)(cell[a] - (t + 6)) : (u32)(base + cell[a]));
  }
  (void)newBase;
  for (const Site& s : sites) {
    const u32 c = cell[s.api];
    std::vector<u8> b;
    if (s.kind == 2) {
      const u8 rg = s.reg & 7;
      if (x64) b = {(u8)(0x48 | (s.reg >= 8 ? 4 : 0)), 0x8B, (u8)(rg << 3 | 5)};
      else b = {0x8B, (u8)(rg << 3 | 5)};
    } else if (s.kind == 1 || s.len >= 6) {
      b = {0xFF, (u8)(s.kind == 1 ? 0x25 : 0x15)};
    } else {  // 5 bayt: call dönüştürücü
      const u32 t = thunk[s.api];
      b = {0xE8};
      const u32 rel = t - (s.rva + 5);
      b.insert(b.end(), (const u8*)&rel, (const u8*)&rel + 4);
    }
    if (b.size() == 2 || b.size() == 3) {
      const u32 disp = x64 ? (u32)(c - (s.rva + (u32)b.size() + 4)) : (u32)(base + c);
      b.insert(b.end(), (const u8*)&disp, (const u8*)&disp + 4);
    }
    if (b.size() > s.len) {
      r.unresolved++;
      continue;
    }
    std::memcpy(&mem[s.rva], b.data(), b.size());
    for (size_t i = b.size(); i < s.len; i++) mem[s.rva + i] = 0x90;
    r.stubs++;
  }

  // ---- başlıklar ----
  const u32 lfanew = get<u32>(img.file, 0x3C);
  const u32 opt = lfanew + 0x18;
  const u16 nsec = get<u16>(img.file, lfanew + 6), optSize = get<u16>(img.file, lfanew + 0x14);
  const u32 table = opt + optSize, headers = up(table + (nsec + 1u) * 40u, 0x200);
  if (lfanew + 0x18 > img.file.size() || headers > kPage || img.sections.front().rva < kPage) return r.why = "başlıkta yeni bölüme yer yok", r;
  std::vector<u8> file(size + sec.size());
  std::memcpy(file.data() + kPage, mem.data() + kPage, size - kPage);
  std::memcpy(file.data() + size, sec.data(), sec.size());
  std::memcpy(file.data(), img.file.data(), std::min<size_t>(img.file.size(), table + nsec * 40u));
  put<u16>(file, lfanew + 6, (u16)(nsec + 1));
  put<u32>(file, opt + 0x10, (u32)(oep - base));
  put<u32>(file, opt + 0x24, kPage);  // FileAlignment: dosya bellekle aynı düzende
  put<u32>(file, opt + 0x38, size + (u32)sec.size());
  put<u32>(file, opt + 0x3C, kPage);
  put<u32>(file, opt + 0x40, 0);
  const u32 dirs = opt + (x64 ? 0x70 : 0x60);
  auto dir = [&](int i, u32 rva, u32 n) { put<u32>(file, dirs + i * 8, rva), put<u32>(file, dirs + i * 8 + 4, n); };
  dir(1, secRva, (u32)((descCount + 1) * 20));
  dir(4, 0, 0);   // imza artık geçersiz
  dir(11, 0, 0);  // bağlı içe aktarmalar
  dir(12, 0, 0);  // IAT dağınık: tanımlayıcılar gösteriyor
  for (u16 i = 0; i < nsec; i++) {
    const u32 h = table + i * 40u;
    const u32 rva = get<u32>(file, h + 12);
    const u32 next = i + 1 < nsec ? get<u32>(file, h + 40 + 12) : size;
    put<u32>(file, h + 16, next > rva ? next - rva : 0), put<u32>(file, h + 20, rva);
    if (rva == (u32)(oep - base) || (oep - base >= rva && oep - base < next)) put<u32>(file, h + 36, get<u32>(file, h + 36) | 0x60000020);
  }
  const u32 h = table + nsec * 40u;
  std::memcpy(&file[h], ".nester", 7);
  put<u32>(file, h + 8, (u32)sec.size()), put<u32>(file, h + 12, secRva), put<u32>(file, h + 16, (u32)sec.size()), put<u32>(file, h + 20, size);
  put<u32>(file, h + 36, 0x60000060);  // kod, veri, okunur, çalışır (IAT'yi yükleyici korumayı açıp doldurur)
  r.file = std::move(file);

  // ---- görüntü dışındaki bellek: koruyucunun çalışırken kurduğu tablolar ----
  constexpr size_t kMostExtra = 256u << 20;
  size_t total = 0;
  for (const Emulator::Range& w : E.written()) {
    if (img.contains(w.va) || W.at(w.va)) continue;
    const u64 lo = w.va & ~(u64)(kPage - 1), hi = (w.va + w.size + kPage - 1) & ~(u64)(kPage - 1);
    if (!r.extra.empty() && lo <= r.extra.back().va + r.extra.back().bytes.size()) {
      Image::Extra& x = r.extra.back();
      const u64 end = x.va + x.bytes.size();
      if (hi > end) x.bytes.resize((size_t)(hi - x.va));
      total += hi > end ? (size_t)(hi - end) : 0;
    } else {
      r.extra.push_back({lo, std::vector<u8>((size_t)(hi - lo))});
      total += (size_t)(hi - lo);
    }
    if (total > kMostExtra) {
      r.notes.push_back("görüntü dışındaki bellek çok büyük, saklanmadı");
      r.extra.clear();
      break;
    }
  }
  for (Image::Extra& x : r.extra)
    for (size_t o = 0; o < x.bytes.size(); o += kPage) E.read(x.va + o, &x.bytes[o], std::min<size_t>(kPage, x.bytes.size() - o));

  r.notes.push_back(std::format("dökümde {} IAT hücresi, {} paket yönlendirmesi çözüldü, {} farklı API", r.slots, r.stubs, r.apis));
  if (r.unresolved) r.notes.push_back(std::format("{} yönlendirme çözülemedi", r.unresolved));
  if (!x64 && r.stubs) r.notes.push_back("x86: yamanan çağrılar mutlak adres kullanıyor, dosya yalnız tercih ettiği adreste doğru çalışır");
  return r;
}

}  // namespace nester
