#include "nester/x86.h"
#include "x86_tables.h"

namespace nester::x86 {
namespace {

// ---------------------------------------------------------------- komut adları

struct Names {
  std::vector<std::string> list;
  std::unordered_map<std::string, u16> map;

  Names() {
    list.emplace_back("(bad)");
#define X(n) add(#n);
    NESTER_MNEMONICS(X)
#undef X
  }
  u16 add(const std::string& s) {
    auto [it, fresh] = map.try_emplace(s, (u16)list.size());
    if (fresh) list.push_back(s);
    return it->second;
  }
};

// ---------------------------------------------------------------- tablo ayrıştırma

enum Kind : u8 {
  kNone, kE, kG, kR, kZ, kB, kV, kW, kU, kH, kL, kP, kN, kM, kT, kI, kIs, kJ, kA, kO,
  kKg, kKr, kKv, kSeg, kCr, kDr, kX, kY, kGprFix, kSegFix, kXmm0, kOne, kSt0, kSti
};

enum : u8 { fD64 = 1, fF64 = 2, fI64 = 4 };

struct Spec {
  u16 mn = 0;
  u8 n = 0;
  u8 kind[4]{};
  char size[4]{};
  u8 fix[4]{};  // sabit yazmaç numarası
  u8 flags = 0;
  u8 vexOps = 0;      // 2/3: SSE tanımının VEX biçimi de var
  bool vName = false;  // adı "v" önekiyle yazılacak
  bool group = false;  // işlenenler çağıran tablodan, ad gruptan gelir
  i8 grp = -1;
  bool valid() const { return mn != 0 || grp >= 0; }
};
using Alt = std::array<Spec, 4>;  // öneksiz, 66, F3, F2

struct KeySpec {
  Spec s;
  i8 reg = -1, w = -1, l = -1, regForm = -1;
};

struct Tables {
  Names names;
  std::vector<u8> attr;  // bit0: ilk işlenen yalnız yazılır, bit1: yalnız okunur
  std::array<Alt, 256> one, two, m38, m3a;
  std::vector<std::array<Alt, 8>> groups;
  std::array<std::array<Spec, 8>, 8> x87mem, x87reg;
  std::unordered_map<u16, Spec> x87fix;
  std::array<std::array<std::array<std::vector<KeySpec>, 256>, 4>, 4> vex, evex;  // [harita][önek][opcode]

  Tables() {
    attr.resize(4096);
    for (auto& g : tbl::kGroups) {
      std::array<Alt, 8> a;
      for (int i = 0; i < 8; i++) a[i] = parseAlt(g.s[i]);
      groups.push_back(a);
    }
    for (int i = 0; i < 256; i++) {
      one[i] = parseAlt(tbl::kOneByte[i]);
      two[i] = parseAlt(tbl::kTwoByte[i]);
    }
    parseMap(tbl::k0F38, m38);
    parseMap(tbl::k0F3A, m3a);
    for (int o = 0; o < 8; o++)
      for (int r = 0; r < 8; r++) {
        x87mem[o][r] = parseSpec(tbl::kX87Mem[o][r]);
        x87reg[o][r] = parseSpec(tbl::kX87Reg[o][r]);
      }
    for (auto& f : tbl::kX87Fixed) x87fix[f.op] = parseSpec(f.s);
    parseKeyed(tbl::kVex, vex);
    parseKeyed(tbl::kEvex, evex);
    addFma();
    mark(tbl::kWriteFirst, 1);
    mark(tbl::kReadFirst, 2);
    std::unordered_set<std::string> rw;
    split(tbl::kVexReadWrite, ' ', [&](std::string_view t) { rw.emplace(t); });
    for (size_t i = I_KnownCount; i < names.list.size(); i++) {
      const std::string& n = names.list[i];
      if (n[0] == 'v' && !rw.count(n) && !(attr[i] & 2) && n.rfind("vf", 0) != 0) attr[i] |= 1;
      if (n[0] == 'k') attr[i] |= (n.rfind("kortest", 0) == 0 || n.rfind("ktest", 0) == 0) ? 2 : 1;
    }
  }

  template <class F>
  static void split(std::string_view s, char sep, F f) {
    size_t i = 0;
    while (i <= s.size()) {
      size_t j = s.find(sep, i);
      if (j == s.npos) j = s.size();
      if (j > i) f(s.substr(i, j - i));
      i = j + 1;
    }
  }

  void mark(const char* s, u8 bit) {
    split(s, ' ', [&](std::string_view t) { attr[names.add(std::string(t))] |= bit; });
  }

  static int groupIndex(std::string_view n) {
    for (int i = 0; i < (int)std::size(tbl::kGroups); i++)
      if (n == tbl::kGroups[i].name) return i;
    if (n == "7") return 100;
    if (n == "9") return 101;
    if (n == "15") return 102;
    return -1;
  }

  void parseOperand(std::string_view t, Spec& s) {
    u8 k = kNone, fix = 0;
    char z = t.size() > 1 ? t[1] : '0';
    static const std::unordered_map<std::string_view, std::pair<u8, char>> gpr = {
        {"AL", {RAX, 'b'}}, {"CL", {RCX, 'b'}}, {"DX", {RDX, 'w'}}, {"AX", {RAX, 'v'}}, {"AZ", {RAX, 'z'}}, {"AW", {RAX, 'w'}}};
    static const std::unordered_map<std::string_view, u8> segs = {{"ES", SegES}, {"CS", SegCS}, {"SS", SegSS},
                                                                  {"DS", SegDS}, {"FS", SegFS}, {"GS", SegGS}};
    if (auto g = gpr.find(t); g != gpr.end()) {
      k = kGprFix, fix = g->second.first, z = g->second.second;
    } else if (auto sg = segs.find(t); sg != segs.end()) {
      k = kSegFix, fix = sg->second, z = 'v';
    } else if (t == "X0") {
      k = kXmm0, z = 'o';
    } else if (t == "I1") {
      k = kOne, z = 'b';
    } else if (t == "T0") {
      k = kSt0, z = 't';
    } else if (t == "Ti") {
      k = kSti, z = 't';
    } else {
      switch (t[0]) {
        case 'E': k = kE; break;
        case 'G': k = kG; break;
        case 'R': k = kR; break;
        case 'Z': k = kZ; break;
        case 'B': k = kB; break;
        case 'V': k = kV; break;
        case 'W': k = kW; break;
        case 'U': k = kU; break;
        case 'H': k = kH; break;
        case 'L': k = kL; break;
        case 'P': k = kP; break;
        case 'N': k = kN; break;
        case 'M': k = kM; break;
        case 'T': k = kT; break;
        case 'I':
          k = z == 's' ? kIs : kI;
          break;
        case 'J': k = kJ; break;
        case 'A': k = kA; break;
        case 'O': k = kO; break;
        case 'S': k = kSeg; break;
        case 'C': k = kCr; break;
        case 'D': k = kDr; break;
        case 'X': k = kX; break;
        case 'Y': k = kY; break;
        case 'K':
          k = z == 'g' ? kKg : z == 'r' ? kKr : kKv;
          z = t.size() > 2 ? t[2] : 'q';
          break;
      }
    }
    s.kind[s.n] = k;
    s.size[s.n] = z;
    s.fix[s.n] = fix;
    s.n++;
  }

  Spec parseSpec(std::string_view t) {
    Spec s;
    if (t.empty()) return s;
    if (size_t v = t.find('~'); v != t.npos) {
      s.vexOps = (u8)(t[v + 1] - '0');
      t = t.substr(0, v);
    }
    while (true) {
      size_t x = t.find('!');
      if (x == t.npos) break;
      char f = t[x + 1];
      s.flags |= f == 'd' ? fD64 : f == 'f' ? fF64 : fI64;
      t = std::string_view(t.data(), x);
    }
    size_t sp = t.find(' ');
    std::string_view name = t.substr(0, sp);
    if (name[0] == '#') {
      s.grp = (i8)groupIndex(name.substr(1));
      s.group = sp != t.npos;
    } else {
      s.mn = names.add(std::string(name));
    }
    if (sp != t.npos) split(t.substr(sp + 1), ',', [&](std::string_view o) { parseOperand(o, s); });
    return s;
  }

  Alt parseAlt(std::string_view t) {
    Alt a;
    if (t.find('|') == t.npos) {
      a.fill(parseSpec(t));
      return a;
    }
    size_t i = 0;
    for (int k = 0; k < 4 && i <= t.size(); k++) {
      size_t j = t.find('|', i);
      if (j == t.npos) j = t.size();
      a[k] = parseSpec(t.substr(i, j - i));
      i = j + 1;
    }
    return a;
  }

  static int hex(std::string_view s) { return (int)std::stoul(std::string(s), nullptr, 16); }

  void parseMap(const char* text, std::array<Alt, 256>& out) {
    split(text, '\n', [&](std::string_view ln) { out[hex(ln.substr(0, 2))] = parseAlt(ln.substr(3)); });
  }

  // VEX listesindeki "vmovss" gibi adlar, SSE karşılığı biliniyorsa ona bağlanır (I_movss + vex).
  Spec parseVexSpec(const std::string& t) {
    Spec s;
    std::string name = t.substr(0, t.find(' '));
    if (name[0] == 'v' && !names.map.count(name)) {
      auto it = names.map.find(name.substr(1));
      if (it != names.map.end() && it->second < I_KnownCount) {
        s = parseSpec(t.substr(1));
        s.vName = true;
        return s;
      }
    }
    return parseSpec(t);
  }

  template <class T>
  void parseKeyed(const char* text, T& out) {
    split(text, '\n', [&](std::string_view ln) {
      size_t sp = ln.find(' ');
      std::string_view key = ln.substr(0, sp);
      std::string def(ln.substr(sp + 1));
      KeySpec k;
      int map = key[0] - '0';
      std::string_view pp = key.substr(2, 2);
      int p = pp == "NP" ? 0 : pp == "66" ? 1 : pp == "F3" ? 2 : 3;
      int op = hex(key.substr(5, 2));
      size_t i = 7;
      if (i < key.size() && key[i] == '/') k.reg = (i8)(key[i + 1] - '0'), i += 2;
      split(key.substr(std::min(i, key.size())), '.', [&](std::string_view f) {
        if (f == "W0") k.w = 0;
        else if (f == "W1") k.w = 1;
        else if (f == "L0") k.l = 0;
        else if (f == "L1") k.l = 1;
        else if (f == "R") k.regForm = 1;
        else if (f == "M") k.regForm = 0;
      });
      auto& slot = out[map][p][op];
      size_t b = def.find('{');
      if (b == def.npos) {
        k.s = parseVexSpec(def);
        slot.push_back(k);
      } else {
        size_t m = def.find('|', b), c = def.find('}', b);
        for (int w = 0; w < 2; w++) {
          std::string alt = w ? def.substr(m + 1, c - m - 1) : def.substr(b + 1, m - b - 1);
          k.w = (i8)w;
          k.s = parseVexSpec(def.substr(0, b) + alt + def.substr(c + 1));
          slot.push_back(k);
        }
      }
    });
  }

  void addFma() {
    static const char* const ops[16] = {nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, "fmaddsub", "fmsubadd",
                                        "fmadd", "fmadd", "fmsub", "fmsub", "fnmadd", "fnmadd", "fnmsub", "fnmsub"};
    static const char* const order[3] = {"132", "213", "231"};
    for (int h = 0; h < 3; h++)
      for (int lo = 6; lo < 16; lo++)
        for (int w = 0; w < 2; w++) {
          bool scalar = lo >= 8 && (lo & 1);
          std::string t = std::string("v") + ops[lo] + order[h] + (scalar ? (w ? "sd" : "ss") : (w ? "pd" : "ps"));
          t += scalar ? (w ? " Vo,Ho,Wq" : " Vo,Ho,Wd") : " Vx,Hx,Wx";
          KeySpec k;
          k.w = (i8)w;
          k.s = parseSpec(t);
          vex[2][1][0x90 + h * 0x10 + lo].push_back(k);
        }
  }
};

const Tables& T() {
  static const Tables t;
  return t;
}

// ---------------------------------------------------------------- çözücü

struct Decoder {
  const u8 *s, *p, *e;
  bool x64;
  Insn& in;
  bool fail = false;

  bool rex = false, W = false, p66 = false, p67 = false, lock = false;
  u8 rR = 0, rX = 0, rB = 0;  // 0 veya 8 (EVEX'te 16 da eklenir)
  u8 rep = 0, seg = SegNone;
  bool isVex = false, isEvex = false, bbit = false;
  int VL = 16;
  u8 vvvv = 0, vHi = 0;

  bool haveModrm = false, disp8 = false;
  u8 mod = 0, reg = 0, rm = 0, modrm = 0;
  Operand mem;
  i64 rel = 0;
  bool hasRel = false;

  Decoder(const u8* b, size_t n, bool is64, Insn& out) : s(b), p(b), e(b + std::min<size_t>(n, 15)), x64(is64), in(out) {}

  u8 g8() {
    if (p >= e) {
      fail = true;
      return 0;
    }
    return *p++;
  }
  template <class U>
  U g() {
    if ((size_t)(e - p) < sizeof(U)) {
      fail = true;
      p = e;
      return 0;
    }
    U v;
    std::memcpy(&v, p, sizeof(U));
    p += sizeof(U);
    return v;
  }
  u8 peek() const { return p < e ? *p : 0; }

  void fetchModrm() {
    if (haveModrm) return;
    haveModrm = true;
    modrm = g8();
    mod = modrm >> 6;
    reg = (modrm >> 3) & 7;
    rm = modrm & 7;
  }

  bool memParsed = false;
  // vsib != 0 ise indeks bir vektör yazmacıdır (boyutu vsib bayt).
  void parseMem(int vsib) {
    if (memParsed) return;
    memParsed = true;
    mem = Operand{};
    mem.type = OT::Mem;
    mem.seg = seg;
    if (in.adsz == 2) {
      static const u8 base16[8] = {RBX, RBX, RBP, RBP, RSI, RDI, RBP, RBX};
      static const u8 index16[8] = {RSI, RDI, RSI, RDI, 0xFF, 0xFF, 0xFF, 0xFF};
      if (mod == 0 && rm == 6) {
        mem.disp = g<u16>();
      } else {
        mem.base = {RC::Gpr, base16[rm]};
        if (index16[rm] != 0xFF) mem.index = {RC::Gpr, index16[rm]};
        if (mod == 1) mem.disp = (i8)g8();
        if (mod == 2) mem.disp = (i16)g<u16>();
      }
      return;
    }
    if (rm == 4) {
      u8 sib = g8();
      int idx = ((sib >> 3) & 7) | (rX & 8), base = (sib & 7) | (rB & 8);
      mem.scale = (u8)(1 << (sib >> 6));
      if (vsib) {
        mem.index = {vsib <= 16 ? RC::Xmm : vsib == 32 ? RC::Ymm : RC::Zmm, (u8)(idx | vHi)};
      } else if (idx != 4) {
        mem.index = {RC::Gpr, (u8)idx};
      }
      if ((sib & 7) == 5 && mod == 0) {
        mem.disp = g<i32>();
      } else {
        mem.base = {RC::Gpr, (u8)base};
      }
      if (!mem.index) mem.scale = 1;
    } else if (rm == 5 && mod == 0) {
      mem.disp = g<i32>();
      if (x64) mem.ripRel = true, mem.base = {RC::Rip, 0};
    } else {
      mem.base = {RC::Gpr, (u8)(rm | (rB & 8))};
    }
    if (mod == 1) mem.disp = (i8)g8(), disp8 = true;
    if (mod == 2) mem.disp = g<i32>();
  }

  int sizeOf(char c, bool isMem) const {
    switch (c) {
      case 'b': return 1;
      case 'w': return 2;
      case 'd': return 4;
      case 'q': return 8;
      case 'o': return 16;
      case 'x': return VL;
      case 'h': return VL / 2;
      case 'f': return VL / 4;
      case 'e': return VL / 8;
      case 'v': return in.opsz;
      case 'z': return std::min<int>(in.opsz, 4);
      case 'y': return W && x64 ? 8 : 4;
      case 'n': return x64 ? 8 : 4;
      case 't': return 10;
      case 'p': return in.opsz + 2;
      case 'i': return isMem ? 2 : 4;
      case 'j': return isMem ? 1 : 4;
      case 'm': return isMem ? 2 : in.opsz;
      case '2': return 32;
      default: return 0;
    }
  }

  void gpr(Operand& o, int idx, int size) {
    o.type = OT::Reg;
    o.size = (u16)size;
    if (size == 1 && !rex && !isVex && !isEvex && idx >= 4 && idx < 8) o.reg = {RC::GprHi, (u8)(idx - 4)};
    else o.reg = {RC::Gpr, (u8)idx};
  }
  void xmm(Operand& o, int idx, int size) {
    o.type = OT::Reg;
    o.size = (u16)size;
    o.reg = {size <= 16 ? RC::Xmm : size == 32 ? RC::Ymm : RC::Zmm, (u8)idx};
  }
  void memOp(Operand& o, int size) {
    if (!memParsed) parseMem(0);
    o = mem;
    o.size = (u16)size;
  }

  bool operand(const Spec& sp, int i, Operand& o) {
    char z = sp.size[i];
    switch (sp.kind[i]) {
      case kE:
        if (mod == 3) gpr(o, rm | (rB & 8), sizeOf(z, false));
        else memOp(o, sizeOf(z, true));
        break;
      case kR:
        gpr(o, rm | (rB & 8), sizeOf(z, false));
        break;
      case kG: gpr(o, reg | (rR & 8), sizeOf(z, false)); break;
      case kZ: gpr(o, (s[opPos] & 7) | (rB & 8), sizeOf(z, false)); break;
      case kB: gpr(o, vvvv & (x64 ? 15 : 7), sizeOf(z, false)); break;
      case kV: xmm(o, reg | rR, sizeOf(z, false)); break;
      case kW:
      case kU:
        if (mod == 3) xmm(o, rm | (rB & 8) | (isEvex ? (rX & 8) << 1 : 0), sizeOf(z, false));
        else if (sp.kind[i] == kU) return false;
        else memOp(o, sizeOf(z, true));
        break;
      case kH: xmm(o, vvvv | vHi, sizeOf(z, false)); break;
      case kL: xmm(o, (g8() >> 4) & (x64 ? 15 : 7), sizeOf(z, false)); break;
      case kP:
        o.type = OT::Reg, o.size = 8, o.reg = {RC::Mmx, reg};
        break;
      case kN:
        if (mod == 3) o.type = OT::Reg, o.size = 8, o.reg = {RC::Mmx, rm};
        else memOp(o, sizeOf(z, true));
        break;
      case kM:
        if (mod == 3) return false;
        memOp(o, sizeOf(z, true));
        break;
      case kT:
        if (mod == 3 || rm != 4) return false;
        memOp(o, W ? 8 : 4);
        break;
      case kI: {
        int n = sizeOf(z, false);
        o.type = OT::Imm;
        o.size = (u16)n;
        if (n == 1) o.imm = g8();
        else if (z == 'w') o.imm = g<u16>();
        else if (n == 2) o.imm = g<i16>();
        else if (z == 'z' || n == 4) o.imm = g<i32>(), o.size = (u16)(z == 'z' ? in.opsz : n);
        else o.imm = g<i64>();
        break;
      }
      case kIs:
        o.type = OT::Imm;
        o.size = in.opsz;
        o.imm = (i8)g8();
        break;
      case kOne: o.type = OT::Imm, o.size = 1, o.imm = 1; break;
      case kJ:
        o.type = OT::Rel;
        o.size = x64 ? 8 : 4;
        hasRel = true;
        if (z == 'b') rel = (i8)g8();
        else if (!x64 && p66) rel = g<i16>();
        else rel = g<i32>();
        break;
      case kA:
        o.type = OT::Far;
        if (in.opsz == 2) o.imm = g<u16>();
        else o.imm = g<u32>();
        o.disp = g<u16>();
        o.size = in.opsz;
        break;
      case kO:
        o.type = OT::Mem;
        o.seg = seg;
        o.size = (u16)sizeOf(z, true);
        o.disp = in.adsz == 8 ? g<i64>() : in.adsz == 4 ? (i64)g<u32>() : (i64)g<u16>();
        break;
      case kKg: o.type = OT::Reg, o.size = 8, o.reg = {RC::K, reg}; break;
      case kKr:
        if (mod == 3) o.type = OT::Reg, o.size = 8, o.reg = {RC::K, rm};
        else memOp(o, sizeOf(z, true));
        break;
      case kKv: o.type = OT::Reg, o.size = 8, o.reg = {RC::K, (u8)(vvvv & 7)}; break;
      case kSeg:
        if (reg > 5) return false;
        o.type = OT::Reg, o.size = 2, o.reg = {RC::Seg, reg};
        break;
      case kCr: o.type = OT::Reg, o.size = (u16)sizeOf('n', false), o.reg = {RC::Cr, (u8)(reg | (rR & 8))}; break;
      case kDr: o.type = OT::Reg, o.size = (u16)sizeOf('n', false), o.reg = {RC::Dr, (u8)(reg | (rR & 8))}; break;
      case kX:
      case kY:
        o.type = OT::Mem;
        o.size = (u16)sizeOf(z, true);
        o.base = {RC::Gpr, sp.kind[i] == kX ? RSI : RDI};
        o.seg = sp.kind[i] == kX ? seg : (u8)SegNone;
        break;
      case kGprFix: gpr(o, sp.fix[i], sizeOf(z, false)), o.reg.cls = RC::Gpr; break;
      case kSegFix: o.type = OT::Reg, o.size = in.opsz, o.reg = {RC::Seg, sp.fix[i]}; break;
      case kXmm0: xmm(o, 0, 16); break;
      case kSt0: o.type = OT::Reg, o.size = 10, o.reg = {RC::X87, 0}; break;
      case kSti: o.type = OT::Reg, o.size = 10, o.reg = {RC::X87, rm}; break;
      default: return false;
    }
    return !fail;
  }

  static bool usesModrm(u8 k) {
    switch (k) {
      case kE: case kG: case kR: case kV: case kW: case kU: case kP: case kN: case kM: case kT:
      case kKg: case kKr: case kSeg: case kCr: case kDr:
        return true;
      default: return false;
    }
  }

  int opPos = 0;

  bool apply(const Spec& sp) {
    if (!sp.mn) return false;
    if (x64 && (sp.flags & fI64)) return false;
    in.mn = (Mn)sp.mn;
    in.vex = sp.vName;
    if (x64) {
      if (sp.flags & fF64) in.opsz = 8;
      else if ((sp.flags & fD64) && in.opsz == 4) in.opsz = 8;
    }
    int vsib = 0;
    for (int i = 0; i < sp.n; i++) {
      if (usesModrm(sp.kind[i])) fetchModrm();
      if (sp.kind[i] == kT) vsib = sizeOf(sp.size[i], true);
    }
    bool crdr = sp.n == 2 && (sp.kind[0] == kCr || sp.kind[0] == kDr || sp.kind[1] == kCr || sp.kind[1] == kDr);
    if (haveModrm && mod != 3 && !crdr) parseMem(vsib);
    for (int i = 0; i < sp.n; i++)
      if (!operand(sp, i, in.op[i])) return false;
    in.nops = sp.n;
    return true;
  }

  // SSE tanımını VEX/EVEX biçimine çevirir: "addps V,W" -> "vaddps V,H,W"
  static Spec toVex(const Spec& sp) {
    Spec r = sp;
    r.vName = true;
    if (sp.vexOps == 3) {
      r.n = 0;
      auto put = [&](u8 k, char z, u8 f) { r.kind[r.n] = k, r.size[r.n] = z, r.fix[r.n] = f, r.n++; };
      char z = sp.size[0];
      put(sp.kind[0], z, 0);
      put(kH, z == 'd' || z == 'q' ? 'o' : z, 0);
      for (int i = 1; i < sp.n; i++) put(sp.kind[i], sp.size[i], sp.fix[i]);
    }
    return r;
  }

  const Spec* pick(const std::vector<KeySpec>& v) {
    for (auto& k : v) {
      if (k.w >= 0 && k.w != (int)W) continue;
      if (k.l >= 0 && k.l != (VL > 16 ? 1 : 0)) continue;
      if (k.reg >= 0 || k.regForm >= 0) {
        fetchModrm();
        if (k.reg >= 0 && k.reg != reg) continue;
        if (k.regForm >= 0 && k.regForm != (mod == 3 ? 1 : 0)) continue;
      }
      return &k.s;
    }
    return nullptr;
  }

  bool vexBody(int map, int pp, u8 op) {
    if (map < 1 || map > 3) return false;
    const Tables& t = T();
    if (isEvex)
      if (const Spec* sp = pick(t.evex[map][pp][op])) return apply(*sp);
    if (const Spec* sp = pick(t.vex[map][pp][op])) return apply(*sp);
    const Alt& a = map == 1 ? t.two[op] : map == 2 ? t.m38[op] : t.m3a[op];
    const Spec& sp = a[pp];
    if (!sp.mn || !sp.vexOps) return false;
    return apply(toVex(sp));
  }

  bool vexPath(u8 op) {
    if (p66 || rep || rex || lock) return false;
    isVex = true;
    int map = 1, pp;
    if (op == 0xC5) {
      u8 b = g8();
      rR = b & 0x80 ? 0 : 8;
      vvvv = (~b >> 3) & 15;
      VL = b & 4 ? 32 : 16;
      pp = b & 3;
    } else {
      u8 b1 = g8(), b2 = g8();
      rR = b1 & 0x80 ? 0 : 8;
      rX = b1 & 0x40 ? 0 : 8;
      rB = b1 & 0x20 ? 0 : 8;
      map = b1 & 0x1F;
      W = (b2 & 0x80) != 0;
      vvvv = (~b2 >> 3) & 15;
      VL = b2 & 4 ? 32 : 16;
      pp = b2 & 3;
    }
    if (!x64) rR = rX = rB = 0, vvvv &= 7;
    in.opsz = W && x64 ? 8 : 4;
    opPos = (int)(p - s);
    return vexBody(map, pp, g8());
  }

  bool evexPath() {
    if (p66 || rep || rex || lock) return false;
    u8 p0 = g8(), p1 = g8(), p2 = g8();
    if (!(p1 & 4) || (p0 & 8)) return false;
    isEvex = true;
    rR = (u8)((p0 & 0x80 ? 0 : 8) | (p0 & 0x10 ? 0 : 16));
    rX = p0 & 0x40 ? 0 : 8;
    rB = p0 & 0x20 ? 0 : 8;
    int map = p0 & 7, pp = p1 & 3;
    W = (p1 & 0x80) != 0;
    vvvv = (~p1 >> 3) & 15;
    vHi = p2 & 8 ? 0 : 16;
    in.zero = (p2 & 0x80) != 0;
    in.mask = p2 & 7;
    bbit = (p2 & 0x10) != 0;
    int ll = (p2 >> 5) & 3;
    if (!x64) rR = rX = rB = 0, vvvv &= 7, vHi = 0;
    in.opsz = W && x64 ? 8 : 4;
    opPos = (int)(p - s);
    u8 op = g8();
    fetchModrm();
    if (bbit && mod == 3) in.sae = true, VL = 64;
    else if (ll == 3) return false;
    else VL = 16 << ll;
    if (!vexBody(map, pp, op)) return false;
    // disp8 bellek işleneninin boyutuyla ölçeklenir; yayında ölçek tek elemandır.
    for (int i = 0; i < in.nops; i++) {
      Operand& o = in.op[i];
      if (!o.isMem()) continue;
      if (bbit) {
        int el = W ? 8 : 4;
        in.bcast = (u8)(o.size / el);
        o.size = (u16)el;
      }
      if (disp8 && o.size) o.disp *= o.size;
    }
    return true;
  }

  bool x87(u8 op) {
    fetchModrm();
    const Tables& t = T();
    int k = op - 0xD8;
    if (mod != 3) return apply(t.x87mem[k][reg]);
    if (auto it = t.x87fix.find((u16)(op << 8 | modrm)); it != t.x87fix.end()) return apply(it->second);
    if (!apply(t.x87reg[k][reg])) return false;
    if (in.mn == I_fcmovcc) {
      static const u8 base[4] = {2, 4, 6, 10};
      in.cc = (u8)(base[reg & 3] + (op == 0xDB ? 1 : 0));
    }
    return true;
  }

  bool named(const char* n) {
    // Yalnızca açılışta tabloya eklenmiş adlar kullanılır.
    auto& m = T().names.map;
    auto it = m.find(n);
    if (it == m.end()) return false;
    in.mn = (Mn)it->second;
    in.nops = 0;
    return true;
  }
  bool withMem(const char* n, char size, u8 acc) {
    if (!named(n)) return false;
    parseMem(0);
    in.op[0] = mem;
    in.op[0].size = (u16)sizeOf(size, true);
    in.op[0].acc = acc;
    in.nops = 1;
    return !fail;
  }
  bool withReg(const char* n, int size, u8 acc) {
    if (!named(n)) return false;
    gpr(in.op[0], rm | (rB & 8), size);
    in.op[0].acc = acc;
    in.nops = 1;
    return true;
  }

  bool group7() {
    fetchModrm();
    if (mod != 3) {
      static const char* const n[8] = {"sgdt", "sidt", "lgdt", "lidt", "smsw", "", "lmsw", "invlpg"};
      if (reg == 5) return rep == 0xF3 && withMem("rstorssp", 'q', AccRW);
      return withMem(n[reg], reg == 4 || reg == 6 ? 'w' : '0', reg < 2 || reg == 4 ? AccW : AccR);
    }
    if (reg == 4) return withReg("smsw", in.opsz, AccW);
    if (reg == 6) return withReg("lmsw", 2, AccR);
    switch (modrm) {
      case 0xC1: return named("vmcall");
      case 0xC2: return named("vmlaunch");
      case 0xC3: return named("vmresume");
      case 0xC4: return named("vmxoff");
      case 0xC8: return named("monitor");
      case 0xC9: return named("mwait");
      case 0xCA: return named("clac");
      case 0xCB: return named("stac");
      case 0xCF: return named("encls");
      case 0xD0: return named("xgetbv");
      case 0xD1: return named("xsetbv");
      case 0xD4: return named("vmfunc");
      case 0xD5: return named("xend");
      case 0xD6: return named("xtest");
      case 0xD7: return named("enclu");
      case 0xD8: return named("vmrun");
      case 0xD9: return named("vmmcall");
      case 0xDA: return named("vmload");
      case 0xDB: return named("vmsave");
      case 0xDC: return named("stgi");
      case 0xDD: return named("clgi");
      case 0xDE: return named("skinit");
      case 0xDF: return named("invlpga");
      case 0xE8: return named(rep == 0xF3 ? "setssbsy" : "serialize");
      case 0xEA: return rep == 0xF3 && named("saveprevssp");
      case 0xEE: return named("rdpkru");
      case 0xEF: return named("wrpkru");
      case 0xF8: return named("swapgs");
      case 0xF9: return named("rdtscp");
      case 0xFA: return named("monitorx");
      case 0xFB: return named("mwaitx");
      case 0xFC: return named("clzero");
      case 0xFD: return named("rdpru");
      default: return false;
    }
  }

  bool group9() {
    fetchModrm();
    if (mod == 3) {
      if (reg == 6) return withReg(rep == 0xF3 ? "senduipi" : "rdrand", in.opsz, AccW);
      if (reg == 7) return rep == 0xF3 ? withReg("rdpid", x64 ? 8 : 4, AccW) : withReg("rdseed", in.opsz, AccW);
      return false;
    }
    switch (reg) {
      case 1: return W ? withMem("cmpxchg16b", 'o', AccRW) : withMem("cmpxchg8b", 'q', AccRW);
      case 3: return withMem("xrstors", '0', AccR);
      case 4: return withMem("xsavec", '0', AccW);
      case 5: return withMem("xsaves", '0', AccW);
      case 6: return withMem(rep == 0xF3 ? "vmxon" : p66 ? "vmclear" : "vmptrld", 'q', AccR);
      case 7: return withMem("vmptrst", 'q', AccW);
      default: return false;
    }
  }

  bool group15() {
    fetchModrm();
    if (mod == 3) {
      if (rep == 0xF3) {
        static const char* const n[4] = {"rdfsbase", "rdgsbase", "wrfsbase", "wrgsbase"};
        if (reg < 4) return withReg(n[reg], W ? 8 : 4, reg < 2 ? AccW : AccR);
        if (reg == 5) return withReg("incssp", W ? 8 : 4, AccR);
        if (reg == 6) return withReg("umonitor", x64 ? 8 : 4, AccR);
        return false;
      }
      if (reg == 6 && p66) return withReg("tpause", 4, AccR);
      if (reg == 6 && rep == 0xF2) return withReg("umwait", 4, AccR);
      if (reg == 5) return named("lfence");
      if (reg == 6) return named("mfence");
      if (reg == 7) return named("sfence");
      return false;
    }
    switch (reg) {
      case 0: return withMem("fxsave", '0', AccW);
      case 1: return withMem("fxrstor", '0', AccR);
      case 2: return withMem("ldmxcsr", 'd', AccR);
      case 3: return withMem("stmxcsr", 'd', AccW);
      case 4: return withMem("xsave", '0', AccW);
      case 5: return withMem("xrstor", '0', AccR);
      case 6: return rep == 0xF3 ? withMem("clrssbsy", 'q', AccRW) : p66 ? withMem("clwb", 'b', AccR) : withMem("xsaveopt", '0', AccW);
      default: return withMem(p66 ? "clflushopt" : "clflush", 'b', AccR);
    }
  }

  bool resolve(const Alt& a) {
    int k = rep == 0xF3 ? 2 : rep == 0xF2 ? 3 : p66 ? 1 : 0;
    const Spec* sp = &a[k];
    if (sp->grp < 0) return apply(*sp);
    if (sp->grp >= 100) return sp->grp == 100 ? group7() : sp->grp == 101 ? group9() : group15();
    fetchModrm();
    const Alt& ga = T().groups[sp->grp][reg];
    if (!sp->group) return apply(ga[k]);
    // Ad gruptan, işlenenler çağıran satırdan
    if (!ga[k].mn) return false;
    Spec m = *sp;
    m.grp = -1;
    m.mn = ga[k].mn;
    return apply(m);
  }

  bool twoByte() {
    opPos = (int)(p - s);
    u8 op = g8();
    in.cc = op & 15;
    if (op == 0x38) {
      opPos = (int)(p - s);
      u8 o3 = g8();
      // crc32 r32, r/m16: hem 66 hem F2 öneki geçerlidir
      return resolve(T().m38[o3]);
    }
    if (op == 0x3A) {
      opPos = (int)(p - s);
      return resolve(T().m3a[g8()]);
    }
    if (op == 0x0D || op == 0x18) {
      fetchModrm();
      if (mod == 3) return apply(T().two[0x1F][0]);
    }
    if (op == 0x1E && rep == 0xF3) {
      if (peek() == 0xFA) return g8(), named("endbr64");
      if (peek() == 0xFB) return g8(), named("endbr32");
      fetchModrm();
      if (mod == 3 && reg == 1) return withReg("rdssp", W ? 8 : 4, AccW);
    }
    if (op == 0xB8 && rep != 0xF3) return false;
    return resolve(T().two[op]);
  }

  bool oneByte(u8 op) {
    in.cc = op & 15;
    if (op == 0x63) {
      static const Spec sx = const_cast<Tables&>(T()).parseSpec("movsxd Gv,Ed");
      static const Spec ar = const_cast<Tables&>(T()).parseSpec("arpl Ew,Gw");
      return apply(x64 ? sx : ar);
    }
    if (op == 0x90 && !(rB & 8)) return named(rep == 0xF3 ? "pause" : "nop");
    if (op >= 0xD8 && op <= 0xDF) return x87(op);
    if ((op == 0xC6 || op == 0xC7) && peek() == 0xF8) return false;  // xabort / xbegin
    if (op == 0x8F && (peek() & 0x38)) return false;                 // XOP
    return resolve(T().one[op]);
  }

  bool run() {
    in.adsz = x64 ? 8 : 4;
    for (;;) {
      if (p >= e) return false;
      u8 b = *p;
      bool legacy = true;
      switch (b) {
        case 0x66: p66 = true; break;
        case 0x67: p67 = true; break;
        case 0xF0: lock = true; break;
        case 0xF2:
        case 0xF3: rep = b; break;
        case 0x26: seg = SegES; break;
        case 0x2E: seg = SegCS; break;
        case 0x36: seg = SegSS; break;
        case 0x3E: seg = SegDS; break;
        case 0x64: seg = SegFS; break;
        case 0x65: seg = SegGS; break;
        default: legacy = false;
      }
      if (legacy) {
        p++;
        rex = W = false;  // REX yalnızca opcode'un hemen önündeyse geçerli
        rR = rX = rB = 0;
        continue;
      }
      if (x64 && (b & 0xF0) == 0x40) {
        p++;
        rex = true;
        W = (b & 8) != 0;
        rR = b & 4 ? 8 : 0;
        rX = b & 2 ? 8 : 0;
        rB = b & 1 ? 8 : 0;
        continue;
      }
      break;
    }
    if (p67) in.adsz = x64 ? 4 : 2;
    in.opsz = W ? 8 : p66 ? 2 : 4;
    in.lock = lock;
    opPos = (int)(p - s);
    u8 op = g8();
    bool regLike = x64 || (peek() & 0xC0) == 0xC0;
    if ((op == 0xC4 || op == 0xC5) && regLike) return vexPath(op);
    if (op == 0x62 && regLike) return evexPath();
    return op == 0x0F ? twoByte() : oneByte(op);
  }
};

bool isStringOp(Mn m) {
  return m == I_movs || m == I_stos || m == I_lods || m == I_scas || m == I_cmps || m == I_ins || m == I_outs;
}

void finish(Insn& in, const Decoder& d) {
  in.len = (u8)(d.p - d.s);
  u64 ipMask = d.x64 ? ~0ull : 0xFFFFFFFFull;
  for (int i = 0; i < in.nops; i++) {
    Operand& o = in.op[i];
    if (o.type == OT::Rel) o.imm = (i64)((in.va + in.len + (u64)d.rel) & ipMask);
    if (o.type == OT::Mem) {
      if (o.ripRel) o.imm = (i64)((in.va + in.len + (u64)o.disp) & (in.adsz == 4 ? 0xFFFFFFFFull : ~0ull));
      else if (!o.base) o.imm = d.x64 ? o.disp : (i64)(u32)o.disp;
    }
  }
  if (isStringOp(in.mn)) {
    in.rep = d.rep == 0xF3;
    in.repne = d.rep == 0xF2;
  }

  // Yazmaçtan yazmaca biçimlerin adı farklıdır.
  if (in.nops == 2 && in.op[1].isXmm()) {
    if (in.mn == I_movlps && in.op[0].isXmm()) in.mn = I_movhlps;
    if (in.mn == I_movhps && in.op[0].isXmm()) in.mn = I_movlhps;
  }

  // Erişim yönleri
  u8 a = T().attr[in.mn];
  if (in.nops && !in.op[0].acc) {
    u8 first = AccRW;
    if (a & 2) first = AccR;
    else if ((a & 1) || in.vex) first = AccW;
    in.op[0].acc = first;
    for (int i = 1; i < in.nops; i++) in.op[i].acc = AccR;
  }
  switch (in.mn) {
    case I_xchg:
    case I_xadd: in.op[1].acc = AccRW; break;
    case I_mulx: in.op[1].acc = AccW; break;
    case I_movss:
    case I_movsd:
      // Yazmaçtan yazmaca hedefin üst kısmı korunur, bellekten yüklerken sıfırlanır.
      if (!in.vex && in.nops == 2) in.op[0].acc = in.op[0].isXmm() && in.op[1].isXmm() ? AccRW : AccW;
      break;
    case I_movlps:
    case I_movhps:
    case I_movlpd:
    case I_movhpd:
      if (in.op[0].isMem()) in.op[0].acc = AccW;
      break;
    case I_imul:
      if (in.nops == 1) in.op[0].acc = AccR;
      if (in.nops == 3) in.op[0].acc = AccW;
      break;
    default: break;
  }
  if (in.mask && !in.zero && in.nops && in.op[0].acc == AccW) in.op[0].acc = AccRW;

  switch (in.mn) {
    case I_jmp: case I_jmpf: in.flow = Flow::Jump; break;
    case I_jcc: case I_jcxz: case I_loop: case I_loope: case I_loopne: in.flow = Flow::CondJump; break;
    case I_call: case I_callf: in.flow = Flow::Call; break;
    case I_ret: case I_retf: case I_iret: in.flow = Flow::Ret; break;
    case I_int3: case I_int1: in.flow = Flow::Trap; break;
    case I_ud2: case I_ud1: case I_ud0: case I_hlt: in.flow = Flow::Halt; break;
    case I_int: in.flow = in.op[0].imm == 0x29 ? Flow::Halt : Flow::Next; break;  // __fastfail
    default: in.flow = Flow::Next;
  }
}

// Kodda adıyla kullanılan ama tablolarda geçmeyen komutlar
struct ExtraNames {
  ExtraNames() {
    auto& n = const_cast<Tables&>(T()).names;
    for (const char* s :
         {"vmlaunch", "vmresume", "vmxoff", "monitor", "mwait", "clac", "stac", "encls", "xsetbv", "vmfunc", "xend", "xtest", "enclu",
          "vmrun", "vmload", "vmsave", "stgi", "clgi", "skinit", "invlpga", "setssbsy", "serialize", "saveprevssp", "rdpkru", "wrpkru",
          "monitorx", "mwaitx", "clzero", "rdpru", "senduipi", "vmptrst", "incssp", "tpause", "umwait", "clrssbsy", "rdssp", "rstorssp",
          "xrstor", "xrstors", "arpl"})
      n.add(s);
  }
};

}  // namespace

bool decode(const u8* p, size_t n, u64 va, bool x64, Insn& out) {
  static const ExtraNames extra;
  out = Insn{};
  out.va = va;
  Decoder d(p, n, x64, out);
  if (d.run() && !d.fail) {
    finish(out, d);
    return true;
  }
  out = Insn{};
  out.va = va;
  out.len = 1;
  return false;
}

// ---------------------------------------------------------------- biçimlendirme

const char* mnemonicName(Mn m) {
  auto& l = T().names.list;
  return m < l.size() ? l[m].c_str() : "?";
}

const char* ccName(u8 cc) {
  static const char* const n[16] = {"o", "no", "b", "ae", "e", "ne", "be", "a", "s", "ns", "p", "np", "l", "ge", "le", "g"};
  return n[cc & 15];
}

std::string regName(Reg r, int size) {
  static const char* const r64[8] = {"rax", "rcx", "rdx", "rbx", "rsp", "rbp", "rsi", "rdi"};
  static const char* const r32[8] = {"eax", "ecx", "edx", "ebx", "esp", "ebp", "esi", "edi"};
  static const char* const r16[8] = {"ax", "cx", "dx", "bx", "sp", "bp", "si", "di"};
  static const char* const r8l[8] = {"al", "cl", "dl", "bl", "spl", "bpl", "sil", "dil"};
  static const char* const r8h[4] = {"ah", "ch", "dh", "bh"};
  static const char* const sg[6] = {"es", "cs", "ss", "ds", "fs", "gs"};
  switch (r.cls) {
    case RC::Gpr:
      if (r.idx < 8) return size == 8 ? r64[r.idx] : size == 4 ? r32[r.idx] : size == 2 ? r16[r.idx] : r8l[r.idx];
      return std::format("r{}{}", r.idx, size == 8 ? "" : size == 4 ? "d" : size == 2 ? "w" : "b");
    case RC::GprHi: return r8h[r.idx & 3];
    case RC::Xmm: return std::format("xmm{}", r.idx);
    case RC::Ymm: return std::format("ymm{}", r.idx);
    case RC::Zmm: return std::format("zmm{}", r.idx);
    case RC::Mmx: return std::format("mm{}", r.idx);
    case RC::X87: return std::format("st({})", r.idx);
    case RC::Seg: return sg[r.idx % 6];
    case RC::Cr: return std::format("cr{}", r.idx);
    case RC::Dr: return std::format("dr{}", r.idx);
    case RC::K: return std::format("k{}", r.idx);
    case RC::Rip: return "rip";
    default: return "?";
  }
}

std::string fullMnemonic(const Insn& in) {
  auto suf = [&](const char* b) { return std::string(b) + (in.opsz == 8 ? "q" : in.opsz == 4 ? "d" : "w"); };
  std::string s;
  switch (in.mn) {
    case I_jcc: s = std::string("j") + ccName(in.cc); break;
    case I_setcc: s = std::string("set") + ccName(in.cc); break;
    case I_cmovcc: s = std::string("cmov") + ccName(in.cc); break;
    case I_fcmovcc: {
      static const char* const n[] = {"b", "nb", "e", "ne", "be", "nbe", "", "", "u", "nu"};
      s = std::string("fcmov") + n[(in.cc - 2) % 10];
      break;
    }
    case I_cbw: s = in.opsz == 8 ? "cdqe" : in.opsz == 4 ? "cwde" : "cbw"; break;
    case I_cwd: s = in.opsz == 8 ? "cqo" : in.opsz == 4 ? "cdq" : "cwd"; break;
    case I_jcxz: s = in.adsz == 8 ? "jrcxz" : in.adsz == 4 ? "jecxz" : "jcxz"; break;
    case I_pushf: s = in.opsz == 2 ? "pushf" : suf("pushf"); break;
    case I_popf: s = in.opsz == 2 ? "popf" : suf("popf"); break;
    case I_iret: s = in.opsz == 2 ? "iret" : suf("iret"); break;
    case I_pusha: s = in.opsz == 2 ? "pusha" : "pushad"; break;
    case I_popa: s = in.opsz == 2 ? "popa" : "popad"; break;
    case I_movs: case I_stos: case I_lods: case I_scas: case I_cmps: case I_ins: case I_outs: {
      int z = 0;
      for (int i = 0; i < in.nops; i++)
        if (in.op[i].isMem()) z = in.op[i].size;
      s = std::string(mnemonicName(in.mn)) + (z == 1 ? "b" : z == 2 ? "w" : z == 4 ? "d" : "q");
      if (in.rep) s = (in.mn == I_scas || in.mn == I_cmps ? "repe " : "rep ") + s;
      if (in.repne) s = "repne " + s;
      break;
    }
    case I_movd:
      s = (in.op[0].isGpr() || in.op[0].isMem() ? in.op[0].size : in.op[1].size) == 8 ? "movq" : "movd";
      break;
    case I_pinsrd: s = in.op[in.nops - 2].size == 8 ? "pinsrq" : "pinsrd"; break;
    case I_pextrd: s = in.op[0].size == 8 ? "pextrq" : "pextrd"; break;
    default: s = mnemonicName(in.mn);
  }
  if (in.vex && s[0] != 'v') s = "v" + s;
  if (in.lock) s = "lock " + s;
  return s;
}

static std::string num(u64 v) { return v < 10 ? std::to_string(v) : std::format("0x{:X}", v); }

std::string formatOperand(const Insn& in, const Operand& o, const FormatOptions& opt) {
  auto sym = [&](u64 a) { return opt.symbol ? opt.symbol(a) : std::string(); };
  switch (o.type) {
    case OT::Reg: return regName(o.reg, o.size);
    case OT::Imm: {
      u64 v = (u64)o.imm & maskOf(o.size ? o.size : 8);
      if (o.size >= 4) {
        std::string n = sym(v);
        if (!n.empty()) return "offset " + n;
      }
      return num(v);
    }
    case OT::Rel: {
      std::string n = sym((u64)o.imm);
      return n.empty() ? std::format("0x{:X}", (u64)o.imm) : n;
    }
    case OT::Far: return std::format("0x{:X}:0x{:X}", (u64)o.disp, (u64)o.imm);
    case OT::Mem: break;
    default: return "";
  }
  std::string s;
  if (in.mn != I_lea) {
    switch (o.size) {
      case 1: s = "byte ptr "; break;
      case 2: s = "word ptr "; break;
      case 4: s = "dword ptr "; break;
      case 6: s = "fword ptr "; break;
      case 8: s = "qword ptr "; break;
      case 10: s = "tbyte ptr "; break;
      case 16: s = "xmmword ptr "; break;
      case 32: s = "ymmword ptr "; break;
      case 64: s = "zmmword ptr "; break;
      default: break;
    }
  }
  if (o.seg != SegNone) s += regName({RC::Seg, o.seg}, 2) + ":";
  s += "[";
  if (o.absMem()) {
    std::string n = sym((u64)o.imm);
    s += n.empty() ? std::format("0x{:X}", (u64)o.imm) : n;
  } else {
    bool any = false;
    if (o.base) s += regName(o.base, in.adsz), any = true;
    if (o.index) {
      if (any) s += "+";
      s += regName(o.index, in.adsz);
      if (o.scale > 1) s += std::format("*{}", o.scale);
      any = true;
    }
    if (o.disp) {
      std::string n = o.disp > 0x1000 ? sym((u64)o.disp) : std::string();
      if (!n.empty()) s += "+" + n;
      else if (o.disp < 0) s += "-" + num((u64)-o.disp);
      else s += "+" + num((u64)o.disp);
    }
  }
  return s + "]";
}

std::string format(const Insn& in, const FormatOptions& opt) {
  if (!in.ok()) return "(bad)";
  std::string s = fullMnemonic(in);
  for (int i = 0; i < in.nops; i++) {
    s += i ? ", " : " ";
    s += formatOperand(in, in.op[i], opt);
    if (in.op[i].isMem() && in.bcast) s += std::format("{{1to{}}}", in.bcast);
    if (i == 0 && in.mask) s += std::format("{{k{}}}", in.mask);
    if (i == 0 && in.zero) s += "{z}";
  }
  if (in.sae) s += ", {sae}";
  return s;
}

// ---------------------------------------------------------------- yazmaç etkileri

static RegSet regBit(Reg r) {
  if (r.cls == RC::Gpr) return gprBit(r.idx & 15);
  if (r.cls == RC::GprHi) return gprBit(r.idx);
  if ((r.cls == RC::Xmm || r.cls == RC::Ymm || r.cls == RC::Zmm) && r.idx < 16) return xmmBit(r.idx);
  return 0;
}

RegEffects regEffects(const Insn& in, bool x64) {
  RegEffects e;
  for (int i = 0; i < in.nops; i++) {
    const Operand& o = in.op[i];
    if (o.isReg()) {
      if (o.acc & AccR) e.read |= regBit(o.reg);
      if (o.acc & AccW) e.write |= regBit(o.reg);
    } else if (o.isMem()) {
      e.read |= regBit(o.base) | regBit(o.index);
    }
  }
  // Skaler dönüşümlerde hedefin üst yarısı korunur; derleyici onu anlamsız sayar, gerçek okuma değildir
  switch (in.mn) {
    case I_cvtsi2sd: case I_cvtsi2ss: case I_cvtss2sd: case I_cvtsd2ss: case I_sqrtsd: case I_sqrtss: case I_roundsd: case I_roundss: case I_rcpss: case I_rsqrtss: {
      const bool three = in.vex && in.op[1].isXmm() && in.nops >= 3 && !in.op[2].isImm();
      const Operand &pass = in.op[three ? 1 : 0], &src = in.op[three ? 2 : 1];
      if (pass.isXmm() && !(src.isXmm() && src.reg.idx == pass.reg.idx)) e.read &= ~regBit(pass.reg);
      break;
    }
    default: break;
  }
  const RegSet A = gprBit(RAX), C = gprBit(RCX), D = gprBit(RDX), B = gprBit(RBX), SP = gprBit(RSP), BP = gprBit(RBP);
  const RegSet F = kFlagsBit;
  switch (in.mn) {
    case I_xor: case I_sub: case I_pxor: case I_xorps: case I_xorpd: case I_vpxord: case I_vpxorq: {
      // Sıfırlama kalıbı: xor eax, eax aslında eax'i okumaz.
      int a = in.nops == 3 ? 1 : 0, b = in.nops == 3 ? 2 : 1;
      if (in.nops >= 2 && in.op[a].isReg() && in.op[b].isReg() && in.op[a].reg == in.op[b].reg) e.read &= ~regBit(in.op[a].reg);
      if (in.mn == I_xor || in.mn == I_sub) e.write |= F;
      break;
    }
    case I_add: case I_and: case I_or: case I_cmp: case I_test: case I_inc: case I_dec: case I_neg: case I_shl: case I_shr:
    case I_sar: case I_rol: case I_ror: case I_shld: case I_shrd: case I_bt: case I_bts: case I_btr: case I_btc: case I_bsf:
    case I_bsr: case I_tzcnt: case I_lzcnt: case I_popcnt: case I_xadd: case I_ucomiss: case I_ucomisd: case I_comiss:
    case I_comisd: case I_ptest: case I_andn: case I_bextr: case I_blsi: case I_blsr: case I_blsmsk: case I_bzhi: case I_fcomi:
    case I_fcomip: case I_fucomi: case I_fucomip: case I_clc: case I_stc:
      e.write |= F;
      break;
    case I_adc: case I_sbb: case I_rcl: case I_rcr: case I_cmc: case I_adcx: case I_adox:
      e.read |= F, e.write |= F;
      if (in.mn == I_sbb && in.nops == 2 && in.op[0].isReg() && in.op[1].isReg() && in.op[0].reg == in.op[1].reg)
        e.read &= ~regBit(in.op[0].reg);
      break;
    case I_jcc: case I_setcc: case I_cmovcc: case I_fcmovcc: e.read |= F; break;
    case I_push: case I_pushf:
      e.read |= SP, e.write |= SP;
      if (in.mn == I_pushf) e.read |= F;
      break;
    case I_pop: case I_popf:
      e.read |= SP, e.write |= SP;
      if (in.mn == I_popf) e.write |= F;
      break;
    case I_call: case I_ret: e.read |= SP, e.write |= SP; break;
    case I_leave: e.read |= BP, e.write |= SP | BP; break;
    case I_enter: e.read |= BP | SP, e.write |= SP | BP; break;
    case I_pusha: e.read |= 0xFF, e.write |= SP; break;
    case I_popa: e.read |= SP, e.write |= 0xFF; break;
    case I_mul:
      e.read |= A, e.write |= A | F;
      if (in.op[0].size > 1) e.write |= D;
      break;
    case I_imul:
      e.write |= F;
      if (in.nops == 1) {
        e.read |= A, e.write |= A;
        if (in.op[0].size > 1) e.write |= D;
      }
      break;
    case I_div: case I_idiv:
      e.read |= A, e.write |= A | F;
      if (in.op[0].size > 1) e.read |= D, e.write |= D;
      break;
    case I_mulx: e.read |= D; break;
    case I_cbw: e.read |= A, e.write |= A; break;
    case I_cwd: e.read |= A, e.write |= D; break;
    case I_lahf: e.read |= F, e.write |= A; break;
    case I_sahf: e.read |= A, e.write |= F; break;
    case I_xlat: e.read |= A | B, e.write |= A; break;
    case I_cpuid: e.read |= A | C, e.write |= A | B | C | D; break;
    case I_rdtsc: case I_rdpmc:
      if (in.mn == I_rdpmc) e.read |= C;
      e.write |= A | D;
      break;
    case I_rdtscp: e.write |= A | C | D; break;
    case I_xgetbv: e.read |= C, e.write |= A | D; break;
    case I_cmpxchg: e.read |= A, e.write |= A | F; break;
    case I_cmpxchg8b: case I_cmpxchg16b: e.read |= A | B | C | D, e.write |= A | D | F; break;
    case I_syscall: e.read |= A | D | gprBit(R8) | gprBit(R9) | gprBit(R10), e.write |= A | C | gprBit(R11); break;
    case I_movs: case I_cmps: case I_stos: case I_scas: case I_lods: case I_ins: case I_outs: {
      if (in.mn == I_movs || in.mn == I_cmps || in.mn == I_lods || in.mn == I_outs) e.read |= gprBit(RSI), e.write |= gprBit(RSI);
      if (in.mn != I_lods && in.mn != I_outs) e.read |= gprBit(RDI), e.write |= gprBit(RDI);
      if (in.rep || in.repne) e.read |= C, e.write |= C;
      if (in.mn == I_cmps || in.mn == I_scas) e.write |= F;
      break;
    }
    case I_loop: case I_loope: case I_loopne: e.read |= C, e.write |= C; break;
    case I_jcxz: e.read |= C; break;
    case I_pcmpistri: e.write |= C | F; break;
    case I_sha256rnds2: e.read |= xmmBit(0); break;
    default: break;
  }
  if (in.nops == 2 && in.op[0].isReg() && in.op[1].isImm()) {
    // "or eax, -1" ve "and eax, 0" sabit yükler; eski değeri kullanmaz
    if (in.mn == I_or && (u64)signExt((u64)in.op[1].imm, in.op[0].size) == ~0ull) e.read &= ~regBit(in.op[0].reg);
    if (in.mn == I_and && !in.op[1].imm) e.read &= ~regBit(in.op[0].reg);
  }
  // Hizalama için konan boş komutlar: nop [eax+eax], lea ebx, [ebx]
  if (in.mn == I_nop) e = {};
  if (in.mn == I_lea && in.op[0].size == (x64 ? 8 : 4) && in.op[1].base == in.op[0].reg && !in.op[1].index && !in.op[1].disp) e = {};
  // "mov edi, edi": sıcak yama için bırakılan boş komut (64 bitte üst yarıyı sıfırladığı için boş sayılmaz)
  if (!x64 && in.mn == I_mov && in.nops == 2 && in.op[0].isReg() && in.op[1].isReg() && in.op[0].reg == in.op[1].reg) e = {};
  return e;
}

}  // namespace nester::x86
