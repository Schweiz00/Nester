// Neşter - C++ sınıflarını geri çıkarma (RTTI, sanal tablolar, kurucular)
#pragma once
#include "nester/program.h"

namespace nester {

struct VTable {
  u64 va = 0;
  u32 offset = 0;            // nesne içinde bu tablonun işaretçisinin yeri
  std::vector<u64> methods;  // girişlerin gösterdiği fonksiyonlar
  bool com = false;          // ilk üç giriş QueryInterface, AddRef, Release
};

struct BaseRef {
  std::string name;
  i32 offset = 0;
  bool isVirtual = false;
};

struct FieldInfo {
  u32 offset = 0, size = 0;
  std::string type;
  u32 uses = 0;
};

struct ClassInfo {
  std::string name;
  bool isStruct = false;
  bool hasRtti = false;   // false: adı bizim verdiğimiz, yalnız sanal tablosundan bulunan sınıf
  u64 typeInfo = 0;
  u32 size = 0;  // operator new çağrısından öğrenilen boyut (bilinmiyorsa 0)
  std::vector<BaseRef> bases;           // doğrudan tabanlar
  std::vector<std::string> ancestors;   // bütün atalar
  std::vector<VTable> vtables;
  std::vector<u64> ctors, dtors;
  std::vector<FieldInfo> fields;
};

class NESTER_API ClassMap {
 public:
  static std::unique_ptr<ClassMap> build(Program& p);

  std::vector<ClassInfo> classes;  // ada göre sıralı
  int byName(const std::string& n) const;
  // Fonksiyonun üye olduğu sınıf (sanal metot, kurucu, yıkıcı); yoksa -1
  int ownerOf(u64 func) const;
  // Metodun aldığı this'in gösterdiği sınıf: ikinci bir tabanın tablosundan çağrılan metoda o tabanın yeri verilir
  int thisOf(u64 func) const;
  // 32 bit COM metodu: __stdcall'dur, this yığındaki ilk parametredir
  bool stackThis(u64 func) const { return stack_.count(func) != 0; }
  // Sanal tablo adresi -> sınıf
  int byVTable(u64 va) const;

  std::unordered_map<u64, int> owner_, vt_;
  std::unordered_map<u64, u32> shift_;
  std::unordered_set<u64> stack_;
};

}  // namespace nester
