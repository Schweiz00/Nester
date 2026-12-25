// Decompiler'ın arka ucu: SSA'dan çıkış, tip çıkarımı, akışın yapılandırılması, C metni.
#pragma once
#include "ir.h"

namespace nester::ir {

void leaveSSA(Func& f);

// ---------------------------------------------------------------- yapılandırılmış kod
struct Node;
using Seq = std::vector<Node*>;
struct Node {
  enum K : u8 { Code, If, Loop, Switch, Break, Continue, Goto, Label, Return, Stop };
  K k = Code;
  char form = 'i';       // Loop: i sonsuz, w while, d do-while, f for
  Stmt* st = nullptr;    // Code
  Stmt* init = nullptr;  // for: başlangıç ataması
  E cond = nullptr;      // If, Loop, Switch, Return
  Seq a, b;              // If: doğru / yanlış; Loop: gövde / adım
  struct Case {
    std::vector<i64> values;
    bool dflt = false;
    Seq body;
  };
  std::vector<Case> cases;
  int label = -1;  // Goto / Label: blok
  u64 va = 0;
};

// Blokları if / döngü / switch ağacına çevirir. gotos: kalan goto sayısı
Seq structure(Func& f, std::vector<std::unique_ptr<Node>>& pool, int& gotos);

// ---------------------------------------------------------------- tipler
struct CType {
  enum K : u8 { Void, Int, Float, Ptr, Struct, Array, Func, Vec };
  enum Sign : u8 { Signed, Unsigned, Char, WChar, Bool };
  K k = Int;
  u8 sg = Signed;    // Vec: 0 tamsayı, 1 float, 2 double
  int size = 0;      // bayt; Array: toplam, Struct: biliniyorsa boyutu
  int to = -1;       // Ptr, Array: eleman tipi
  int st = -1;       // Struct: yapı numarası
  u32 count = 0;     // Array
  std::string name;  // API'den gelen ad (HANDLE, DWORD...); boşsa yapısından yazılır
};
struct SField {
  i64 off = 0;
  int size = 0, type = -1;
  std::string name;
  int cls = -1, table = 0, slot = 0;  // sanal tablo girişi
};
struct StructDef {
  std::string name;
  std::vector<SField> f;  // çakışmayan alanlar, sıralı
  i64 size = 0;           // 0: bilinmiyor
  bool known = false;     // Windows başlıklarından ya da RTTI'dan bilinen ad
  bool sdk = false;       // alanlarıyla birlikte Windows başlıklarından (data/structs.txt)
  bool used = false;      // yazdırılacak mı?
};

// Adresin parçaları: taban + sabit + indeks * kat
struct AddrParts {
  enum Kind : u8 { None, Ptr, Stack, Global } kind = None;
  E base = nullptr;  // Ptr
  i64 off = 0;       // Stack: girişteki sp'ye göre; Global: adres; Ptr: sabit uzaklık
  int reg = -1;      // Stack: ait olduğu f.frame bölgesi
  std::vector<std::pair<E, i64>> idx;
};

// Bir fonksiyonun çözümünden programın geri kalanı için öğrenilenler
struct Learned {
  Signature sig;
  struct Virt {
    u64 at;  // çağrının adresi
    int cls, table, slot;
  };
  std::vector<Virt> virt;
  struct Table {
    u64 at, table;  // çağrının ve ilk hücrenin adresi
    u32 step;
  };
  std::vector<Table> tables;  // fonksiyon tablosundan yapılan çağrılar
  struct Arg {
    u64 func;
    int index, cls;
  };
  std::vector<Arg> args;  // başka fonksiyonlara verilen sınıf nesneleri
  std::vector<std::pair<u64, std::string>> callbacks;  // Windows'a geri çağrılmak üzere verilen fonksiyonlar: adres, tip (WNDPROC ...)
};

std::string sanitize(const std::string& s);  // C'de ad olabilecek hâli: "std::pair<int,int>" -> std__pair_int_int_

struct Types {
  Func& f;
  std::vector<CType> t;
  std::vector<StructDef> structs;
  std::vector<int> var;    // değişken -> tip
  std::vector<int> frame;  // f.frame bölgesi -> tip
  int ret = 0;
  std::vector<int> more;   // ilkinden sonraki dönüş değerleri
  enum : int { VoidT, I1, I2, I4, I8, U1, U2, U4, U8, CharT, WCharT, BoolT, F4, F8, V16, V16S, V16D, V32, V32S, V32D, VoidP, CharP, WCharP, FuncT, FuncP, Count };

  explicit Types(Func& fn);
  ~Types();
  void solve();
  void learn(Learned& l);  // solve() sonrasında

  int intType(int size, bool uns) const { return size >= 8 ? (uns ? U8 : I8) : size == 4 ? (uns ? U4 : I4) : size == 2 ? (uns ? U2 : I2) : uns ? U1 : I1; }
  int vecType(int size, char k) const { return (size == 32 ? V32 : V16) + (k == 's' ? 1 : k == 'd' ? 2 : 0); }
  int ptrTo(int e);
  int arrayOf(int e, u32 n);
  int fromCode(const std::string& code, const std::string& name);  // API tip kodu
  int teb = -1, peb = -1;  // fs/gs üzerinden erişilen sistem yapıları (kullanılıyorsa)
  std::string codeOf(int ty) const;                                // tersi: "u4", "pc1", "pv"...
  int sizeOf(int ty) const { return t[(size_t)ty].size; }
  const CType& operator[](int i) const { return t[(size_t)i]; }
  bool isPtr(int i) const { return t[(size_t)i].k == CType::Ptr; }
  bool isInt(int i) const { return t[(size_t)i].k == CType::Int; }
  bool isFloat(int i) const { return t[(size_t)i].k == CType::Float; }
  bool isVec(int i) const { return t[(size_t)i].k == CType::Vec; }
  bool isUnsigned(int i) const {
    const CType& c = t[(size_t)i];
    return c.k != CType::Int || c.sg == CType::Unsigned || c.sg == CType::WChar || c.sg == CType::Bool;
  }
  bool same(int a, int b, int depth = 0) const;

  int globalType(u64 va);       // o adresteki nesnenin tipi (bilinmiyorsa -1)
  u64 globalBase(u64 va) const; // adres birleştirilmiş bir dizinin içindeyse dizinin başı
  int region(i64 off) const;    // yığın uzaklığını içeren f.frame bölgesi, yoksa -1
  int regionOf(E s, i64 c) const;  // Stack düğümü + c adresinin nesnesi (düğüm nesnesini taşıyorsa ona göre)
  // Terimlere ayırır ve hangisinin taban (işaretçi) olduğunu tiplere bakarak seçer
  AddrParts split(E a) const;
  std::string text(int ty, const std::string& name = {}) const;  // bildirim: "int* p", "char buf[16]"
  bool cnames = false;                  // derlenebilir çıktı: C++ sınıf adları sanitize ile yazılır
  mutable std::map<std::string, std::string> opaque;  // bu sırada yazılan sınıf ve enum adları; enum'larda karşılığı olan sayı tipi

  struct Impl;
  std::unique_ptr<Impl> im;
};

// Toplam biçimindeki adresi (terim, kat) listesine ve sabite açar
void flattenAddr(E e, i64 k, std::vector<std::pair<E, i64>>& terms, i64& c);

}  // namespace nester::ir
