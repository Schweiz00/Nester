#include "denetim.h"

#include <algorithm>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "../core/src/link.h"
#include "bridge/bridgemain.h"
#include "cagri.h"
#include "nokta.h"

namespace denetim {
namespace {

constexpr int kLimit = 120'000;  // ms; ondan uzun süren denetim yarıda kesilir

std::mutex g_one, g_lock;                      // aynı anda tek denetim; aşağıdakiler için
std::shared_ptr<nester::HelperProcess> g_now;
std::wstring g_folder;
std::atomic<bool> g_automatic = false, g_stopped = false;
std::set<DWORD64> g_started;  // iş parçacıklarının başladığı adresler
std::map<DWORD64, DWORD64> g_areas;                  // eklentilerin hedefte ayırdıkları: başı, boyu
std::map<DWORD64, std::pair<BYTE, BYTE>> g_bytes;    // eklentilerin hedefe yazdıkları: şimdiki, ilk yazılmadan önceki

std::wstring tool() {
  std::wstring w(32768, 0);
  w.resize(GetModuleFileNameW(nullptr, w.data(), (DWORD)w.size()));
  w.resize(w.find_last_of(L'\\') + 1);
#ifdef _WIN64
  return w + L"nester-suzgec64.exe";
#else
  // 64 bit Windows'ta 64 bit süreçleri de görebilsin
  BOOL wow = FALSE;
  return IsWow64Process(GetCurrentProcess(), &wow) && wow ? w + L"..\\x64\\nester-suzgec64.exe" : w + L"nester-suzgec32.exe";
#endif
}

}  // namespace

void setup(const std::wstring& folder, bool automatic) {
  std::lock_guard l(g_lock);
  g_folder = folder, g_automatic = automatic, g_started.clear(), g_areas.clear(), g_bytes.clear();
}
void ownArea(DWORD64 at, DWORD64 size) {
  std::lock_guard l(g_lock);
  if (!size) g_areas.erase(at);
  else if (g_areas.size() < 100000) g_areas[at] = std::max(g_areas[at], size);
}
void ownBytes(DWORD64 at, const BYTE* now, const BYTE* was, size_t n) {
  std::lock_guard l(g_lock);
  for (size_t i = 0; i < n && g_bytes.size() < 1000000; i++) {
    const auto [it, fresh] = g_bytes.try_emplace(at + i, now[i], was[i]);
    if (!fresh) it->second.first = now[i];  // yeniden yazıldı: özgünü ilk yazılmadan önceki kalır
  }
}
void threadStarted(DWORD64 at) {
  std::lock_guard l(g_lock);
  if (g_started.size() < 5000) g_started.insert(at);
}

bool run(DWORD pid, const std::string& flags, std::string& err) {
  using namespace nokta;
  std::lock_guard one(g_one);
  std::string ask;
  if (pid) {
    for (auto& [a, b] : ownPoints()) ask += "N\t" + hex(a) + "\tCC\t" + hex(b) + "\n";
    for (const Addr a : userBreakpoints())
      if (u8 b = 0; DbgMemRead(a, &b, 1)) ask += "N\t" + hex(a) + "\tCC\t" + hex(b) + "\n";
    for (auto& [a, n] : cagri::areas()) ask += "G\t" + hex(a) + "\t" + hex(n) + "\n";
    std::lock_guard l(g_lock);
    for (const DWORD64 a : g_started) ask += "K\t" + hex((Addr)a) + "\n";
    for (auto& [a, n] : g_areas) ask += "G\t" + hex((Addr)a) + "\t" + hex((Addr)n) + "\n";
    for (auto& [a, b] : g_bytes)
      if (b.first != b.second) ask += "N\t" + hex((Addr)a) + "\t" + hex(b.first) + "\t" + hex(b.second) + "\n";
  }
  ask += "T\t" + hex(pid) + "\t" + flags + "\nB\n";
  const auto p = std::make_shared<nester::HelperProcess>();
  std::wstring folder;
  {
    std::lock_guard l(g_lock);
    folder = g_folder;
  }
  if (!p->start(tool(), folder, err)) return false;
  {
    std::lock_guard l(g_lock);
    g_now = p, g_stopped = false;
  }
  std::atomic<bool> late = false;
  std::thread guard([&] { if (!p->ended(kLimit)) late = true, p->kill(); });
  send("Z\tB\t" + hex(pid), true);
  bool over = false;
  if (p->write(ask.data(), (int)ask.size()) == (int)ask.size()) {
    std::string buf;
    std::vector<char> b(1 << 16);
    for (int k; !over && (k = p->read(b.data(), (int)b.size())) > 0;) {
      buf.append(b.data(), (size_t)k);
      size_t at = 0;
      for (size_t e; (e = buf.find('\n', at)) != buf.npos; at = e + 1) over |= buf[at] == 'E', send("Z\t" + buf.substr(at, e - at), true);
      buf.erase(0, at);
    }
  }
  p->finish();
  guard.join();
  if (!over) send(std::string("Z\tX\t") + (g_stopped ? "vazgecildi" : late ? "sure" : "coktu"), true);
  std::lock_guard l(g_lock);
  g_now.reset();
  return true;
}

void atExit(DWORD pid) {
  std::string err;
  if (g_automatic) run(pid, "sdk", err);
}
void cancel() {
  std::lock_guard l(g_lock);
  if (g_now) g_stopped = true, g_now->kill();
}

}  // namespace denetim

// Eklentiler (ScyllaHide) bulur: GetProcAddress(GetModuleHandle(NULL), ...). x64dbg'nin kendisinde yoktur, orada bildirilmez
extern "C" __declspec(dllexport) void __cdecl NesterPluginArea(unsigned long long at, unsigned long long size) { denetim::ownArea(at, size); }
extern "C" __declspec(dllexport) void __cdecl NesterPluginBytes(unsigned long long at, const unsigned char* now, const unsigned char* was, unsigned long size) {
  if (now && was) denetim::ownBytes(at, now, was, size);
}
