#pragma once
#include "ir.h"

namespace nester::ir {

void rebuildPreds(Func& f);

// [lo, hi) aralığındaki değişken adlarını tek atamalı sürümlere ayırır.
// entryValue: girişteki değer için değişken numarası; -1 tanımsız.
void buildSSA(Func& f, int lo, int hi, const std::function<int(int)>& entryValue);

// Değerin aralığı (işaretli). sp: girişteki yığın işaretçisine göre adres; none: ulaşılamayan / hesaplanmamış.
struct Range {
  i64 lo = INT64_MIN, hi = INT64_MAX;
  bool sp = false, none = false;
};
class Ranges {
 public:
  Ranges(const Func& f, const Dom& d);
  Range at(E e, int block) const;  // ifadenin o blokta okunduğundaki aralığı
  i64 stride(E e, int depth = 0) const;  // değerin değişen kısmı bunun katıdır (0: değişmiyor, 1: bilinmiyor)

 private:
  struct Fact {
    E cond;
    bool yes;
  };
  const Func& f;
  const Dom& d;
  std::vector<Range> var;
  std::vector<const Stmt*> def;
  std::vector<std::pair<int, int>> phiOf;
  std::vector<Fact> facts;  // bloğa yalnız bu koşulla girilir
  std::vector<i64> step;    // döngü phi'sinin her turdaki artışı (0: sabit değil)
  Fact edge(int p, int b) const;
  void steps();
  void solve();
  bool matches(E x, int v, i64& add) const;
  void apply(E c, bool t, int v, Range& r, int depth) const;
  Range known(int v, int b) const;
  Range ev(E e, int b, int depth) const;
  Range phi(int b, const Phi& p, bool narrow) const;
};

// Yığın nesnelerini ömürlerine göre ayırır; ayrılanların Stack adresleri sanal yerlere taşınır. bounds: nesnelerin
// aşamayacağı uzaklıklar (saklanan yazmaçlar, çerez). regions: bellekte kalacak nesneler. false: ayrılamadı.
bool splitFrame(Func& f, const std::vector<int>& rpo, std::vector<i64> bounds, std::vector<std::pair<i64, i64>>& regions);

}  // namespace nester::ir
