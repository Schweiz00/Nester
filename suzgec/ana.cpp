// nester-suzgec64 / nester-suzgec32: çalışan süreçlerin belleğini denetler (satır biçimi: satir.h). Aynı programın iki işi vardır:
//   nester-suzgec64 <klasör>        yönetici: istekleri okur, süreçleri işçilere dağıtır. Dökümler klasöre yazılır
//   nester-suzgec64 <klasör> isci   işçi: süreçleri sırayla tarar. Taranan program onu çökertse ya da oyalasa bile yönetici sürer
#include <windows.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <set>
#include <thread>

#include "../core/src/link.h"
#include "satir.h"
#include "tara.h"

using namespace nester::sieve;

namespace {

constexpr ULONGLONG kLimit = 180'000;            // bir sürece ayrılan en uzun süre, ms
constexpr SIZE_T kMemory = (SIZE_T)3 << (sizeof(void*) == 8 ? 30 : 29);  // bir işçinin en çok kullanacağı bellek

HANDLE g_out = nullptr;
std::mutex g_lock;

void put(const std::string& s) {
  std::lock_guard l(g_lock);
  for (size_t i = 0; i < s.size();) {
    DWORD k = 0;
    if (!WriteFile(g_out, s.data() + i, (DWORD)std::min<size_t>(s.size() - i, 1 << 16), &k, nullptr) || !k) ExitProcess(2);  // dinleyen kalmadı
    i += k;
  }
}

struct Lines {
  std::function<int(char*, int)> read;
  std::string buf;
  bool next(std::string& s) {
    for (size_t from = 0;;) {
      if (const size_t e = buf.find('\n', from); e != buf.npos) return s = buf.substr(0, e), buf.erase(0, e + 1), true;
      from = buf.size();
      char b[1 << 14];
      const int k = read(b, sizeof b);
      if (k <= 0) return false;
      buf.append(b, (size_t)k);
    }
  }
};
Lines input() {
  return {[in = GetStdHandle(STD_INPUT_HANDLE)](char* b, int n) {
    DWORD k = 0;
    return ReadFile(in, b, (DWORD)n, &k, nullptr) ? (int)k : 0;
  }, {}};
}

int worker(const std::wstring& dir) {
  // PE-sieve ekrana da yazar: boru yalnız bizim satırlarımıza kalsın
  DuplicateHandle(GetCurrentProcess(), GetStdHandle(STD_OUTPUT_HANDLE), GetCurrentProcess(), &g_out, 0, FALSE, DUPLICATE_SAME_ACCESS);
  FILE* f = nullptr;
  freopen_s(&f, "NUL", "w", stdout), freopen_s(&f, "NUL", "w", stderr);
  Lines in = input();
  Request q;
  for (std::string s; in.next(s);) {
    const auto v = fields(s);
    if (v[0] == "N" && v.size() > 3) q.own.push_back({num(v[1]), (uint8_t)num(v[2]), (uint8_t)num(v[3])});
    else if (v[0] == "G" && v.size() > 2) q.hidden.push_back({num(v[1]), num(v[2])});
    else if (v[0] == "K" && v.size() > 1) q.started.push_back(num(v[1]));
    else if (v[0] == "T" && v.size() > 2) {
      q.pid = (DWORD)num(v[1]), q.ending = v[2].find('k') != v[2].npos, q.dump = v[2].find('d') != v[2].npos;
      std::string all;
      scan(q, dir, [&](const std::string& l) { all += l + "\n"; });
      put(all), q = {};
    }
  }
  return 0;
}

struct Process {
  DWORD pid = 0, parent = 0;
  uint64_t born = 0;
  bool wide = false;
  std::wstring path;
  std::string request;  // işçiye gidecek satırlar
};

std::vector<Process> processes() {
  SYSTEM_INFO si;
  GetNativeSystemInfo(&si);
  std::vector<Process> v;
  const HANDLE h = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  PROCESSENTRY32W e{sizeof e};
  for (BOOL ok = Process32FirstW(h, &e); ok; ok = Process32NextW(h, &e)) {
    if (e.th32ProcessID <= 4) continue;
    Process p{e.th32ProcessID, e.th32ParentProcessID, 0, si.wProcessorArchitecture != PROCESSOR_ARCHITECTURE_INTEL, e.szExeFile, {}};
    if (const HANDLE q = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, p.pid)) {
      FILETIME a{}, b, c, d;
      if (GetProcessTimes(q, &a, &b, &c, &d)) p.born = (uint64_t)a.dwHighDateTime << 32 | a.dwLowDateTime;
      if (BOOL narrow = FALSE; IsWow64Process(q, &narrow) && narrow) p.wide = false;
      std::wstring w(32768, 0);
      DWORD n = (DWORD)w.size();
      if (QueryFullProcessImageNameW(q, 0, w.data(), &n) && n) w.resize(n), p.path = w;
      CloseHandle(q);
    }
    v.push_back(std::move(p));
  }
  if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
  return v;
}

struct Target {
  DWORD pid = 0;
  bool family = false, dump = false, ending = false;
  std::string own;  // N, G ve K satırları
};

std::vector<Process> choose(const std::vector<Target>& targets) {
  const auto all = processes();
  std::vector<Process> v;
  std::set<DWORD> have;
  auto add = [&](const Process& p, const Target& t, bool self) {
    if (p.pid == GetCurrentProcessId() || !have.insert(p.pid).second) return;
    v.push_back(p);
    v.back().request = (self ? t.own : "") + "T\t" + hex(p.pid) + "\t" + (t.dump ? "d" : "") + (self && t.ending ? "k" : "") + "\n";
  };
  for (const Target& t : targets) {
    if (!t.pid) {
      for (const Process& p : all) add(p, t, false);
      continue;
    }
    const auto r = std::find_if(all.begin(), all.end(), [&](const Process& p) { return p.pid == t.pid; });
    Process root;
    if (r != all.end()) root = *r;
    root.pid = t.pid;
    add(root, t, true);
    if (!t.family) continue;
    // Alt süreçler: numara yeniden kullanılmış olabilir, çocuk ebeveyninden önce doğmuş olamaz
    std::vector<Process> open{root};
    for (std::set<DWORD> seen{root.pid}; !open.empty();) {
      const Process a = open.back();
      open.pop_back();
      for (const Process& p : all)
        if (p.parent == a.pid && p.born >= a.born && seen.insert(p.pid).second) add(p, t, false), open.push_back(p);
    }
  }
  return v;
}

// İşçiyi süre dolunca kapatır
struct Watch {
  std::mutex m;
  nester::HelperProcess* p = nullptr;
  ULONGLONG since = 0;
  bool late = false;
  void set(nester::HelperProcess* x) {
    std::lock_guard l(m);
    p = x, since = GetTickCount64(), late = false;
  }
  void look() {
    std::lock_guard l(m);
    if (p && !late && GetTickCount64() - since > kLimit) late = true, p->kill();
  }
};

void work(const std::vector<Process>& list, std::atomic<size_t>& next, std::atomic<size_t>& done, std::atomic<size_t>& found, const std::wstring& self, const std::wstring& dir, Watch& watch) {
  std::unique_ptr<nester::HelperProcess> w;
  Lines from;
  for (size_t i; (i = next++) < list.size();) {
    const Process& p = list[i];
    const ULONGLONG t0 = GetTickCount64();
    std::string out, err;
    std::vector<std::string> end;
    if (!w) {
      w = std::make_unique<nester::HelperProcess>(), from = {[&w](char* b, int n) { return w->read(b, n); }, {}};
      if (!w->start(self, dir, err, L"isci")) w.reset();
    }
    bool late = false;
    if (w) {
      watch.set(w.get());
      if (w->write(p.request.data(), (int)p.request.size()) == (int)p.request.size())
        for (std::string s; end.empty() && from.next(s);) {
          if (s.starts_with("S\t")) end = fields(s);
          else out += s + "\n", found += s.starts_with("U\t");
        }
      late = watch.late;
      watch.set(nullptr);
      if (end.empty()) w->kill(), w.reset();
    }
    if (end.size() < 5) end = {"S", late ? "sure" : err.empty() ? "coktu" : "hata", "0", hex(GetTickCount64() - t0), ""};
    out += line({"S", hex(p.pid), hex(p.parent), p.wide ? "64" : "32", narrow(p.path), end[1], end[2], end[3], end[4]}) + "\n";
    put(out + line({"I", hex(++done), hex(list.size())}) + "\n");
  }
}

int manager(const std::wstring& dir) {
  const ULONGLONG t0 = GetTickCount64();
  g_out = GetStdHandle(STD_OUTPUT_HANDLE);
  // Yönetici kapanınca işçiler de kapanır; hiçbiri bilgisayarın belleğini tüketemez
  const HANDLE job = CreateJobObjectW(nullptr, nullptr);
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION li{};
  li.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_DIE_ON_UNHANDLED_EXCEPTION | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
  li.ProcessMemoryLimit = kMemory;
  SetInformationJobObject(job, JobObjectExtendedLimitInformation, &li, sizeof li), AssignProcessToJobObject(job, GetCurrentProcess());

  std::vector<Target> targets;
  std::string own;
  Lines in = input();
  bool go = false;
  for (std::string s; !go && in.next(s);) {
    const auto v = fields(s);
    if (v[0] == "N" || v[0] == "G" || v[0] == "K") own += s + "\n";
    else if (v[0] == "T" && v.size() > 2 && !v[1].empty() && v[1].size() < 9 && v[1].find_first_not_of("0123456789ABCDEF") == v[1].npos) {
      auto has = [&](char c) { return v[2].find(c) != v[2].npos; };
      targets.push_back({(DWORD)num(v[1]), has('s'), has('d'), has('k'), std::exchange(own, {})});
    } else if (v[0] == "B") go = true;
  }
  if (!go) return 1;
  std::thread([in]() mutable {
    for (std::string s; in.next(s);) {}
    ExitProcess(3);  // isteyen vazgeçti
  }).detach();

  const auto list = choose(targets);
  if (std::any_of(targets.begin(), targets.end(), [](const Target& t) { return !t.pid; })) SetPriorityClass(GetCurrentProcess(), BELOW_NORMAL_PRIORITY_CLASS);  // işçilere de geçer
  put(line({"I", "0", hex(list.size())}) + "\n");
  std::wstring self(32768, 0);
  self.resize(GetModuleFileNameW(nullptr, self.data(), (DWORD)self.size()));
  const size_t many = std::min<size_t>(list.size(), std::clamp(std::thread::hardware_concurrency() / 2, 1u, 4u));
  std::atomic<size_t> next = 0, done = 0, found = 0;
  std::vector<Watch> watch(many);
  std::vector<std::thread> team;
  for (Watch& w : watch) team.emplace_back([&] { work(list, next, done, found, self, dir, w); });
  std::atomic<bool> over = false;
  std::thread guard([&] {
    for (; !over; Sleep(100))
      for (Watch& w : watch) w.look();
  });
  for (auto& t : team) t.join();
  over = true, guard.join();
  put(line({"E", hex(list.size()), hex(found), hex(GetTickCount64() - t0)}) + "\n");
  return 0;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
  if (argc < 2) return 1;
  // İşin yöneticiyi ayakta tutan parçaları beklemeden kapansın diye ExitProcess: girişi okuyan iş parçacığı hâlâ bekliyor
  ExitProcess((UINT)(argc > 2 && !wcscmp(argv[2], L"isci") ? worker(argv[1]) : manager(argv[1])));
}
