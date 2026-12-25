#include "nester/patch.h"

#include "nester/asm.h"

namespace nester {
namespace {

template <class T>
T get(const std::vector<u8>& f, size_t at) {
  T v{};
  if (at + sizeof(T) <= f.size()) std::memcpy(&v, f.data() + at, sizeof(T));
  return v;
}
template <class T>
void put(std::vector<u8>& f, size_t at, T v) {
  if (at + sizeof(T) <= f.size()) std::memcpy(f.data() + at, &v, sizeof(T));
}

// PE sağlama toplamı: 16 bitlik sözcüklerin elde taşımalı toplamı + dosya boyu; toplamın kendi alanı sıfır sayılır
u32 peChecksum(const std::vector<u8>& f, size_t field) {
  u64 sum = 0;
  for (size_t i = 0; i < f.size(); i += 2) {
    if (i == field || i == field + 2) continue;
    sum += f[i] | (i + 1 < f.size() ? f[i + 1] << 8 : 0);
    sum = (sum & 0xFFFF) + (sum >> 16);
  }
  return (u32)((sum & 0xFFFF) + (sum >> 16) + f.size());
}

// Özgün dosyadaki baytlar; dosyada karşılığı olmayan yer varsa boş
bool originalBytes(const Image& I, u64 va, size_t n, std::vector<u8>& out) {
  out.resize(n);
  for (size_t i = 0; i < n; i++) {
    const auto o = I.fileOffset(va + i);
    if (!o) return false;
    out[i] = I.file[*o];
  }
  return true;
}

void sortAndClean(Patches& v) {
  std::erase_if(v, [](const Patch& p) { return p.before == p.after; });
  std::sort(v.begin(), v.end(), [](const Patch& a, const Patch& b) { return a.rva < b.rva; });
}

std::string bytesText(std::span<const u8> b) {
  std::string s;
  for (u8 x : b) s += std::format("{}{:02X}", s.empty() ? "" : " ", x);
  return s;
}

}  // namespace

const Patch* patchAt(const Patches& list, u32 rva) {
  for (auto& p : list)
    if (rva >= p.rva && rva < p.end()) return &p;
  return nullptr;
}

bool addPatch(const Image& I, Patches& list, u64 va, std::span<const u8> bytes, std::string& err) {
  if (bytes.empty()) return err = "Yazılacak bir şey yok", false;
  if (I.live) return err = "Bu görüntü dosyadan değil bellekten alındı; yama yazılamaz", false;
  if (!I.contains(va, bytes.size())) return err = "Bu adres dosyanın dışında", false;
  Patch n;
  n.rva = (u32)(va - I.base), n.after.assign(bytes.begin(), bytes.end());
  if (!originalBytes(I, va, bytes.size(), n.before)) return err = "Bu adresin dosyada karşılığı yok: yalnızca program çalışırken bellekte oluşur", false;
  // Aynı baytlara daha önce yazılmışsa birleşir
  Patches rest;
  u32 a = n.rva, b = n.end();
  std::vector<const Patch*> hit;
  for (auto& p : list)
    if (p.rva < b && n.rva < p.end()) hit.push_back(&p), a = std::min(a, p.rva), b = std::max(b, p.end());
    else rest.push_back(p);
  if (!hit.empty()) {
    Patch m;
    m.rva = a, m.before.resize(b - a), m.after.resize(b - a);
    auto lay = [&](const Patch& p) {
      std::copy(p.before.begin(), p.before.end(), m.before.begin() + (p.rva - a));
      std::copy(p.after.begin(), p.after.end(), m.after.begin() + (p.rva - a));
    };
    for (auto* p : hit) lay(*p);
    lay(n);
    // Baştan ve sondan özgün hâline dönen baytlar yamadan çıkar
    size_t x = 0, y = m.after.size();
    while (x < y && m.before[x] == m.after[x]) x++;
    while (y > x && m.before[y - 1] == m.after[y - 1]) y--;
    m.rva += (u32)x;
    m.before = {m.before.begin() + (ptrdiff_t)x, m.before.begin() + (ptrdiff_t)y};
    m.after = {m.after.begin() + (ptrdiff_t)x, m.after.begin() + (ptrdiff_t)y};
    n = std::move(m);
  }
  rest.push_back(std::move(n));
  sortAndClean(rest);
  list = std::move(rest);
  return true;
}

void revertPatch(const Image& I, Patches& list, u64 va, size_t n) {
  std::vector<u8> old;
  std::string err;
  if (!list.empty() && originalBytes(I, va, n, old)) addPatch(I, list, va, old, err);
}

std::vector<u8> patchedFile(const Image& I, const Patches& list, size_t* closed) {
  std::vector<u8> f = I.file;
  if (closed) *closed = 0;
  for (auto& p : list)
    for (size_t i = 0; i < p.after.size(); i++)
      if (const auto o = I.fileOffset(I.base + p.rva + i)) f[*o] = p.after[i];
  if (list.empty() || I.kind == Image::Raw) return f;
  if (I.kind != Image::Pe) {
    // Bağlayıcının sonradan değiştireceği yere yazıldıysa kaydı kapatılır, yoksa yeni komut bozulur (tür 0: yok say)
    for (auto& x : I.fixups)
      for (auto& p : list)
        if (p.rva < x.rva + 4 && x.rva < p.end()) {
          put<u16>(f, x.entry + 8, 0);
          if (closed) ++*closed;
          break;
        }
    return f;
  }
  const size_t nt = get<u32>(f, 0x3C), opt = nt + 24;
  // Yükleyici, adres kayıtlarının gösterdiği yerlere taban farkını ekler; oraya artık adres olmayan bir şey yazıldıysa
  // kaydı kapatmak gerekir, yoksa yeni komut bellekte bozulur.
  const size_t dir = opt + (I.x64 ? 112 : 96) + 5 * 8;
  const u32 rva = get<u32>(f, dir), size = get<u32>(f, dir + 4);
  const int w = I.ptrSize();
  auto cell = [&](u32 r) {
    u64 v = 0;
    for (int k = 0; k < w; k++) {
      const auto o = I.fileOffset(I.base + r + k);
      if (o) v |= (u64)f[*o] << (8 * k);
    }
    return v;
  };
  for (u32 at = 0; rva && size <= 0x4000000 && at + 8 <= size;) {
    const auto o = I.fileOffset(I.base + rva + at);
    if (!o) break;
    const u32 page = get<u32>(f, *o), len = get<u32>(f, *o + 4);
    if (len < 8 || len > size - at) break;
    if (std::any_of(list.begin(), list.end(), [&](const Patch& p) { return p.rva < page + 0x1008 && page < p.end(); }))
      for (u32 k = 8; k + 2 <= len; k += 2) {
        const u16 e = get<u16>(f, *o + k);
        if (!(e >> 12)) continue;
        const u32 r = page + (e & 0xFFF);
        if (std::none_of(list.begin(), list.end(), [&](const Patch& p) { return p.rva < r + (u32)w && r < p.end(); })) continue;
        u64 was = 0;
        for (int b = 0; b < w; b++)
          if (const auto q = I.fileOffset(I.base + r + b)) was |= (u64)I.file[*q] << (8 * b);
        const u64 now = cell(r);
        if (now == was || (now >= I.base && now < I.end())) continue;
        put<u16>(f, *o + k, 0);
        if (closed) ++*closed;
      }
    at += len;
  }
  if (I.checksum) {
    put<u32>(f, opt + 64, 0);
    put<u32>(f, opt + 64, peChecksum(f, opt + 64));
  }
  return f;
}

std::shared_ptr<Image> patchedImage(const Image& I, const Patches& list, std::string& err) {
  auto r = Image::parse(patchedFile(I, list), I.name, err, I.kind == Image::Raw ? &I.raw : nullptr);
  if (!r) return nullptr;
  r->path = I.path, r->md5 = I.md5, r->sha1 = I.sha1, r->sha256 = I.sha256, r->imphash = I.imphash;
  return r;
}

std::string patchesToText(const Image& I, const Patches& list) {
  std::string s = ">" + I.name + "\r\n";
  for (auto& p : list)
    for (size_t i = 0; i < p.after.size(); i++)
      if (p.before[i] != p.after[i]) s += std::format("{:016X}:{:02X}->{:02X}\r\n", p.rva + i, p.before[i], p.after[i]);
  return s;
}

bool patchesFromText(const Image& I, std::string_view t, Patches& list, std::string& err) {
  Patches r = list;
  size_t n = 0, line = 0;
  std::vector<std::pair<u64, u8>> run;
  auto flush = [&] {
    if (run.empty()) return true;
    std::vector<u8> b;
    for (auto& x : run) b.push_back(x.second);
    const u64 at = I.base + run[0].first;
    run.clear();
    return addPatch(I, r, at, b, err);
  };
  for (size_t i = 0; i < t.size();) {
    size_t j = t.find('\n', i);
    if (j == t.npos) j = t.size();
    std::string l(t.substr(i, j - i));
    i = j + 1, line++;
    while (!l.empty() && (l.back() == '\r' || l.back() == ' ')) l.pop_back();
    if (l.empty() || l[0] == '>' || l[0] == ';' || l[0] == '#') continue;
    unsigned long long a = 0;
    unsigned x = 0, y = 0;
    if (sscanf(l.c_str(), "%llx:%x->%x", &a, &x, &y) != 3 || x > 255 || y > 255) return err = std::format("{}. satır anlaşılamadı: {}", line, l), false;
    const auto o = I.fileOffset(I.base + a);
    if (!o) return err = std::format("{}. satırdaki adres bu dosyada yok: {:X}", line, a), false;
    if (I.file[*o] != x) return err = std::format("{}. satır bu dosyaya uymuyor: {:X} adresinde {:02X} bekleniyordu, {:02X} var", line, a, x, I.file[*o]), false;
    if (!run.empty() && run.back().first + 1 != a && !flush()) return false;
    run.push_back({a, (u8)y}), n++;
  }
  if (!flush()) return false;
  if (!n) return err = "Dosyada yama satırı yok", false;
  list = std::move(r);
  return true;
}

// ---------------------------------------------------------------- planlar

namespace {

// Yeni komutları eskilerin yerine oturtur: komut sınırına kadar nop, üstüne yazılanlar için uyarı
void fit(const Program& p, PatchPlan& r) {
  const Image& I = *p.img;
  const size_t n = r.used = r.bytes.size();
  if (!n) return;
  if (!I.fileOffset(r.va) || !I.fileOffset(r.va + n - 1)) return void(r.err = "Bu adresin dosyada karşılığı yok");
  if (I.sectionAt(r.va) != I.sectionAt(r.va + n - 1)) return void(r.err = "Yeni komut bölümün dışına taşıyor");
  if (!I.isCode(r.va)) return;
  const int f = p.functionContaining(r.va);
  u64 a = r.va;
  std::vector<std::string> lost;
  std::string hot;
  x86::Insn in;
  while (a < r.va + n) {
    if (a != r.va) {
      if (const int g = p.functionIndex(a); g >= 0) return void(r.err = std::format("Yer yetmiyor: {} bayt gerekiyor, sonrasında {} başlıyor", n, p.functionName(p.funcs[(size_t)g])));
      for (auto& x : p.xrefsTo(a))
        if (x.kind == XrefKind::Jump || x.kind == XrefKind::Call || x.kind == XrefKind::Pointer) { hot = std::format("{:X}", a); break; }
    }
    if (!p.decode(a, in)) { a++; continue; }
    if (a != r.va && in.mn != x86::I_nop && in.mn != x86::I_int3) lost.push_back(x86::format(in, p.formatOptions()));
    a = in.next();
  }
  if (f >= 0 && p.functionContaining(a - 1) != f && p.functionContaining(a - 1) >= 0) return void(r.err = "Yeni komut başka bir fonksiyona taşıyor");
  if (!I.contains(r.va, a - r.va) || !I.fileOffset(a - 1)) return void(r.err = "Yeni komut bölümün dışına taşıyor");
  if (const size_t fill = (size_t)(a - r.va) - n) {
    const auto k = x86::nops(fill);
    r.bytes.insert(r.bytes.end(), k.begin(), k.end());
    if (r.used) r.notes.push_back(std::format("Artan {} bayt boş komutla (nop) doldurulacak", fill));
  }
  if (!lost.empty()) {
    std::string t;
    for (size_t k = 0; k < lost.size() && k < 4; k++) t += (k ? "; " : "") + lost[k];
    if (lost.size() > 4) t += std::format(" ve {} komut daha", lost.size() - 4);
    r.notes.push_back("Şunların da üstüne yazılacak: " + t);
  }
  if (!hot.empty()) r.notes.push_back(std::format("Dikkat: {} adresine başka yerden atlanıyor, oraya gelen yol bozulur", hot));
}

bool resolvable(const Program& p, const std::string& name, u64 va, bool cell) {
  if (name.empty() || std::isdigit((u8)name[0])) return false;
  for (size_t i = 0; i < name.size(); i++) {
    const char c = name[i];
    if (std::isalnum((u8)c) || c == '_' || c == '?' || c == '@' || c == '$' || c == '.' || (u8)c >= 0x80) continue;
    if (c == ':' && i + 1 < name.size() && name[i + 1] == ':') { i++; continue; }
    return false;
  }
  u64 back = 0;
  return p.find(name, back, cell) && back == va;
}

x86::AsmOptions options(const Program& p) {
  x86::AsmOptions o;
  o.symbol = [&p](const std::string& s, bool cell, u64& v) { return p.find(s, v, cell); };
  return o;
}

}  // namespace

PatchPlan planCode(const Program& p, u64 va, std::string_view text) {
  PatchPlan r;
  r.va = va;
  const Image& I = *p.img;
  if (!x86::assemble(text, va, I.x64, r.bytes, r.err, options(p))) return r.bytes.clear(), r;
  if (r.bytes.empty()) return r.err = "Komut yazılmamış", r;
  // Nesne dosyasında parçaların son yerini bağlayıcı belirler: yeni komut ancak kendi parçasının içini gösterebilir
  if (I.kind == Image::Object || I.kind == Image::Library) {
    x86::Insn in;
    const Image::Piece* own = I.pieceAt(va);
    for (size_t k = 0; k < r.bytes.size() && x86::decode(r.bytes.data() + k, r.bytes.size() - k, va + k, I.x64, in); k += in.len) {
      u64 to = in.flow != x86::Flow::Next ? in.target() : 0;
      for (int o = 0; o < in.nops && !to; o++)
        if (const auto& q = in.op[o]; (q.absMem() || (q.isImm() && q.size == I.ptrSize())) && I.sectionAt((u64)q.imm)) to = (u64)q.imm;
      if (to && I.sectionAt(to) && I.pieceAt(to) != own) return r.bytes.clear(), r.err = std::format("Nesne dosyasında yeni komut yalnız aynı parçanın içini gösterebilir; {} başka bir parçada", p.label(to)), r;
    }
  }
  // Sabit adres taşıyan komut, yükleyicinin düzelteceği bir yere denk gelmiyorsa ASLR açıkken yanlış yere gider
  if (!I.relocs.empty() && (I.dllChars & 0x40)) {
    x86::Insn in;
    for (size_t k = 0; k < r.bytes.size() && x86::decode(r.bytes.data() + k, r.bytes.size() - k, va + k, I.x64, in); k += in.len)
      for (int o = 0; o < in.nops; o++) {
        const auto& q = in.op[o];
        const bool fixed = (q.isMem() && !q.ripRel && I.contains((u64)(u32)q.disp) && !I.x64) || (q.isImm() && q.size == I.ptrSize() && I.contains((u64)q.imm) && I.sectionAt((u64)q.imm));
        if (!fixed) continue;
        bool covered = false;
        for (u32 c = 0; c < in.len; c++) covered |= I.isRelocated(va + k + c);
        if (!covered) r.notes.push_back("Dikkat: komut sabit bir adres içeriyor; program başka bir tabana yüklenirse bu adres yanlış olur");
        o = in.nops;
      }
  }
  fit(p, r);
  return r;
}

PatchPlan planNop(const Program& p, u64 a, u64 b) {
  PatchPlan r;
  r.va = a;
  if (b <= a || b - a > 0x100000) return r.err = "Geçersiz aralık", r;
  // Komut sınırına yuvarla
  x86::Insn in;
  u64 e = a;
  while (e < b) e = p.decode(e, in) ? in.next() : e + 1;
  if (!p.img->fileOffset(a) || !p.img->fileOffset(e - 1)) return r.err = "Bu adresin dosyada karşılığı yok", r;
  // Her komut kendi yerinde boş kalsın: içlerine atlayan yollar bozulmaz
  for (u64 at = a; at < e;) {
    const size_t n = p.decode(at, in) ? in.len : 1;
    const auto k = x86::nops(n);
    r.bytes.insert(r.bytes.end(), k.begin(), k.end());
    at += n;
  }
  r.used = r.bytes.size();
  return r;
}

PatchPlan planInvert(const Program& p, u64 va) {
  PatchPlan r;
  r.va = va;
  x86::Insn in, out;
  if (!p.decode(va, in) || (in.mn != x86::I_jcc && in.mn != x86::I_setcc && in.mn != x86::I_cmovcc)) return r.err = "Bu komutun ters çevrilecek bir koşulu yok", r;
  const u8* b = p.img->at(va, in.len);
  if (!b || !p.img->fileOffset(va)) return r.err = "Bu adresin dosyada karşılığı yok", r;
  // Koşul, opcode'un son bitidir: hangi bayt olduğunu çözücü söyler
  for (int k = 0; k < in.len; k++) {
    std::vector<u8> t(b, b + in.len);
    t[(size_t)k] ^= 1;
    if (!x86::decode(t.data(), t.size(), va, p.img->x64, out) || out.len != in.len || out.mn != in.mn || out.cc != (in.cc ^ 1) || out.nops != in.nops) continue;
    out.cc = in.cc;
    if (x86::format(out) != x86::format(in)) continue;
    r.bytes = std::move(t), r.used = r.bytes.size();
    return r;
  }
  return r.err = "Koşul ters çevrilemedi", r;
}

PatchPlan planBranch(const Program& p, u64 va, bool taken) {
  PatchPlan r;
  r.va = va;
  x86::Insn in;
  if (!p.decode(va, in) || in.flow != x86::Flow::CondJump) return r.err = "Bu komut koşullu bir atlama değil", r;
  if (taken) return planCode(p, va, std::format("jmp 0x{:X}", in.target()));
  return planNop(p, va, in.next());
}

PatchPlan planReturn(const Program& p, const Function& f, std::optional<u32> value) {
  // Çağıranın yığınını temizleyen (stdcall) fonksiyon, dönerken yine aynı kadar bırakmalı
  u32 pops = 0;
  x86::Insn in;
  for (auto& b : f.blocks)
    for (u64 a = b.start; a < b.end && p.decode(a, in); a = in.next())
      if (in.mn == x86::I_ret && in.nops) pops = (u32)in.op[0].imm;
  const std::string ret = pops ? std::format("ret 0x{:X}", pops) : "ret";
  std::string t = !value ? ret : !*value ? "xor eax, eax; " + ret : std::format("mov eax, 0x{:X}; ", *value) + ret;
  // Kısa fonksiyonlarda daha az yer tutan yazım
  if (value && *value && *value < 0x80 && f.end() - f.va < 8) t = std::format("push {}; pop {}; ", *value, p.img->x64 ? "rax" : "eax") + ret;
  return planCode(p, f.va, t);
}

PatchPlan planText(const Program& p, u64 va, const std::string& what) {
  x86::Insn in;
  if (what == ":nop") return planNop(p, va, p.decode(va, in) ? in.next() : va + 1);
  if (what == ":ters") return planInvert(p, va);
  if (what == ":atla" || what == ":atlama") return planBranch(p, va, what == ":atla");
  if (what.starts_with(":don")) {
    const int f = p.functionContaining(va);
    if (f < 0) return {.err = "orada fonksiyon yok"};
    return planReturn(p, p.funcs[(size_t)f], what.size() > 5 ? std::optional<u32>((u32)strtoul(what.c_str() + 5, nullptr, 0)) : std::nullopt);
  }
  // Yalnız ikişer haneli onaltılık sayılar: baytların kendisi
  std::string db;
  for (size_t i = 0; i < what.size();) {
    if (what[i] == ' ') { i++; continue; }
    size_t j = i;
    while (j < what.size() && isxdigit((u8)what[j])) j++;
    if (j - i != 2 || (j < what.size() && what[j] != ' ')) { db.clear(); break; }
    db += (db.empty() ? "db 0x" : ", 0x") + what.substr(i, 2), i = j;
  }
  return planCode(p, va, db.empty() ? what : db);
}

std::string editableText(const Program& p, u64 va) {
  x86::Insn in;
  if (!p.decode(va, in)) {
    const u8* b = p.img->at(va);
    return b ? std::format("db 0x{:02X}", *b) : "";
  }
  x86::FormatOptions o;
  const bool cell = std::any_of(in.op, in.op + in.nops, [](const x86::Operand& q) { return q.isMem(); });
  o.symbol = [&](u64 a) {
    const std::string s = p.label(a);
    return resolvable(p, s, a, cell) ? s : std::string();
  };
  const std::string s = x86::format(in, o);
  std::vector<u8> b;
  std::string err;
  x86::Insn back;
  if (x86::assemble(s, va, p.img->x64, b, err, options(p)) && x86::decode(b.data(), b.size(), va, p.img->x64, back) && x86::format(back) == x86::format(in)) return s;
  return x86::format(in);
}

}  // namespace nester
