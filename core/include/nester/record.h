// Neşter - iz kaydı: x64dbg'nin yazdığı .trace32 / .trace64 dosyaları. Yürüyen her komut, o anki yazmaçlar ve dokunduğu bellek.
#pragma once
#include <array>
#include <memory>
#include <string>
#include <vector>

#include "nester/common.h"

namespace nester {

struct TraceStep {
  size_t no = 0;
  u64 ip = 0;
  u32 tid = 0;
  std::vector<u8> code;
  std::array<u64, 18> regs{};     // komuttan önce: rax rcx rdx rbx rsp rbp rsi rdi r8..r15 rip eflags; 32 bitte r8..r15 boş
  std::array<u64, 18> after{};    // komuttan sonra
  struct Mem { u64 at = 0, was = 0, now = 0; };
  std::vector<Mem> mem;           // sözcük sözcük
};

class NESTER_API TraceFile {
 public:
  static std::shared_ptr<const TraceFile> open(const std::wstring& path, std::string& err);
  size_t size() const { return at_.size(); }
  bool x64() const { return x64_; }
  const std::string& program() const { return program_; }  // izlenen dosyanın yolu
  std::vector<TraceStep> steps(size_t from, size_t n) const;
  // Bir değerin yazmaçta ya da bellekte belirdiği adımlar: "bu sayı nereden geldi?"
  std::vector<size_t> find(u64 value, size_t most) const;
  static const char* regName(int i, bool x64);

 private:
  std::vector<u8> d_;
  std::vector<u64> at_;       // her adımın dosyadaki yeri
  std::vector<size_t> full_;  // bütün yazmaçların yazıldığı adımlar
  std::string program_;
  bool x64_ = true;
};

}  // namespace nester
