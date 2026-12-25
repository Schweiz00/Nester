// Sembolik değer grafiği: aynı ifade her zaman aynı düğümdür ve her düğüm kurulurken sadeleşir.
// Sanal kod çözücü (devirt.cpp) makine komutlarını bu değerler üzerinde yürütür; amaç sanal makinenin
// kendi iç işlerini sabite indirip geriye yalnız asıl programın hesabını bırakmaktır.
#pragma once
#include "ir.h"

namespace nester::sym {
using ir::Fl;
using ir::Op;

struct Node;
using N = const Node*;

// ir::Op'a ek düğüm: sabit | tek tek bitler. val: bir olduğu bilinen bitler, k[i]: 0/1 değerler, yerleri hi'de 6'şar bit.
// Bayrakların sayı olarak taşınması (pushf) böyle tutulur; maskeleme ve kaydırma tek bir bayrağı geri verebilir.
inline constexpr Op kBits = (Op)0xF0;
// Flags düğümünün ek türleri
inline constexpr u16 kPopf = 0x80;   // k0: sayı olarak bayraklar
inline constexpr u16 kCarry = 0x81;  // k0'ın bayrakları, yalnız CF yerine k1
inline constexpr u16 kMix = 0x82;    // k0'ın bayrakları, CF yerine k1, OF yerine k2 (rol, ror, rcl ...)

struct Node {
  Op op = Op::Undef;
  u8 size = 0, n = 0;
  i8 sp = 0;    // Const: içindeki yığın tabanı sayısı (1: yığın adresi)
  u8 arms = 0;  // bütün uçları sabit olan seçim ağacının uç sayısı (sabit: 1, 0/1 değer: 2); değilse 0
  bool stk = false;  // içinde yığın adresi geçiyor
  u16 aux = 0;
  u32 id = 0;      // oluşturma sırası
  u32 weight = 1;  // ağaç olarak yaklaşık boyu
  i32 leaf = -1;   // Var
  u64 val = 0, hi = 0;
  const char* name = nullptr;  // Intrin
  N k[6]{};
  bool is(Op o) const { return op == o; }
  bool isC() const { return op == Op::Const; }
  bool isC(u64 v) const { return op == Op::Const && val == v && !hi && !sp; }
};

class Graph {
 public:
  Graph();
  Graph(const Graph&) = delete;
  Graph& operator=(const Graph&) = delete;

  N c(u64 v, int size, int sp = 0);
  N wide(u64 lo, u64 hi, int size);
  N leaf(int id, int size);
  N un(Op op, int size, N a);
  N bin(Op op, int size, N a, N b);
  N add(N a, N b) { return bin(Op::Add, a->size, a, b); }
  N add(N a, i64 b) { return bin(Op::Add, a->size, a, c((u64)b, a->size)); }
  N sub(N a, N b) { return bin(Op::Sub, a->size, a, b); }
  N sel(N cond, N a, N b);
  N ext(N a, int off, int size);
  N ins(N base, N v, int off);
  N zx(N a, int size);
  N sx(N a, int size);
  N intrin(const char* name, int size, std::span<const N> k);
  // Değişmeyen bellekten okuma: adres biliniyorsa değerin kendisi, değilse Load düğümü
  std::function<bool(u64 va, int size, u64* out)> rom;
  N load(N addr, int size);
  // [lo, hi) aralığına düşen işaretçi boyundaki sabitler (ve bunların bit tersi) yığın adresi sayılır: parçalanıp
  // birleştirilen ya da bir anahtarla xor'lanıp geri çözülen yığın adresi böylece tanınır
  void window(u64 lo, u64 hi, int ptr) { lo_ = lo, len_ = hi - lo, ptr_ = ptr; }

  // Mantıksal değerler (1 bayt, 0 ya da 1)
  static bool isB(N n);
  N lnot(N a) { return bfun(a, a, 0b0001); }
  N land(N a, N b) { return bfun(a, b, 0b1000); }
  N lor(N a, N b) { return bfun(a, b, 0b1110); }
  N lxor(N a, N b) { return bfun(a, b, 0b0110); }
  N eq(N a, N b);
  N ult(N a, N b);
  N slt(N a, N b);
  N bitOf(N v, int i);  // sayının i. biti
  // Değer ne olursa olsun 0 (zero) ve 1 (one) olduğu bilinen bitler; en çok 8 bayt
  struct Known {
    u64 zero = 0, one = 0;
  };
  Known known(N n, int depth = 0) const;

  // Bayraklar
  N flags(u16 kind, std::span<const N> a);
  N flag(N fl, int cc);  // cc: 0 OF, 2 CF, 4 ZF, 8 SF, 10 PF
  N cond(int cc, N fl);
  N eflags(N fl, int size);  // pushf'in yazdığı sayı (AF hep 0 sayılır)

  // from geçen yerlere to konur
  N subst(N n, N from, N to, std::unordered_map<N, N>& memo);
  // Bütün uçları sabit seçim ağacının uçlarına işlem uygular
  N mapTree(N n, const std::function<N(N)>& fn);
  N remake(N n, std::span<const N> k);

  size_t count() const { return total_; }

 private:
  struct Lin {
    u64 c = 0;
    int sp = 0;
    std::vector<std::pair<N, u64>> t;
  };
  struct Bits {
    u64 ones = 0;
    std::array<N, 64> b{};  // b[i]: i. bit (nullptr: sabit)
  };
  static u64 hashOf(const Node& n);
  static bool alike(const Node& a, const Node& b);
  N raw(Op op, int size, std::initializer_list<N> k, u16 aux = 0);
  N intern(Node& n);
  const char* str(const char* s);
  void gather(N n, u64 k, Lin& l, int depth);
  N build(Lin& l, int size);
  bool mba(Lin& l, int size);
  N logic(Op op, int size, N a, N b, bool deep = true);  // deep: doğruluk tablosuyla da dener; Not için b: nullptr
  N table(Op op, int size, N a, N b);
  N flip(N n);
  int cutAtoms(N a, N b, int size, std::vector<N>& best);
  bool atoms(N n, int size, std::vector<N>& a, size_t max, int& left);
  u64 evalLogic(N n, int size, const std::vector<N>& a, u32 asg);
  N fromTable(u8 t, const std::vector<N>& a, int size);
  bool asBits(N n, Bits& b);
  bool loose(N n, Bits& b);
  N fromBits(const Bits& b, int size);
  N few(N a);
  N fewTree(N a);
  N signs(u32 t, const std::vector<N>& a);
  N within(N x, u64 lo, u64 hi);
  N ranges(u32 t, const std::vector<N>& a);
  N shift(Op op, int size, N a, N n);
  N compare(Op op, N a, N b);
  N bfun(N a, N b, int tt);
  bool batoms(N n, std::vector<N>& a, int& left) const;
  static bool evalB(N n, const std::vector<N>& a, u32 asg);
  N fromBool(u32 t, std::vector<N> a);
  N prune(N t, N c, bool v);

  std::vector<std::unique_ptr<Node[]>> pool_;
  size_t used_ = 0, total_ = 0;
  u64 lo_ = 0, len_ = 0;
  int ptr_ = 0;
  // Aynı düğümü bulma tabloları: özet (sabitlerde değerin kendisi) tabloda durur, düğüme çoğu kez hiç bakılmaz
  struct Slot {
    u64 hash = 0;
    N n = nullptr;
  };
  struct ConstSlot {
    u64 val = 0;
    N n = nullptr;
  };
  std::vector<Slot> set_;
  std::vector<ConstSlot> consts_;
  size_t others_ = 0, constants_ = 0;
  Node* place(const Node& n);
  std::unordered_set<std::string> names_;
  std::unordered_map<u64, N> ext_;
  std::unordered_map<u32, N> few_, flip_;
};

}  // namespace nester::sym
