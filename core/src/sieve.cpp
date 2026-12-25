#include "nester/sieve.h"

#include <windows.h>

#include <atomic>
#include <condition_variable>
#include <filesystem>
#include <mutex>
#include <thread>

#include "../../suzgec/satir.h"
#include "link.h"
#include "nester/knowledge.h"

namespace nester {
namespace {

std::string fileOf(const std::string& p) { return p.substr(p.find_last_of("\\/") + 1); }
std::string low(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c += 32;
  return s;
}
std::string sizeText(u64 n) { return n < 1024 ? std::format("{} bayt", n) : n < (10u << 20) ? std::format("{} KB", n >> 10) : std::format("{} MB", n >> 20); }
std::string rights(u32 p) {
  switch (p & 0xFF) {
    case PAGE_EXECUTE: return "yalnız çalıştırılır";
    case PAGE_EXECUTE_READ: return "okunur, çalıştırılır";
    case PAGE_EXECUTE_READWRITE: return "okunur, yazılır, çalıştırılır";
    case PAGE_EXECUTE_WRITECOPY: return "okunur, yazılınca kopyalanır, çalıştırılır";
    case PAGE_READWRITE: return "okunur, yazılır";
    default: return std::format("koruma {:X}", p);
  }
}
// Windows'un denetim işlevleri: içleri değiştirildiyse denetim susturulmuştur
const char* silenced(const std::string& f) {
  for (const char* n : {"AmsiScanBuffer", "AmsiScanString", "AmsiOpenSession", "AmsiInitialize"})
    if (f == n) return "Windows'un zararlı yazılım denetimi (AMSI)";
  for (const char* n : {"EtwEventWrite", "EtwEventWriteFull", "EtwEventWriteEx", "EtwEventWriteTransfer", "NtTraceEvent", "ZwTraceEvent"})
    if (f == n) return "Windows'un olay kaydı (ETW)";
  return nullptr;
}
// Kendi kodunu çalışırken değiştiren .NET motoru
bool runtime(const std::string& file) { return file == "clr.dll" || file == "coreclr.dll" || file == "clrjit.dll" || file == "mscorwks.dll"; }
std::string join(const std::vector<std::string>& v, size_t most) {
  std::string r;
  for (size_t i = 0; i < v.size() && i < most; i++) r += (i ? ", " : "") + v[i];
  return v.size() > most ? r + std::format(" ve {} tane daha", v.size() - most) : r;
}
void once(std::vector<std::string>& v, std::string s) {
  if (!s.empty() && std::find(v.begin(), v.end(), s) == v.end()) v.push_back(std::move(s));
}
std::string place(const SievePatch& p) { return p.func.empty() ? std::format("+{:X}", p.rva) : p.func; }

}  // namespace

bool SieveScan::feed(std::string_view line) {
  const auto f = sieve::fields(line);
  auto at = [&](size_t i) { return i < f.size() ? f[i] : std::string(); };
  auto num = [&](size_t i) { return sieve::num(at(i)); };
  const std::string k = f[0];
  if (k == "B") {
    *this = {};
    total = 1;
  } else if (k == "I") {
    done = num(1), total = num(2);
  } else if (k == "U") {
    SieveFinding x{at(2), num(3), num(4), at(5), at(6), {}, {}};
    for (size_t i = 7; i < f.size(); i++)
      if (const size_t e = f[i].find('='); e != f[i].npos) x.more[f[i].substr(0, e)] = f[i].substr(e + 1);
    open_.push_back(std::move(x));
  } else if (k == "Y") {
    if (!open_.empty()) open_.back().patches.push_back({num(2), num(3), at(4), at(5), num(6), at(7), at(8)});
  } else if (k == "S") {
    SieveProcess p{(u32)num(1), (u32)num(2), at(3) == "64", at(4), at(5), at(8), num(6), num(7), std::move(open_)};
    open_.clear();
    std::stable_sort(p.found.begin(), p.found.end(), [&](const SieveFinding& a, const SieveFinding& b) { return note(p, a).level > note(p, b).level; });
    list.push_back(std::move(p));
  } else if (k == "E") {
    ms = num(3), over = true;
  } else if (k == "D") {  // öteki bilgisayardan getirilen döküm: eski yolu, yeni yolu (boşsa getirilemedi)
    for (SieveProcess& p : list)
      for (SieveFinding& x : p.found)
        if (x.dump == at(1)) x.dump = at(2);
  } else if (k == "X") {
    broken = at(1), over = true;
  } else {
    return false;
  }
  return true;
}

SieveNote SieveScan::note(const SieveProcess& p, const SieveFinding& f) {
  auto more = [&](const char* n) {
    const auto i = f.more.find(n);
    return i == f.more.end() ? std::string() : i->second;
  };
  const std::string file = fileOf(f.module), who = file.empty() ? "Bir modül" : file;
  const bool main = !f.module.empty() && low(f.module) == low(p.path);
  const u32 protect = (u32)sieve::num(more("koruma"));
  if (f.kind == "yerine")
    return main ? SieveNote{3, "İçinde başka bir program çalışıyor", std::format("Süreç {} adıyla görünüyor ama belleğindeki kod o dosyanın kodu değil: yerine başka bir program yüklenmiş ya da program kendini bütünüyle açmış.", file)}
                : SieveNote{3, who + " yerinde başka kod var", "Modülün adı ve yeri duruyor, içindeki kod ise diskteki dosyasıyla aynı değil: üzerine başka bir modül yazılmış."};
  if (f.kind == "gizli") {
    const std::string what = std::format("{} bit {}", more("bit"), more("dll") == "1" ? "DLL" : "program");
    std::string t = std::format("Bellekte, hiçbir dosyaya bağlı olmayan bir {} var ({}, {}).", what, sizeText(f.size), rights(protect));
    if (more("baslik") == "silinmis") t += " Başlığı silinmiş: gizlenmek istenmiş.";
    if (!(protect & 0xF0) && p.engine == ".NET") return {2, "Bellekten yüklenmiş " + what, t + " .NET programları bileşenlerini böyle yükleyebilir; paketli olanlar asıl programı böyle açar."};
    return {3, "Dosyası olmayan " + what, t};
  }
  if (f.kind == "kod") {
    const std::string t = std::format("Hiçbir dosyaya bağlı olmayan çalıştırılabilir bellek ({}, {}).", sizeText(f.size), rights(protect));
    if (const std::string b = more("kopru"); !b.empty()) return {0, "Kanca köprüsü", t + " Kancaların atladığı ara yer; varış: " + b + "."};
    if (!p.engine.empty()) return {1, "Çalışırken üretilmiş kod", t + " Programdaki " + p.engine + " motoru çalışırken kod üretir: büyük olasılıkla onundur."};
    if (more("is") == "1") return {3, "Dosyası olmayan kod iş parçacığı olarak çalıştırılmış", t + " Bir iş parçacığı burada başlatılmış."};
    if (!sieve::num(more("desen"))) return {1, "Dosyası olmayan çalıştırılabilir bellek", t + " Bilinen bir kod kalıbı yok; çalışırken üretilmiş küçük bir kod olabilir."};
    return {2, "Dosyası olmayan çalıştırılabilir kod", t + " Kabuk kodu (shellcode) ya da çalışırken üretilmiş kod."};
  }
  if (f.kind == "acilmis") return {2, who + " kodunu bellekte açmış", "Diskteki dosyada bu bölümün kodu yok, bellekte var: dosya paketli, kod çalışırken açılmış."};
  if (f.kind == "parca") {
    const std::string why = " " + more("neden") + " ";
    auto has = [&](const char* w) { return why.find(w) != why.npos; };
    const bool start = has(" baslangic "), inside = start || has(" simdiki ") || has(" donus ");
    const std::string t = std::format("{} numaralı iş parçacığı{}", sieve::num(more("is")), start ? " dosyası olmayan koddan başlatılmış." : inside ? " dosyası olmayan kodu çalıştırıyor." : "nın çağrı yığını beklenenden farklı.");
    return {!p.engine.empty() || (!inside && !has(" yigin ")) ? 1 : start ? 3 : 2, inside ? "Dosyası olmayan kodu çalıştıran iş parçacığı" : "Olağan dışı çağrı yığını", t};
  }
  if (f.kind == "esleme") {
    const std::string real = more("dosya");
    const bool moved = low(fileOf(real)) == low(file);
    return {more("ana") == "1" && !moved ? 2 : 1, who + " başka bir dosyadan yüklenmiş", std::format("Süreç {} yazıyor, bellekteki dosya ise {}. Dosya program çalışırken yenilendiyse olağandır.", f.module, real)};
  }
  if (f.kind == "dosyasiz") return {main ? 2 : 1, who + " dosyası okunamadı", "Diskteki dosyası silinmiş, taşınmış ya da izin yok; belleğiyle karşılaştırılamadı."};
  if (f.kind == "baslik") {
    const std::string w = more("ne");
    return {w == "bozuk" || w.find("giris") != w.npos ? 2 : 1, who + " başlığı değiştirilmiş", w == "bozuk" ? "Modülün bellekteki başlığı bozuk." : "Bellekteki program başlığı diskteki dosyadan farklı."};
  }
  // yama, iat
  const bool iat = f.kind == "iat";
  std::vector<std::string> lost, own, other, from, off;
  size_t plain = 0;
  for (const SievePatch& x : f.patches) {
    if (const char* s = silenced(x.func); s && !iat) once(off, s);
    if (!x.to) { plain++; continue; }
    if (x.side.empty()) once(lost, place(x));
    else if (x.side == "kendi") once(own, place(x));
    else if (x.side == "baska") once(other, place(x)), once(from, x.where.substr(0, x.where.find('!')));
  }
  const std::string head = iat ? who + " içe aktarmaları yönlendirilmiş" : who + " işlevleri kancalanmış";
  if (!off.empty()) return {3, join(off, 2) + " susturulmuş", who + " içindeki işlevleri bellekte değiştirilmiş; bu denetim programda artık çalışmıyor."};
  if (!lost.empty() && !p.engine.empty() && runtime(low(file))) return {1, who + " kendi kodunu değiştirmiş", p.engine + " motoru çalışırken kendi kodunu ayarlar."};
  if (!lost.empty()) return {p.engine == "V8" ? 1 : 2, head, "Dosyası olmayan koda gidiyor: " + join(lost, 6) + "."};
  if (!other.empty()) return {1, head, join(from, 3) + " araya girmiş: " + join(other, 6) + "."};
  if (!own.empty()) return {1, head, "Programın kendisi yapmış: " + join(own, 6) + "."};
  if (iat) return {0, head, "Windows'un kendi modüllerine gidiyor."};
  return {1, who + " kodu bellekte değişmiş", std::format("Diskteki dosyadan {} yerde farklı.", std::max<size_t>(plain, (size_t)sieve::num(more("sayi"))))};
}
int SieveScan::level(const SieveProcess& p) { return p.found.empty() ? 0 : note(p, p.found[0]).level; }  // önem sırasında dururlar
std::string SieveScan::stateText(const SieveProcess& p) {
  return p.state == "tamam" ? "" : p.state == "izin" ? "izin verilmedi" : p.state == "yok" ? "kapanmış" : p.state == "sure" ? "çok uzun sürdü" : p.state == "coktu" ? "taranırken tarayıcı çöktü" : "taranamadı";
}

std::string SieveScan::text(int least, size_t most) const {
  std::string r;
  size_t looked = 0, denied = 0, shown = 0, bad = 0;
  std::map<std::string, size_t> quiet;
  for (const SieveProcess& p : list) {
    looked += p.state == "tamam", denied += p.state == "izin", bad += level(p) >= 2;
    if (level(p) < least) {
      if (level(p) == 1) quiet[fileOf(p.path)]++;
      continue;
    }
    if (shown++ >= most) continue;
    r += std::format("{} {}  {}{}\n", p.pid, fileOf(p.path), p.x64 ? "64 bit" : "32 bit", list.size() > 1 ? "  " + p.path : "");
    for (const SieveFinding& f : p.found) {
      const SieveNote n = note(p, f);
      if (n.level < std::min(least, 1)) continue;
      r += std::format("  {} {}  {:X}\n      {}\n", n.level >= 3 ? "[!!]" : n.level == 2 ? "[!] " : "[ ] ", n.title, f.at, n.text);
      size_t i = 0;
      if (least < 2)
        for (const SievePatch& x : f.patches) {
          if (!x.to && x.func.empty()) continue;
          if (i++ == 12) { r += "      ...\n"; break; }
          r += std::format("      {}{}\n", place(x), x.to ? " -> " + (x.where.empty() ? std::format("{:X}", x.to) : x.where) : " değiştirilmiş");
        }
      if (!f.dump.empty()) r += "      döküm: " + f.dump + "\n";
    }
  }
  if (shown > most) r += std::format("... ve {} süreç daha\n", shown - most);
  std::string h;
  if (!broken.empty()) h = broken == "vazgecildi" ? "Bellek denetimi yarıda bırakıldı.\n" : broken == "sure" ? "Bellek denetimi çok uzun sürdüğü için kesildi.\n" : "Bellek denetimi tamamlanamadı.\n";
  else if (!over) h = std::format("Bellek denetimi sürüyor: {} / {}\n", done, total);
  if (list.size() == 1 && list[0].state != "tamam") h += std::format("Bellek denetimi: {} {}.\n", fileOf(list[0].path), stateText(list[0]));
  else if (looked) h += std::format("Bellek denetimi: {} süreç denetlendi, {}.\n", looked, bad ? std::format("{} süreçte şüpheli kod var", bad) : "dosyasında olmayan şüpheli kod bulunmadı");
  if (denied && list.size() > 1) h += std::format("{} sürece Windows izin vermedi; Neşter yönetici olarak açılırsa onlara da bakılır.\n", denied);
  if (!quiet.empty()) {
    std::vector<std::string> v;
    for (auto& [n, c] : quiet) v.push_back(c > 1 ? std::format("{} ({})", n, c) : n);
    r += std::format("Olağan görünen değişiklikler (tarayıcı korumaları, sürücüler, .NET): {}\n", join(v, 12));
  }
  return h + r;
}

// ---------------------------------------------------------------- bu bilgisayarda

std::wstring sieveFolder() { return userFolder() + L"\\dökümler"; }

struct Sieve::Impl {
  mutable std::mutex m;
  mutable std::condition_variable cv;
  SieveScan scan;
  std::shared_ptr<HelperProcess> p;
  std::thread t;
  bool busy = false, stopped = false;
  std::atomic<u64> version = 0;
  std::function<void()> changed;

  void read() {
    std::string buf;
    std::vector<char> b(1 << 16);
    auto tell = [&] {
      version++;
      std::function<void()> f;
      { std::lock_guard l(m); f = changed; }
      if (f) f();
    };
    for (int k; (k = p->read(b.data(), (int)b.size())) > 0; tell()) {
      buf.append(b.data(), (size_t)k);
      size_t at = 0;
      std::lock_guard l(m);
      for (size_t e; (e = buf.find('\n', at)) != buf.npos; at = e + 1) scan.feed(std::string_view(buf).substr(at, e - at));
      buf.erase(0, at);
      if (scan.over) break;
    }
    {
      std::lock_guard l(m);
      if (!scan.over) scan.feed(stopped ? "X\tvazgecildi" : "X\tcoktu");
      busy = false;
    }
    cv.notify_all(), tell();
  }
};

Sieve::Sieve() : i_(std::make_unique<Impl>()) {}
Sieve::~Sieve() {
  onChange(nullptr);
  stop();
}
bool Sieve::start(u32 pid, bool family, bool dump, std::string& err) {
  stop();
  Impl& I = *i_;
  const std::wstring exe = moduleDir() + L"\\x64dbg\\x64\\nester-suzgec64.exe";
  std::error_code ec;
  if (!std::filesystem::exists(exe, ec)) return err = "bellek denetimi parçası bulunamadı: " + toUtf8(exe), false;
  if (dump) std::filesystem::create_directories(sieveFolder(), ec);
  auto p = std::make_shared<HelperProcess>();
  if (!p->start(exe, sieveFolder(), err)) return false;
  const std::string ask = std::format("T\t{:X}\t{}{}\nB\n", pid, family ? "s" : "", dump ? "d" : "");
  if (p->write(ask.data(), (int)ask.size()) != (int)ask.size()) return err = "bellek denetimi parçası açılmadı", false;
  std::lock_guard l(I.m);
  I.scan = {}, I.scan.total = 1, I.p = p, I.busy = true, I.stopped = false, I.version++;
  I.t = std::thread([this] { i_->read(); });
  return true;
}
void Sieve::stop() {
  Impl& I = *i_;
  {
    std::lock_guard l(I.m);
    I.stopped = true;
    if (I.p && I.busy) I.p->kill();
  }
  if (I.t.joinable()) I.t.join();
}
bool Sieve::busy() const {
  std::lock_guard l(i_->m);
  return i_->busy;
}
bool Sieve::wait(int ms) const {
  std::unique_lock l(i_->m);
  return i_->cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return !i_->busy; });
}
SieveScan Sieve::get() const {
  std::lock_guard l(i_->m);
  return i_->scan;
}
u64 Sieve::version() const { return i_->version; }
void Sieve::onChange(std::function<void()> f) {
  std::lock_guard l(i_->m);
  i_->changed = std::move(f);
}

}  // namespace nester
