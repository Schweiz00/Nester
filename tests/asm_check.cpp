// Assembler testi: programdaki her komut yazıya çevrilir, yazıdan yeniden bayta çevrilir ve geri okunur.
// Kullanım: asm_check <dosya> [en çok farklı komut] [gösterilecek örnek]
#include <windows.h>

#include <cstdio>

#include "nester/asm.h"
#include "nester/program.h"
using namespace nester;

int wmain(int argc, wchar_t** argv) {
  SetConsoleOutputCP(65001);
  if (argc < 2) return 2;
  const size_t most = argc > 2 ? wcstoul(argv[2], nullptr, 10) : 200000, show = argc > 3 ? wcstoul(argv[3], nullptr, 10) : 15;
  std::string err;
  auto img = Image::load(argv[1], err);
  if (!img) return printf("%s\n", err.c_str()), 1;
  auto p = Program::analyze(img);
  struct Item {
    u64 va;
    std::string text;
    u8 len;
  };
  std::vector<Item> items;
  std::unordered_set<std::string> seen;
  size_t all = 0, evex = 0;
  for (auto& f : p->funcs)
    for (auto& b : f.blocks) {
      x86::Insn in;
      for (u64 a = b.start; a < b.end && p->decode(a, in); a = in.next()) {
        all++;
        if (items.size() >= most) continue;
        const u8* q = img->at(a);
        if (*q == 0x62 && img->x64) { evex++; continue; }
        std::string t = x86::format(in);
        // Göreli hedef taşıyan komutlar adrese göre ayrı sayılır; gerisinde aynı yazı bir kez denenir
        if (seen.insert(t).second) items.push_back({a, std::move(t), in.len});
      }
    }
  std::mutex m;
  size_t bad = 0, longer = 0, shorter = 0;
  const auto t0 = GetTickCount64();
  std::string e0;
  std::vector<u8> warm;
  x86::assemble("nop", 0, img->x64, warm, e0);
  const auto t1 = GetTickCount64();
  parallelFor(items.size(), [&](size_t i) {
    const Item& it = items[i];
    std::vector<u8> out;
    std::string e;
    x86::Insn in;
    const bool ok = x86::assemble(it.text, it.va, img->x64, out, e) && x86::decode(out.data(), out.size(), it.va, img->x64, in) && in.len == out.size() && x86::format(in) == it.text;
    std::lock_guard g(m);
    if (ok) longer += out.size() > it.len, shorter += out.size() < it.len;
    if (ok && out.size() <= it.len) return;
    if (!ok) bad++;
    if (bad + longer <= show) printf("  %llX  %s  ->  %s  (%zu bayt, aslı %d)\n", it.va, it.text.c_str(), ok ? "uzun" : e.empty() ? x86::format(in).c_str() : e.c_str(), out.size(), it.len);
  });
  const auto t2 = GetTickCount64();
  printf("%ls: %zu komut, %zu farkli yazi, hatali %zu, uzun %zu, kisa %zu, atlanan evex %zu; dizin %llu ms, deneme %llu ms\n", argv[1], all, items.size(), bad, longer, shorter, evex, t1 - t0, t2 - t1);
  return bad ? 1 : 0;
}
