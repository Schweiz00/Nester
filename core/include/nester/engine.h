// Neşter - ikinci motor: Ghidra'nın C++ çözücüsü (nester_ghidra.dll) ve işlemci tanımları (data\islemci).
// Kendi çözücümüzün yanında ikinci görüş verir, bizimkinin takıldığı fonksiyonlarda onun yerine geçer.
#pragma once
#include <atomic>

#include "nester/decompiler.h"

namespace nester {

struct EngineOptions {
  int limitMs = 20000;                         // bu kadar sürede bitmeyen fonksiyondan vazgeçilir
  const std::atomic<bool>* cancel = nullptr;
};

class Engine {
 public:
  virtual ~Engine() = default;
  // Fonksiyonun C kodu; aynı anda birden çok iş parçacığından çağrılabilir
  virtual Decompiled decompile(const Function& f, const EngineOptions& o = {}) = 0;
};

// Motor bulunamazsa ya da bu dosyanın işlemcisini tanımıyorsa boş döner, nedeni err'de. p, s ve c motordan uzun yaşamalı.
NESTER_API std::unique_ptr<Engine> openEngine(const Program& p, const Signatures& s, const ClassMap* c, std::string& err);

}  // namespace nester
