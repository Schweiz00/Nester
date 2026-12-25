// Çalıştırma ve hata ayıklama komutları: komut satırı, betikler ve yapay zekâ bağlantısı kullanır
#include <chrono>
#include <filesystem>

#include "link.h"
#include "live.h"

namespace nester {
namespace {
std::string wordOf(std::string& s) {
  size_t i = 0;
  while (i < s.size() && isspace((u8)s[i])) i++;
  std::string r;
  if (i < s.size() && s[i] == '"') {
    for (i++; i < s.size() && s[i] != '"'; i++) r += s[i];
    i = std::min(i + 1, s.size());
  } else {
    while (i < s.size() && !isspace((u8)s[i])) r += s[i++];
  }
  while (i < s.size() && isspace((u8)s[i])) i++;
  s.erase(0, i);
  return r;
}
std::string clip(std::string s, size_t n) {
  if (s.size() <= n) return s;
  while (n && ((u8)s[n] & 0xC0) == 0x80) n--;
  return s.substr(0, n) + "…";
}
}  // namespace

extern const char* const kRunHelp;
const char* const kRunHelp =
    "calistir [SÜRE] [ARGÜMAN...]  dosyayı çalıştırır, değerleri toplar, bitince özetini yazar (süre saniye; varsayılan 20)\n"
    "calisma                     toplananların özeti: ne yaptı, hangi metinler belirdi, hangi tuzaklara girdi\n"
    "calisma-sil                 toplananları siler\n"
    "olaylar [N]                 son N olay, zaman sırasıyla\n"
    "degerler ADRES              bir çağrıda ya da fonksiyonda görülen değerler\n"
    "baslat [ARGÜMAN...]         dosyayı başlatır, giriş noktasında durur; ardından:\n"
    "devam [SÜRE] | dur | gir [N] | gec [N] | cik | git-kadar ADRES | bitir\n"
    "bekle [SÜRE]                durana ya da bitene dek bekler (saniye)\n"
    "baglan PID|AD               çalışan sürece bağlanır, durdurmaz; birak kapatmadan ayrılır. surecler [SÜZGEÇ]: çalışan programlar\n"
    "bellek-denetle [PID|AD]     bellekte dosyasında olmayan kod arar, bulduğunu dosyaya çıkarır; hepsi [ayrintili]: bütün süreçler\n"
    "uzak ADRES ŞİFRE [YOL]      programı bundan sonra öteki bilgisayarda çalıştırır: orada nester-uzak.exe açık olmalı, adresi ve şifreyi o gösterir.\n"
    "                            Dosya oraya kendiliğinden gönderilir; YOL: dosya orada zaten varsa yolu. uzak kapat: yine bu bilgisayarda\n"
    "girdi METİN                 programa klavyeden yazılmış gibi bir satır yollar\n"
    "cagir FONKSİYON(DEĞER, ...) programın bir fonksiyonunu istenen değerlerle çağırır; dönüş değerini, değişen yerleri, içinde yapılan çağrıları yazar.\n"
    "                            Program çalışmıyorsa kendisi başlatır (main'in başında, DLL'de yüklenince durur). API de çağrılır: cagir GetTickCount()\n"
    "                            DEĞER: 5, 0x1F, 3.14, 'c', \"metin\", L\"geniş\", std::string(\"nesne\"), ad ya da adres, {01 02} baytlar, {5, 3} dizi, [64] boş yer, &5 sayıya gösterge,\n"
    "                            null, rcx ya da rsp+8, 1..20 aralık (her sayı için ayrı çağrı)\n"
    "                            Başına: gir (fonksiyonun ilk komutunda durur), yeni (ayrı iş parçacığında), 30sn (süre; yoksa 10). cagir-birak: bitmeyen çağrıdan vazgeçer\n"
    "durum                       nerede durduğu, yazmaçlar, sıradaki komutlar\n"
    "yazmac [AD DEĞER]           yazmaçları gösterir ya da değiştirir\n"
    "bellek ADRES [BOY]          çalışan programın belleği; bellek-yaz ADRES BAYTLAR değiştirir\n"
    "bellek-ara BAYTLAR|\"METİN\"  çalışan bellekte arar (?? herhangi bayt)\n"
    "kes ADRES [KOŞUL]           durma noktası; kes-sil ADRES kaldırır; kesler listeler\n"
    "kes-yaz ADRES METİN         durmadan günlüğe yazar: \"değer {rcx}, metin {s:rdx}\"\n"
    "izle ADRES [BOY] [oku]      adrese yazan (oku: okuyan da) komutları bulur, programı durdurmaz; izle-sil ADRES bırakır\n"
    "tara [TÜR] SAYI|?           bellekte bir sayının yerini arar; TÜR: 1 2 4 8 bayt, f float, d double (yoksa 4); ?: değeri bilinmiyor\n"
    "tara-yine SAYI|degisti|ayni|artti|azaldi   program sayıyı değiştirdikten sonra kalanları daraltır; tara-liste [N]: kalanlar\n"
    "sayi-yaz ADRES [TÜR] SAYI   belleğe sayı yazar\n"
    "yigin | moduller | isler | harita    çağrı yığını, yüklü modüller, iş parçacıkları, bellek haritası\n"
    "kayit-al [ADET] [SÜREsn] [gir] [kitaplik|sistem] [KOŞUL]   durduğu yerden adım adım yürütüp her komutu yazar: hangi değer nereden geldi\n"
    "                            gir: çağrıların içine de; kitaplik: hazır kitaplık koduna, sistem: Windows'un koduna da; KOŞUL: orada durur (rax==5); süre 60sn\n"
    "kayit [BAŞ [ADET]]          kaydın satırları; kayit-ara DEĞER o değerin belirdiği adımlar\n"
    "olayda-dur [AD [kapat]]     TLS, DLL, iş parçacığı, istisna gibi olaylarda durur; adsız: liste\n"
    "semboller MODÜL [SÜZGEÇ]    yüklü bir modülün adları\n"
    "tutamaclar [SÜZGEÇ] | pencereler | baglantilar | seh    programın açtığı dosyalar, pencereler, bağlantılar\n"
    "x64dbg KOMUT                x64dbg'nin kendi komutu; gunluk [N] son satırları, sonuclar [NO [SÜZGEÇ]] bulduklarını gösterir\n"
    "betik-calistir DOSYA        x64dbg betiğini çalıştırır\n"
    "eklenti [YOL|AD]            x64dbg eklentisi yükler (adsız: Neşter'le gelenler); menuler eklentilerin menüsü, menu NO tıklar\n";

RunInfo runInfo(const Session& s) {
  const RunData& R = *s.run;
  RunInfo r;
  r.runs = R.runs();
  if (const auto t = R.titles(); !t.empty()) r.title = t.back();
  for (auto& f : s.program->funcs) {
    if (f.thunk || !RunData::own(s, f.va)) continue;
    const auto [n, t] = R.coverage(f);
    r.funcs++, r.funcsRan += n != 0, r.blocksRan += n, r.blocks += t;
  }
  std::unordered_set<std::string> seenModule, seenFault;
  bool started = false;
  for (auto& e : R.events()) {
    r.ms = std::max(r.ms, e.ms);
    if (e.kind == RunEvent::Start) started = false, r.exit.clear();
    else if (e.kind == RunEvent::Call || e.kind == RunEvent::Enter) started = true, r.calls += e.kind == RunEvent::Call;
    else if (e.kind == RunEvent::Module && started && seenModule.insert(e.text).second) r.modules.push_back(e.text);
    else if (e.kind == RunEvent::Exit) r.exit = e.at > 0xFFFF ? std::format("0x{:X}", e.at) : std::to_string(e.at);
    else if (e.kind == RunEvent::Debug) r.prints.push_back(e.text);
    else if (e.kind == RunEvent::Exception) {
      RunInfo::Fault x;
      x.at = e.at, x.inside = e.sample != 0, x.code = e.text.substr(0, e.text.find(';'));
      if (x.code.ends_with('!')) x.last = true, x.code.pop_back();
      if (seenFault.insert(std::format("{}{:X}{}", x.code, x.at, x.last)).second) r.faults.push_back(std::move(x));
    }
  }
  return r;
}

std::string Session::runSummary(size_t most) const {
  const RunData& R = *run;
  const Program& P = *program;
  std::string out;
  if (R.empty() || !R.runs()) return "Bu dosya daha çalıştırılmadı.\n";
  auto where = [&](u64 at) {
    const int f = P.functionContaining(at);
    return f < 0 ? std::format("{:X}", at) : functionName((u32)f) + (at == P.funcs[(size_t)f].va ? "" : std::format("+0x{:X}", at - P.funcs[(size_t)f].va));
  };
  const RunInfo I = runInfo(*this);
  out += std::format("Çalıştırma: {}{}\n", I.title, I.runs > 1 ? std::format(" (toplam {} kayıt)", I.runs) : "");
  if (!I.exit.empty()) out += "Çıkış kodu: " + I.exit + "\n";
  out += std::format("Yürüyen kod: kendi fonksiyonlarından {} / {}, bloklarından {} / {}\n", I.funcsRan, I.funcs, I.blocksRan, I.blocks);
  auto list = [&](const std::string& head, size_t n, const std::function<std::string(size_t)>& f) {
    if (!n) return;
    out += "\n" + head + "\n";
    for (size_t i = 0; i < n && i < most; i++) out += "  " + f(i) + "\n";
    if (n > most) out += std::format("  ... {} tane daha\n", n - most);
  };
  const auto did = R.behaviour(*this);
  list("Ne yaptı:", did.size(), [&](size_t i) { return clip(did[i].text, 200) + "   [" + where(did[i].at) + "]"; });
  if (const SieveScan scan = R.sieve(); !scan.empty()) out += "\n" + scan.text(1, most);
  const auto texts = R.texts(*this);
  list("Dosyada olmayan, çalışırken beliren metinler:", texts.size(), [&](size_t i) { return (texts[i].wide ? "L\"" : "\"") + cEscape(clip(texts[i].text, 160)) + "\"   [" + where(texts[i].at) + "]"; });
  const auto traps = R.tricks(*this);
  list("İncelemeyi zorlaştıran denemeler:", traps.size(), [&](size_t i) { return traps[i].t.title + ": " + traps[i].t.detail + (traps[i].live ? "  (yalnız çalışırken görüldü)" : "") + "   [" + where(traps[i].t.at) + "]"; });
  list("Çalışırken yüklenen modüller:", I.modules.size(), [&](size_t i) { return I.modules[i]; });
  list("İstisnalar:", I.faults.size(), [&](size_t i) { return I.faults[i].code + " " + (I.faults[i].inside ? where(I.faults[i].at) : std::format("{:X}", I.faults[i].at)) + (I.faults[i].last ? "  (yakalanmadı, program bundan kapandı)" : ""); });
  list("Hata ayıklayıcıya yazdıkları:", I.prints.size(), [&](size_t i) { return clip(I.prints[i], 200); });
  if (const std::string o = R.output(); !o.empty()) out += "\nProgramın çıktısı:\n" + clip(o, 4000) + (o.ends_with('\n') ? "" : "\n");
  return out;
}

bool Session::saveRun() const {
  static std::mutex one;  // bir komut bitirirken pencere de kapanıyor olabilir
  const std::wstring p = runPath();
  if (img->live || run->empty()) return false;
  std::lock_guard l(one);
  makeFolder(p.substr(0, p.rfind(L'\\')));
  return run->save(p);
}

bool Session::runCommand(const std::string& cmd, std::string a, std::string& out, bool& known) {
  const Program& P = *program;
  Debugger& D = debugger();
  known = true;
  auto fail = [&](const std::string& s) { return out = s, false; };
  auto say = [&](const std::string& s) { return out = s, true; };
  // Ad ya da adres -> çalışan adres. Dosya adresi ise çalışan karşılığına çevrilir, değilse olduğu gibi kullanılır
  auto live = [&](u64& at) {
    const std::string w = wordOf(a);
    if (w.empty()) return fail("adres ya da ad gerekli");
    u64 va = 0;
    if (P.find(w, va) && img->contains(va)) return at = D.data().toLive(va) ? D.data().toLive(va) : va, true;
    char* e = nullptr;
    at = strtoull(w.c_str(), &e, 16);
    if (!*e) return true;
    const auto v = D.alive() ? D.evaluate(w, this) : std::nullopt;  // rsp+8, kernel32.Sleep
    return v ? (at = *v, true) : fail("bulunamadı: " + w);
  };
  auto name = [&](u64 at) { return liveName(*this, D, at); };
  auto listing = [&](u64 ip, int count) {
    std::string s;
    std::vector<u8> ok;
    const auto b = D.read(ip, (size_t)count * 15, &ok);
    const u64 va = D.data().toFile(ip);
    size_t i = 0;
    for (int k = 0; k < count && i < b.size() && ok[i]; k++) {
      x86::Insn in;
      if (!x86::decode(b.data() + i, b.size() - i, (va ? va : ip) + i, img->x64, in)) break;
      if (va) toFileInsn(D.data(), img->x64, in);
      s += std::format("{} {:X}  {}\n", k ? "  " : "=>", (va ? va : ip) + i, va ? x86::format(in, P.formatOptions()) : x86::format(in));
      i += in.len;
    }
    return s;
  };
  auto state = [&] {
    std::string s;
    if (D.state() != Debugger::State::Paused) {
      s = std::string("Program ") + debugStateName(D.state());
      if (D.where().why == "koptu") s += ": " + stopText(D.where());
      if (const auto c = D.exitCode()) s += std::format(", çıkış kodu {}", *c > 0xFFFF ? std::format("0x{:X}", *c) : std::to_string(*c));
      return s + "\n";
    }
    const DebugStop w = D.where();
    s = "Durdu: " + stopText(w) + ", " + name(w.at) + "\n";
    if (const auto r = D.registers()) {
      int n = 0;
      for (auto& [k, v] : r->r) s += std::format("{}={:X}{}", k, v, ++n % 8 ? "  " : "\n");
      if (n % 8) s += "\n";
      for (auto& x : D.next(*this, *r)) s += "   " + clip(x, 300) + "\n";
    }
    return s + listing(w.at, 8);
  };
  // Durana, bitene, süre dolana ya da vazgeçilene dek bekler
  auto wait = [&](long long ms) {
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
      if (D.wait((int)std::clamp<long long>(left, 0, 200))) return true;
      if (left <= 0 || interrupt) return false;
    }
  };
  auto settle = [&](int ms) { return wait(ms), say((D.paused() && D.where().why == "cagri" ? callText(*this, D) : std::string()) + state()); };
  std::string err;
  auto low = [](std::string s) {
    for (char& c : s) c = (char)tolower((u8)c);
    return s;
  };
  if (cmd == "uzak") {
    const DebugRemote now = D.remote();
    if (a.empty()) return say(now.on() ? "Programlar " + now.host + " adresindeki bilgisayarda çalışır" + (now.path.empty() ? "" : ", yolu: " + now.path) : "Programlar bu bilgisayarda çalışır");
    if (D.alive()) return fail("program çalışıyor; önce bitir");
    if (a == "kapat") return D.setRemote({}), say("Programlar bu bilgisayarda çalışır");
    const DebugRemote r = parseRemote(a);
    std::string about;
    if (!Debugger::tryRemote(r, about, err)) return fail(err);
    D.setRemote(r);
    return say("Bağlanıldı: " + about + ". Program bundan sonra orada çalışır");
  }
  if (cmd == "surecler") {
    const auto v = D.processes(err);
    if (!err.empty()) return fail(err);
    for (auto& p : v)
      if (const std::string q = low(a); low(p.name).find(q) != std::string::npos || low(p.title).find(q) != std::string::npos) out += std::format("{:<7} {}  {}{}\n", p.pid, p.x64 ? "64" : "32", p.name, p.title.empty() ? "" : "  \"" + p.title + "\"");
    return !out.empty() || fail("böyle bir program çalışmıyor");
  }
  if (cmd == "bellek-denetle") {  // [süreç no | ad | hepsi] [ayrıntı]
    const std::string what = low(wordOf(a));
    const bool deep = low(a).find("ayr") != a.npos, all = what == "hepsi";
    if (what.empty() || (all && !D.place().empty() && D.alive())) {
      if (!D.alive()) {
        const SieveScan last = run->sieve();
        return last.empty() ? fail("program çalışmıyor; çalışan başka programlar için süreç numarası, ad ya da hepsi yaz") : say(last.text(1));
      }
      if (!D.inspect(all, err)) return fail(err);
      return say(run->sieve().text(all && !deep ? 2 : 1));
    }
    u32 pid = 0;
    if (!all && what.find_first_not_of("0123456789") == what.npos) {
      pid = (u32)strtoul(what.c_str(), nullptr, 10);
    } else if (!all) {
      std::string many;
      for (auto& p : processList())
        if (const std::string n = low(toUtf8(p.name)); n == what || n == what + ".exe") many += (many.empty() ? "" : ", ") + std::to_string(p.pid), pid = p.pid;
      if (many.empty()) return fail("böyle bir program çalışmıyor: " + what);
      if (many.find(',') != many.npos) return fail("bu addan birkaç tane çalışıyor, numarasını yaz: " + many);
    }
    if (!all && !pid) return fail("süreç numarası, ad ya da hepsi gerekli");
    Sieve look;
    if (!look.start(pid, !all, !all, err)) return fail(err);
    while (!look.wait(200))
      if (interrupt) look.stop();
    return say(look.get().text(all && !deep ? 2 : 1));
  }
  if (cmd == "baglan") {
    if (D.alive()) return fail("program zaten çalışıyor; önce bitir");
    RunOptions o;
    if (a.empty()) return fail("süreç numarası ya da adı gerekli (surecler listeler)");
    if (a.find_first_not_of("0123456789") == a.npos) {
      o.pid = (u32)strtoul(a.c_str(), nullptr, 10);
    } else {
      std::string many;
      for (auto& p : D.processes(err))
        if (const std::string n = low(p.name), q = low(a); n == q || n == q + ".exe") many += (many.empty() ? "" : ", ") + std::to_string(p.pid), o.pid = p.pid;
      if (!err.empty()) return fail(err);
      if (many.empty()) return fail("böyle bir program çalışmıyor: " + a);
      if (many.find(',') != many.npos) return fail("bu addan birkaç tane çalışıyor, numarasını yaz: " + many);
    }
    if (prepareRun) prepareRun(o);
    return D.start(*this, o, err) ? settle(300) : fail(err);
  }
  if (cmd == "calistir" || cmd == "baslat") {
    if (D.alive()) return fail("program zaten çalışıyor; önce bitir");
    int sec = 20;
    if (cmd == "calistir" && !a.empty() && isdigit((u8)a[0])) sec = std::clamp(atoi(wordOf(a).c_str()), 1, 3600);
    RunOptions o;
    if (img->dll) o.call = toWide(a);
    else o.args = toWide(a);
    o.stopAtEntry = cmd == "baslat";
    if (prepareRun) prepareRun(o);
    if (!D.start(*this, o, err)) return fail(err);
    if (o.stopAtEntry) return settle(20000);
    const auto end = std::chrono::steady_clock::now() + std::chrono::seconds(sec);
    bool timeUp = false;
    std::string stops;
    while (D.state() != Debugger::State::Ended && D.state() != Debugger::State::Idle) {
      const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(end - std::chrono::steady_clock::now()).count();
      if (left <= 0) { timeUp = true; break; }
      if (interrupt) break;
      if (wait(left) && D.paused()) {  // yakalanmamış istisna ya da eskiden kalma durma noktası
        if (stops.size() < 1000) stops += "Durdu: " + stopText(D.where()) + ", " + name(D.where().at) + "\n";
        if (!D.run(err)) break;
      }
    }
    D.stop();
    saveRun();
    return say((timeUp ? std::format("{} saniye doldu, program kapatıldı.\n", sec) : std::string()) + stops + runSummary());
  }
  if (cmd == "calisma") return say(runSummary(a.empty() ? 40 : (size_t)std::max(1, atoi(a.c_str()))));
  if (cmd == "calisma-sil") return run->clear(), removeFile(runPath()), true;
  if (cmd == "olaylar") {
    const size_t n = a.empty() ? 60 : (size_t)std::max(1, atoi(a.c_str())), all = run->eventCount();
    for (RunEvent e : run->events(all > n ? all - n : 0)) {
      std::string t;
      if (e.kind == RunEvent::Call || e.kind == RunEvent::Enter) {
        const auto v = e.kind == RunEvent::Call ? run->callsAt(e.at) : run->entriesOf(e.at);
        if (e.sample >= v.size()) continue;
        t = e.kind == RunEvent::Call ? run->showCall(*this, e.at, v[e.sample]) : "girdi: " + P.label(e.at);
      } else {
        static const char* const k[] = {"", "", "modül", "modül çıkarıldı", "iş parçacığı", "iş parçacığı bitti", "istisna", "hata ayıklayıcıya", "çıktı", "başladı", "bitti", ""};
        x86::Insn in;
        const int f = e.kind == RunEvent::Watch ? P.functionContaining(e.at) : -1;
        if (f >= 0) e.at = P.insnAt(e.at);
        if (e.kind == RunEvent::Watch) t = watchText(e) + ": " + (f >= 0 ? functionName((u32)f) + "  " : "") + (f >= 0 && P.decode(e.at, in) ? x86::format(in, P.formatOptions()) : D.addressName(e.at));
        else t = std::string(k[e.kind]) + " " + (e.at ? std::format("{:X} ", e.at) : "") + cEscape(clip(e.text, 200));
      }
      out += std::format("{:9.2f}  {:5}  {:X}  {}\n", e.ms, e.tid, e.kind == RunEvent::Call || e.kind == RunEvent::Watch ? e.at : 0, clip(t, 300));
    }
    return true;
  }
  if (cmd == "degerler") {
    u64 va = 0;
    const std::string w = wordOf(a);
    if (!P.find(w, va)) return fail("bulunamadı: " + w);
    for (auto& x : run->callsAt(va)) out += std::format("{:9.2f}  {}\n", x.ms, run->showCall(*this, va, x));
    for (auto& x : run->entriesOf(va)) {
      CallUse c;
      out += std::format("{:9.2f}  {}", x.ms, P.label(va)) + "(";
      size_t i = 0;
      for (auto& v : x.args) out += (i++ ? ", " : "") + run->show(*this, v);
      out += ")" + (x.back && x.ret.type != 'v' ? " = " + run->show(*this, x.ret) : std::string()) + "\n";
    }
    return !out.empty() || fail("orada görülen değer yok");
  }
  if (cmd == "cagir") {
    bool stopped = false;
    const bool ok = callCommand(*this, a, out, stopped);
    if (stopped) out += state();
    return ok;
  }
  if (cmd == "cagir-birak") {
    if (D.state() == Debugger::State::Running) D.pause(err), D.wait(8000);
    return D.dropCall(err) ? say(callText(*this, D)) : fail(err);
  }
  if (cmd == "durum") return say(state());
  if (cmd == "bitir") return D.stop(), saveRun(), say(state());
  if (cmd == "bekle") return settle(a.empty() ? 5000 : atoi(a.c_str()) * 1000);
  if (cmd == "birak") return D.detach(err) ? (D.wait(5000), saveRun(), say(state())) : fail(err);
  if (cmd == "girdi") return D.input(a + "\r\n") || fail("program girdi beklemiyor");
  if (cmd == "devam") return D.run(err) ? settle(a.empty() ? 5000 : atoi(a.c_str()) * 1000) : fail(err);
  if (cmd == "dur") return D.pause(err) ? settle(8000) : fail(err);
  if (cmd == "gir") return D.stepInto(err, std::max(1, atoi(a.c_str()))) ? settle(10000) : fail(err);
  if (cmd == "gec") return D.stepOver(err, std::max(1, atoi(a.c_str()))) ? settle(10000) : fail(err);
  if (cmd == "cik") return D.stepOut(err) ? settle(10000) : fail(err);
  u64 at = 0;
  if (cmd == "git-kadar") return live(at) && (D.runTo(at, err) ? settle(20000) : fail(err));
  if (cmd == "yazmac") {
    if (!a.empty()) {
      const std::string r = wordOf(a);
      u64 v = 0;
      if (!live(v)) return false;
      return D.setRegister(r, v, err) || fail(err);
    }
    const auto r = D.registers();
    if (!r) return fail("program durmuş olmalı");
    std::vector<u64> v;
    for (auto& [k, x] : r->r) v.push_back(x);
    const auto m = D.explain(*this, v, r->sp());
    for (size_t i = 0; i < v.size(); i++) out += std::format("{:7} {:X}  {}\n", r->r[i].first, v[i], r->r[i].first == "eflags" ? flagText(v[i]) : r->r[i].first == "hata" ? errorText(v[i]) : clip(m[i].text, 200));
    return true;
  }
  if (cmd == "bellek") {
    if (!live(at)) return false;
    const size_t n = std::clamp<size_t>(a.empty() ? 64 : strtoul(a.c_str(), nullptr, 0), 1, 1 << 16);
    std::vector<u8> ok;
    const auto b = D.read(at, n, &ok);
    if (b.empty() || std::none_of(ok.begin(), ok.end(), [](u8 x) { return x; })) return fail("bu adres okunamıyor");
    for (size_t i = 0; i < b.size(); i += 16) {
      std::string h, t;
      for (size_t k = i; k < std::min(b.size(), i + 16); k++) h += ok[k] ? std::format("{:02X} ", b[k]) : "?? ", t += b[k] >= 0x20 && b[k] < 0x7F ? (char)b[k] : '.';
      out += std::format("{:X}  {:48} {}\n", at + i, h, t);
    }
    return true;
  }
  if (cmd == "bellek-yaz") {
    if (!live(at)) return false;
    std::vector<u8> b;
    std::string h;
    for (char c : a)
      if (isxdigit((u8)c)) h += c;
    for (size_t i = 0; i + 1 < h.size(); i += 2) b.push_back((u8)strtoul(h.substr(i, 2).c_str(), nullptr, 16));
    if (b.empty()) return fail("yazılacak baytlar gerekli: 90 90");
    return D.write(at, b, err) || fail(err);
  }
  if (cmd == "bellek-ara") {
    std::string p = a;
    if (p.size() > 2 && p.front() == '"' && p.back() == '"') {
      std::string h;
      for (char c : p.substr(1, p.size() - 2)) h += std::format("{:02X}", (u8)c);
      p = h;
    }
    for (u64 x : D.find(p, 200, false)) out += name(x) + "\n";
    return !out.empty() || fail("bulunamadı");
  }
  if (cmd == "kes-yaz") {
    const std::string w = wordOf(a);
    u64 va = 0;
    if (a.empty()) return fail("yazılacak metin gerekli");
    if (P.find(w, va) && img->contains(va)) return setStop(va, Overrides::Stop{true, true, "", a}), true;
    const std::string text = a;
    a = w;
    return live(at) && (D.setBreak(at, "", text, true, err, this) || fail(err));
  }
  if (cmd == "kes" || cmd == "kes-sil") {  // dosyanın içindeyse notlarda da durur, sonraki çalıştırmada kendiliğinden konur
    const std::string all = a;
    const std::string w = wordOf(a);
    u64 va = 0;
    if (P.find(w, va) && img->contains(va)) {
      if (cmd == "kes") setStop(va, Overrides::Stop{true, false, a, ""});
      else setStop(va, std::nullopt);
      return true;
    }
    a = all;
    return live(at) && (cmd == "kes" ? D.setBreak(at, a, "", false, err, this) : D.clearBreak(at, err)) ? true : fail(err.empty() ? out : err);
  }
  if (cmd == "kesler") {
    if (!D.alive())
      for (auto& [va, t] : program->overrides()->stops) out += std::format("{:X} {}{}{}\n", va, P.label(va), t.on ? "" : ", kapalı", t.condition.empty() ? "" : ", koşul " + t.condition);
    for (auto& b : D.breaks()) out += std::format("{}  {} kez{}{}\n", name(b.at), b.hits, b.on ? "" : ", kapalı", b.condition.empty() ? "" : ", koşul " + b.condition);
    return true;
  }
  if (cmd == "tara" || cmd == "tara-yine" || cmd == "tara-liste" || cmd == "sayi-yaz") {
    static const std::string_view kinds = "1248fd";
    u64 to = 0, v = 0, lo = 0, hi = 0;
    if (cmd == "sayi-yaz" && !live(to)) return false;
    auto show = [&](size_t most) {
      size_t all = 0;
      const auto w = D.scanned(0, most, all);
      for (auto& x : w) {
        out += std::format("{}  {}{}\n", name(x.at), x.ok ? numberText(D.scanType(), x.now) : "okunamıyor", x.ok && x.now != x.was ? "  (son taramada " + numberText(D.scanType(), x.was) + ")" : "");
      }
      if (all > w.size()) out += std::format("... {} yer daha\n", all - w.size());
      return true;
    };
    if (cmd == "tara-liste") return show(a.empty() ? 40 : (size_t)std::max(1, atoi(a.c_str())));
    std::string x = wordOf(a);
    char type = cmd == "tara-yine" ? D.scanType() : x.find_first_of(".,") != x.npos ? 'f' : '4';
    if (cmd != "tara-yine" && !a.empty() && x.size() == 1 && kinds.find(x[0]) != kinds.npos) type = x[0], x = a;
    if (x.empty()) return fail("sayı gerekli");
    static const std::pair<const char*, char> hows[] = {{"degisti", '!'}, {"değişti", '!'}, {"ayni", '.'}, {"aynı", '.'}, {"artti", '>'}, {"arttı", '>'}, {"azaldi", '<'}, {"azaldı", '<'}};
    char how = x == "?" && cmd == "tara" ? '?' : '=';
    if (cmd == "tara-yine")
      for (auto& [k, h] : hows) if (x == k) how = h;
    if (how == '=' && !numberBits(type, x, v, lo, hi, err)) return fail(err);
    if (cmd == "sayi-yaz") return D.write(to, {(const u8*)&v, numberSize(type)}, err) || fail(err);
    size_t n = 0;
    bool cut = false;
    if (!D.scan(type, how, lo, hi, cmd == "tara-yine", n, cut, err)) return fail(err);
    out = std::format("{} yer{}\n", n, cut ? " (belleğin tamamına bakılamadı)" : "");
    return n && n <= 20 ? show(20) : true;
  }
  if (cmd == "izle") {
    if (!live(at)) return false;
    const int n = isdigit((u8)a[0]) ? atoi(wordOf(a).c_str()) : 4;
    return D.watch(at, n, a == "oku", err) || fail(err);
  }
  if (cmd == "izle-sil") return live(at) && (D.unwatch(at) || fail("orada izleme yok"));
  if (cmd == "harita") {
    for (auto& r : D.regions()) out += std::format("{:X}  {:9X}  {}  {}\n", r.base, r.size, protectName(r.protect), r.info);
    return !out.empty() || fail("program çalışmıyor");
  }
  if (cmd == "gunluk") {
    D.flushLog();
    const auto v = D.log();
    const size_t n = a.empty() ? 40 : (size_t)std::max(1, atoi(a.c_str()));
    for (size_t i = v.size() > n ? v.size() - n : 0; i < v.size(); i++) out += v[i] + "\n";
    return true;
  }
  if (cmd == "eklenti" || cmd == "betik-calistir")  // yol tırnak içinde de yazılabilir
    if (a.size() > 1 && a.front() == '"' && a.back() == '"') a = a.substr(1, a.size() - 2);
  if (cmd == "eklenti") {
    std::wstring path = toWide(a);
    for (auto& p : Debugger::shippedPlugins(img->x64)) {
      const std::wstring stem = std::filesystem::path(p).stem().wstring();
      if (a.empty()) out += toUtf8(stem) + "\n";
      else if (_wcsicmp(stem.c_str(), path.c_str()) == 0) path = p;
    }
    return a.empty() || D.loadPlugin(path, err) || fail(err);
  }
  if (cmd == "menuler") {
    const auto all = D.menus();
    for (auto& m : all) {
      if (!m.entry || m.title == "-") continue;
      std::string path = m.title;
      for (int up = m.parent, n = 0; n < 8; n++) {
        const auto p = std::find_if(all.begin(), all.end(), [&](const DebugMenu& x) { return x.id == up && !x.entry; });
        if (p == all.end()) break;
        path = p->title + " > " + path, up = p->parent;
      }
      out += std::format("{}  {}\n", m.id, path);
    }
    return out.empty() ? say("eklenti menüsü yok") : true;
  }
  if (cmd == "menu") return a.empty() ? fail("menü numarası gerekli") : (D.clickMenu(atoi(a.c_str())), true);
  if (cmd == "yigin") {
    for (auto& f : D.stack()) out += std::format("{:X}  {}  çağıran {}\n", f.sp, name(f.at), f.call ? f.text : f.from ? name(f.from) : "-");
    return !out.empty() || fail("program durmuş olmalı");
  }
  if (cmd == "moduller") {
    for (auto& m : D.modules()) out += std::format("{:X}  {:X}  {}\n", m.base, m.size, m.path);
    return true;
  }
  if (cmd == "isler") {
    for (auto& t : D.threads()) out += std::format("{}{}  {}  başlangıç {}{}{}\n", t.current ? "=> " : "   ", t.tid, name(t.ip), name(t.start), t.suspended ? ", dondurulmuş" : "", t.name.empty() ? "" : "  " + t.name);
    return true;
  }
  // x64dbg'nin öteki pencereleri
  auto fits = [&](const std::string& s) {
    return a.empty() || std::search(s.begin(), s.end(), a.begin(), a.end(), [](char x, char y) { return tolower((u8)x) == tolower((u8)y); }) != s.end();
  };
  if (cmd == "sonuclar") {
    const auto all = D.tables();
    if (a.empty()) {
      for (auto& t : all) out += std::format("{}  {} satır{}  {}\n", t.id, t.rows, t.progress < 100 && t.progress ? std::format(" (%{})", t.progress) : "", t.title);
      return out.empty() ? say("arama sonucu yok") : true;
    }
    const int no = atoi(wordOf(a).c_str());
    const DebugRows r = D.rows(no, 0, 500, a);
    if (r.cols.empty()) return fail("böyle bir sonuç yok");
    for (auto& row : r.rows) {
      for (size_t i = 0; i < row.size(); i++) out += (i ? "  " : "") + clip(row[i], 200);
      out += "\n";
    }
    return out += r.total > r.rows.size() ? std::format("... toplam {}\n", r.total) : "", true;
  }
  if (cmd == "semboller") {
    const std::string w = wordOf(a);
    const auto mods = D.modules();
    const auto m = std::find_if(mods.begin(), mods.end(), [&](const DebugModule& x) { return !_stricmp(x.name.c_str(), w.c_str()) || !_stricmp(x.name.substr(0, x.name.rfind('.')).c_str(), w.c_str()); });
    if (m == mods.end()) return fail("böyle bir modül yüklü değil: " + w);
    size_t total = 0;
    static const char* const kind[] = {"içe", "dışa", "ad"};
    for (auto& s : D.symbols(*this, m->base, a, 400, &total)) out += std::format("{:X}  {:4}  {}\n", s.at, kind[std::clamp(s.type, 0, 2)], clip(s.name, 200));
    return out += total > 400 ? std::format("... toplam {}\n", total) : "", true;
  }
  if (cmd == "tutamaclar") {
    for (auto& h : D.handles())
      if (fits(h.type) || fits(h.name)) out += std::format("{:X}  {}  {}\n", h.handle, h.type, h.name);
    return !out.empty() || fail("tutamaç yok");
  }
  if (cmd == "pencereler") {
    for (auto& w : D.windows()) out += std::format("{:X}  {}  \"{}\"  {}  iş parçacığı {}  {}\n", w.handle, w.cls, clip(w.title, 100), w.size, w.tid, w.proc ? name(w.proc) : "");
    return out.empty() ? say("penceresi yok") : true;
  }
  if (cmd == "baglantilar") {
    for (auto& l : D.links()) out += l.local + " -> " + l.remote + "  " + l.state + "\n";
    return out.empty() ? say("TCP bağlantısı yok") : true;
  }
  if (cmd == "seh") {
    for (auto& [slot, to] : D.sehChain()) out += std::format("{:X}  {}\n", slot, name(to));
    return out.empty() ? say(img->x64 ? "64 bitte SEH zinciri yığında durmaz" : "zincir boş") : true;
  }
  if (cmd == "olayda-dur") {
    const std::string w = wordOf(a);
    for (auto& k : debugEventKinds()) {
      if (w.empty()) out += std::format("{:20} {}\n", k.name, k.text);
      else if (!_stricmp(w.c_str(), k.name)) return D.alive() ? D.stopOn(k.name, a != "kapat") || fail("ayarlanamadı") : fail("program çalışmıyor; baslat ile başlat, sonra ayarla");
    }
    return !out.empty() || fail("böyle bir olay yok: " + w);
  }
  if (cmd == "kayit-al") {
    if (!D.paused()) return fail("program durmuş olmalı");
    u64 most = 10000;
    int limit = 60000;
    bool into = false;
    auto scope = Debugger::Scope::Own;
    for (std::string all = a; !a.empty(); all = a) {
      const std::string w = wordOf(a);
      if (w == "gir") into = true;
      else if (w == "kitaplik") scope = Debugger::Scope::File;
      else if (w == "sistem") scope = Debugger::Scope::System;
      else if (!w.empty() && w.find_first_not_of("0123456789") == w.npos) most = strtoull(w.c_str(), nullptr, 10);
      else if (const size_t k = w.find_first_not_of("0123456789"); k && k != w.npos && w.substr(k) == "sn") limit = std::clamp(atoi(w.c_str()), 1, 3600) * 1000;
      else { a = all; break; }
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (!D.startTrace(*this, into, scope, a, std::clamp<u64>(most, 1, 5000000), err)) return fail(err);
    if (!wait(limit)) D.pause(err), D.wait(8000);
    D.stopTrace();
    const auto t = TraceFile::open(D.tracePath(), err);
    if (!t) return fail(err);
    // Kısa özet: hangi fonksiyonlarda kaç komut yürüdü
    std::map<std::string, size_t> where;
    std::vector<std::string> order;
    for (size_t i = 0; i < t->size(); i += 2000)
      for (auto& x : t->steps(i, 2000)) {
        const u64 va = D.data().toFile(x.ip);
        const int f = va ? P.functionContaining(va) : -1;
        const std::string n = f >= 0 ? functionName((u32)f) : "dosyanın dışında";
        if (!where[n]++) order.push_back(n);
      }
    out = std::format("{} komut, {:.1f} sn\n", t->size(), std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    for (size_t i = 0; i < order.size() && i < 40; i++) out += std::format("  {:7}  {}\n", where[order[i]], order[i]);
    if (!D.alive() && t->size())  // program kayıt sürerken bitti: en son nerede olduğu
      for (auto& r : D.describe(*this, *t, t->size() - 1, 1)) out += std::format("son komut: {:X}  {}  {}\n", r.file ? r.file : r.step.ip, r.where, r.text);
    return out += state(), true;
  }
  if (cmd == "kayit" || cmd == "kayit-ara") {
    const auto t = TraceFile::open(D.tracePath(), err);
    if (!t) return fail("kayıt yok; önce kayit-al");
    auto line = [&](const TraceRow& r) { return std::format("{:6}  {:X}  {:34} {:40} {}\n", r.step.no, r.file ? r.file : r.step.ip, clip(r.where, 34), r.text, clip(r.effect, 200)); };
    if (cmd == "kayit") {
      const size_t from = strtoull(wordOf(a).c_str(), nullptr, 10), n = a.empty() ? 60 : strtoull(a.c_str(), nullptr, 10);
      for (auto& r : D.describe(*this, *t, from, std::clamp<size_t>(n, 1, 2000))) out += line(r);
      return !out.empty() || fail(std::format("kayıtta {} komut var", t->size()));
    }
    u64 v = 0;
    if (!live(v)) return false;
    for (size_t i : t->find(v, 100))
      for (auto& r : D.describe(*this, *t, i, 1)) out += line(r);
    return !out.empty() || fail("bu değer kayıtta görünmüyor");
  }
  if (cmd == "betik-calistir") {
    if (!D.alive()) return fail("program çalışmıyor; önce baslat");
    if (!D.loadScript(toWide(a), err)) return fail(err);
    D.flushLog();
    const size_t from = D.log().size();
    const bool ok = D.runScript(err);
    D.flushLog();
    for (auto& l : D.log(from)) out += l + "\n";
    return ok || fail(out + err);
  }
  if (cmd == "x64dbg") {
    // Hata ayıklayıcıyı programdan gizleme bu programın işi değil
    if (const std::string w = [&] { std::string q = a, x = wordOf(q); for (char& c : x) c = (char)tolower((u8)c); return x; }(); w == "hide" || w == "hidedebugger" || w == "dbh") return fail("bu komut kapalı");
    const auto before = D.tables();
    const bool ok = D.command(a, out);
    for (auto& t : D.tables())
      if (std::none_of(before.begin(), before.end(), [&](const DebugTable& x) { return x.id == t.id; })) out += std::format("{}{} satır buldu: sonuclar {}\n", out.empty() || out.ends_with('\n') ? "" : "\n", t.rows, t.id);
    return ok;
  }
  known = false;
  return false;
}

}  // namespace nester
