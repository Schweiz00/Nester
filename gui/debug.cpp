// Neşter arayüzü - hata ayıklayıcı sayfası: çalışan programın kodu, yazmaçları, yığını, belleği.
// Motorla konuşan her istek arka planda yapılır (debugWork); ekran, program her durduğunda okunan görüntüyü (Snap) çizer.
#include "app.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>

#include "bridge.h"
#include "debugwin.h"
#include "platform.h"

using namespace ui;

namespace app {

Worker debugWork(1);

namespace {

enum Tab : int { TMemory, TRecord, TResults, TStack, TStops, TModules, TValues, TOutput, TThreads, TMap, TSieve, TThings, TLog, TScript, TPlugins, TCount };
const char* const kTabs[] = {"Bellek", "Kayıt", "Arama", "Çağrı yığını", "Durma noktaları", "Modüller", "İzlenenler", "Çıktı", "İş parçacıkları", "Bellek haritası", "Denetim", "Açtıkları", "Günlük", "Betik", "Eklentiler"};

// Program durduğunda okunan her şey
struct Snap {
  u64 serial = 0;
  DebugStop at;
  u64 file = 0;          // durduğu yer incelenen dosyanın içindeyse dosyadaki adresi
  bool live = false;     // kod dosyadakinden okunamaz: başka modülde ya da çalışırken değişmiş
  DebugRegs regs;
  std::vector<DebugMeaning> means;
  std::vector<u64> stack;
  std::vector<DebugMeaning> stackMeans;
  std::vector<std::string> next;
  std::vector<DebugFrame> frames;
  std::vector<DebugMeaning> frameAt, frameFrom;
  std::vector<DebugThread> threads;
  std::vector<DebugMeaning> threadAt, threadStart;
  std::vector<DebugRegion> regions;
  std::vector<nester::DebugBreak> breaks;
  std::vector<DebugMeaning> breakAt;
  std::vector<std::pair<u64, u64>> seh;  // 32 bit: yığındaki yeri, işleyici
  std::vector<DebugMeaning> sehAt;
  std::vector<DebugMenu> menus;
  std::string call;                      // çağrı bittiği için durduysa sonucu
};

// Dosyada olmayan kod: başka modüllerin ya da çalışırken yazılmış olanın dökümü
struct Live {
  u64 from = 0;
  std::string head;
  std::vector<Row> rows;
};

struct StartForm {
  std::string args, dir, host, call, there;  // there: dosyanın öteki bilgisayardaki yolu
  bool collect = true, capture = true;
  std::string error;
};

struct State {
  std::shared_ptr<const Snap> now, before;
  std::shared_ptr<const Live> live;
  bool showLive = false;
  u64 asked = 0, version = 0;
  bool automatic = false;        // "Otomatik çalıştır": bitince sonuç sayfası açılır
  bool starting = false, ended = true, follow = true, missed = false;  // missed: durduğu yer daha gösterilmedi
  double since = 0;
  StartForm form;
  LineView liveView, log;
  std::vector<Row> logRows;
  std::string command, input, goTo;
  int tab = TMemory;
  Grid stops, frames, threads, map, seh;
  int chain = 0;                 // çağrı yığını sekmesinde: çağrılar, SEH zinciri
  int reg = -1, slot = -1;
  bool xmm = false;
  u64 seen = ~0ull, lastVa = 0;  // başka bir yere gidildi mi
};
State S;
std::set<std::string> g_allowed;  // bu oturumda çalıştırılmasına izin verilen dosyalar (sha256; uzakta: yanında adresi)

Debugger& dbg() { return doc->s->debugger(); }

// Uzaktan hata ayıklama. Dosya değişince de kalır; adres ayarlara yazılır, şifre yalnız bellekte durur
struct Far {
  bool on = false, trying = false;
  std::string key, about, error;
} g_far;
DebugRemote g_sent;  // hata ayıklayıcıya en son verilen: ondakiyle aynı değilse araya bir komut (uzak ...) girmiştir

DebugRemote wantedPlace() { return g_far.on ? DebugRemote{cfg.remote, g_far.key, S.form.there} : DebugRemote{}; }
void syncPlace(Debugger& D, bool send) {
  if (const DebugRemote now = D.remote(); !(now == g_sent)) {
    g_sent = now, g_far.on = now.on(), g_far.about.clear(), g_far.error.clear();
    if (now.on()) cfg.remote = now.host, g_far.key = now.key, S.form.there = now.path;
  }
  if (send) D.setRemote(g_sent = wantedPlace());
}

}  // namespace

void act(const char* key, std::function<bool(Debugger&, std::string&)> f) {
  debugWork.post(key, [d = doc, f] {
    std::string err;
    if (!f(d->s->debugger(), err) && !err.empty()) later([err] { toast(err, Ico::Warning); });
    plat::wake();
  });
}

ImU32 meaningColor(DebugMeaning::Kind k) {
  switch (k) {
    case DebugMeaning::Code: return C.func;
    case DebugMeaning::Api: return C.import;
    case DebugMeaning::Text: return C.string;
    case DebugMeaning::Data: return C.global;
    case DebugMeaning::Stack: return C.dim;
    case DebugMeaning::Number: return C.off;
    default: return C.text;
  }
}
void moved() { S.follow = true, S.since = ImGui::GetTime(); }

namespace {

// ---------------------------------------------------------------- arka planda okunanlar

std::shared_ptr<const Live> decodeLive(const Doc& d, u64 at) {
  Debugger& D = d.s->debugger();
  const Program& P = *d.s->program;
  const bool x64 = d.s->img->x64;
  auto L = std::make_shared<Live>();
  L->from = at;
  const u64 one[] = {at};
  L->head = D.explain(*d.s, one)[0].text;
  std::vector<u8> ok;
  const auto b = D.read(at, 2400, &ok);
  const u64 file = D.data().toFile(at);
  struct Item { x86::Insn in; size_t pos; bool good; };
  std::vector<Item> v;
  std::vector<u64> slots, refs;
  std::vector<size_t> slotOf, refOf;
  for (size_t i = 0; i < b.size() && ok[i] && v.size() < 400;) {
    Item x{{}, i, false};
    size_t have = 0;
    while (have < 16 && i + have < b.size() && ok[i + have]) have++;
    x.good = x86::decode(b.data() + i, have, (file ? file : at) + i, x64, x.in);
    if (x.good && file) toFileInsn(D.data(), x64, x.in);
    const size_t n = x.good ? std::max<size_t>(1, x.in.len) : 1;
    if (x.good && !file) {
      if (const u64 t = x.in.target()) refs.push_back(t), refOf.push_back(v.size());
      for (int k = 0; k < x.in.nops; k++)
        if (x.in.op[k].absMem()) slots.push_back((u64)x.in.op[k].imm), slotOf.push_back(v.size());
    }
    v.push_back(std::move(x)), i += n;
  }
  std::unordered_map<size_t, std::string> notes;
  for (size_t k = 0; const auto& m : D.explain(*d.s, refs)) {
    if (m.kind == DebugMeaning::Code || m.kind == DebugMeaning::Api) notes[refOf[k]] = m.text;
    k++;
  }
  std::vector<u64> held;
  for (auto& l : D.look(slots, 8)) {
    u64 q = 0;
    if (l.bytes.size() >= (x64 ? 8u : 4u)) std::memcpy(&q, l.bytes.data(), x64 ? 8 : 4);
    held.push_back(q);
  }
  for (size_t k = 0; const auto& m : D.explain(*d.s, held)) {
    if (!m.text.empty() && m.kind != DebugMeaning::Number) notes.try_emplace(slotOf[k], m.text);
    k++;
  }
  for (size_t i = 0; i < v.size(); i++) {
    Row r;
    r.va = at + v[i].pos;
    r.text = "  ";
    if (!v[i].good) {
      r.text += std::format("db 0x{:02X}", b[v[i].pos]);
    } else {
      std::vector<AsmToken> t;
      const std::string s = formatTokens(P, v[i].in, t, false);
      for (auto& q : t) r.spans.push_back({q.pos + 2, q.len, asmColor(q.kind), (int)q.kind, file ? q.ref : 0});
      r.text += s;
    }
    if (auto it = notes.find(i); it != notes.end()) {
      while (cells(r.text) < 44) r.text += ' ';
      r.spans.push_back({(uint32_t)r.text.size(), (uint32_t)it->second.size() + 4, C.remark});
      r.text += "  ; " + it->second;
    }
    L->rows.push_back(std::move(r));
  }
  return L;
}

std::shared_ptr<const Snap> readSnap(const Doc& d) {
  Debugger& D = d.s->debugger();
  const Session& s = *d.s;
  auto r = std::make_shared<Snap>();
  r->serial = D.serial(), r->at = D.where();
  const auto regs = D.registers();
  if (!regs) return nullptr;
  r->regs = *regs;
  const u64 sp = regs->sp();
  const size_t w = s.img->x64 ? 8 : 4;
  std::vector<u64> v;
  for (auto& [n, x] : regs->r) v.push_back(n == "eflags" || n == "hata" ? 0 : x);
  r->means = D.explain(s, v, sp);
  const auto b = D.read(sp, 160 * w);
  for (size_t i = 0; i + w <= b.size(); i += w) {
    u64 x = 0;
    std::memcpy(&x, b.data() + i, w), r->stack.push_back(x);
  }
  r->stackMeans = D.explain(s, r->stack, sp);
  r->next = D.next(s, *regs);
  r->frames = D.stack();
  std::vector<u64> a, f;
  for (auto& x : r->frames) a.push_back(x.at), f.push_back(x.from);
  r->frameAt = D.explain(s, a), r->frameFrom = D.explain(s, f);
  for (size_t i = 0; i < r->frames.size() && i < r->frameFrom.size(); i++)
    if (const DebugFrame& x = r->frames[i]; x.call) {
      r->frameFrom[i].text = x.text;
      if (const u64 k = (x.sp - sp) / w; x.sp >= sp && k < r->stackMeans.size()) r->stackMeans[(size_t)k].text = x.text;
    }
  r->threads = D.threads();
  a.clear(), f.clear();
  for (auto& x : r->threads) a.push_back(x.ip), f.push_back(x.start);
  r->threadAt = D.explain(s, a), r->threadStart = D.explain(s, f);
  r->regions = D.regions();
  r->breaks = D.breaks();
  a.clear();
  for (auto& x : r->breaks) a.push_back(x.at);
  r->breakAt = D.explain(s, a);
  if (!s.img->x64) {
    r->seh = D.sehChain(), a.clear();
    for (auto& [at, to] : r->seh) a.push_back(to);
    r->sehAt = D.explain(s, a);
  }
  r->menus = D.menus();
  if (r->at.why == "cagri")
    if (r->call = callText(s, D, true); !r->call.empty() && r->call.back() == '\n') r->call.pop_back();
  // Dosyadaki komutla bellekteki aynı mı? Paketlenmiş program kodunu çalışırken yazar
  r->file = D.data().toFile(regs->ip());
  r->live = !r->file;
  if (r->file) {
    const auto now = D.read(regs->ip(), 16);
    const u8* was = s.img->at(r->file, 1);
    x86::Insn x, y;
    const bool ok = was && s.program->decode(r->file, x) && !now.empty() && x86::decode(now.data(), now.size(), r->file, s.img->x64, y);
    r->live = !ok || x.mn != y.mn || x.len != y.len;
  }
  return r;
}

void showLive(u64 at) {
  debugWork.post("döküm", [d = doc, at] {
    auto l = decodeLive(*d, at);
    later([d, l] {
      if (doc && doc->s->run == d->s->run) S.live = l, S.showLive = true, S.liveView.reset();
    });
  });
}

void showStop() {  // görünümü programın durduğu yere götürür
  if (!S.now) return;
  if (S.now->live) return showLive(S.now->at.at);
  S.showLive = false;
  here.va = S.lastVa = S.now->file, jump++;
}
void take(std::shared_ptr<const Snap> n) {
  const bool same = S.now && S.now->at.at == n->at.at && S.now->at.tid == n->at.tid;
  if (!same || !S.now) S.before = S.now;
  S.now = std::move(n);
  S.missed = !S.follow;
  if (!S.follow) return;
  S.follow = false;
  // Assembly ve C sayfalarında adımlanabilir; dosyanın dışındaki kod yalnız burada gösterilir
  if (here.page != Page::Debug && (S.now->live || (here.page != Page::Asm && here.page != Page::Code))) go(Page::Debug);
  showStop();
}

// ---------------------------------------------------------------- yürütme

void stepLine();
void doRun() { moved(), act("yürüt", [](Debugger& D, std::string& e) { return D.run(e); }); }
void doPause() {
  // Sıradaki iş bitmeyi beklemesin: istek kendi iş parçacığında gider
  std::thread([d = doc] {
    std::string e;
    if (!d->s->debugger().pause(e)) later([e] { toast(e, Ico::Warning); });
  }).detach();
}
void doStep(int how) {
  moved();
  act("", [how](Debugger& D, std::string& e) {
    const bool ok = how == 0 ? D.stepInto(e) : how == 1 ? D.stepOver(e) : D.stepOut(e);
    return ok && (D.wait(400), true);
  });
}
void doRunTo(u64 live) { moved(), act("yürüt", [live](Debugger& D, std::string& e) { return D.runTo(live, e); }); }
void doStop() {
  dbg().cancelStart();  // daha gönderiliyorsa beklenmesin
  act("bitir", [d = doc](Debugger& D, std::string&) { return D.stop(), d->s->saveRun(), true; });
}

// C görünümünde bir satır ilerler: satır değişene ya da fonksiyondan çıkana dek adımlar
void stepLine() {
  if (!S.now || !S.now->file) return doStep(1);
  const int f = doc->p().functionContaining(S.now->file);
  const auto c = f >= 0 ? doc->code((u32)f) : nullptr;
  if (!c || !c->ok) return doStep(1);
  std::map<u64, size_t> line;
  for (size_t i = 0; i < c->lines.size(); i++)
    if (c->lines[i].va) line.try_emplace(c->lines[i].va, i);
  auto at = [line](u64 va) {
    auto it = line.upper_bound(va);
    return it == line.begin() ? SIZE_MAX : std::prev(it)->second;
  };
  moved();
  act("", [at, lo = doc->fn((u32)f).va, d = doc, f](Debugger& D, std::string& e) {
    const size_t from = at(D.data().toFile(D.where().at));
    for (int i = 0; i < 400; i++) {
      if (!D.stepOver(e)) return false;
      if (!D.wait(3000) || !D.paused() || D.where().why != "adim") return true;
      const u64 va = D.data().toFile(D.where().at);
      if (!va || d->p().functionContaining(va) != f || at(va) != from) return true;
    }
    return true;
  });
}

void begin(bool automatic) {
  RunOptions o;
  StartForm& form = S.form;
  o.args = toWide(form.args), o.dir = toWide(form.dir), o.host = toWide(form.host), o.call = toWide(form.call);
  o.collect = form.collect, o.capture = form.capture, o.stopAtEntry = !automatic;
  o.plugins = pluginsToLoad(doc->img().x64), o.events = cfg.stopEvents, o.person = true;
  form.error.clear();
  S.automatic = automatic, S.starting = true, S.ended = false, S.now = S.before = nullptr, S.live = nullptr, S.showLive = false, S.logRows.clear();
  syncPlace(dbg(), true), moved();
  if (!automatic && here.page != Page::Debug) go(Page::Debug);
  debugWork.post("başlat", [d = doc, o] {
    Debugger& D = d->s->debugger();
    D.onChange([] { plat::wake(); });
    std::string err;
    const bool ok = D.start(*d->s, o, err);
    later([d, ok, err] {
      if (!doc || doc->s->run != d->s->run) return;
      S.starting = false;
      if (!ok) S.form.error = err == "vazgeçildi" ? "" : err, S.ended = true;
    });
  });
}

void askBegin(bool automatic) {
  if (bridgeRunning()) return toast(scriptOver() ? "Asistan programı çalıştırıyor; bitmesini bekle ya da onu durdur" : "Betik programı çalıştırıyor; bitmesini bekle ya da onu durdur", Ico::Info);
  allowRun([automatic] { begin(automatic); });
}
}  // namespace

// Program gerçekten çalışacak: dosya ve bilgisayar başına bir kez sorulur
void allowRun(std::function<void()> then) {
  syncPlace(dbg(), false);
  const std::string id = doc->img().sha256 + (g_far.on ? " " + cfg.remote : "");
  if (g_allowed.count(id)) return then();
  openDialog("calistir", 540, [then, id](bool) {
    title("Program gerçekten çalışacak");
    gap(2);
    const Session& s = *doc->s;
    dimText((doc->name + (g_far.on ? " " + cfg.remote + " adresindeki bilgisayarda, nester-uzak.exe'yi açan kişinin yetkileriyle çalıştırılacak: orada dosya yazabilir, internete bağlanabilir. Tanımadığın bir dosyayı yalnızca deneme için ayrılmış bilgisayarda ya da sanal makinede çalıştır."
                                   : " bu bilgisayarda, senin yetkilerinle çalıştırılacak: dosya yazabilir, internete bağlanabilir. Tanımadığın ya da zararlı olabilecek bir dosyayı yalnızca sanal makinede çalıştır.")).c_str(), true);
    gap(6);
    if (s.signature.present) chip(s.signature.valid ? ("İmzalı: " + s.signature.signer).c_str() : "İmzası geçersiz", s.signature.valid ? C.good : C.bad);
    else chip("İmzasız", C.note);
    if (s.attention >= 40) ImGui::SameLine(0, px(6)), chip(std::format("Dikkat puanı {}", s.attention).c_str(), s.attention >= 70 ? C.bad : C.warn);
    gap(8);
    if (button("Çalıştır", Look::Primary, Ico::Play)) g_allowed.insert(id), closeDialog(), later(then);
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
  });
}

namespace {

void askAttach() {
  struct Pick { std::vector<DebugProcess> all; std::string filter, error; bool ready = false; };
  auto s = std::make_shared<Pick>();
  syncPlace(dbg(), true);
  debugWork.post("süreçler", [d = doc, s] {
    std::string err;
    auto v = d->s->debugger().processes(err);
    const bool x64 = d->img().x64;
    std::erase_if(v, [&](const DebugProcess& p) { return p.x64 != x64; });
    later([d, s, v = std::move(v), err]() mutable {
      for (auto& p : v)
        if (_stricmp(p.name.c_str(), d->name.c_str()) == 0 && s->filter.empty()) s->filter = p.name;
      s->all = std::move(v), s->error = err, s->ready = true;
    });
  });
  openDialog("baglan", 520, [s](bool opening) {
    title("Çalışan programa bağlan");
    dimText("Dosya, seçtiğin süreçte yüklü olmalı. Bitirince program kapanmaz, bırakılır.", true);
    gap(4);
    search("##sureç", "Program adı ya da numarası", s->filter, -1, opening);
    gap(4);
    ImGui::BeginChild("liste", {0, px(320)}, 0, ImGuiWindowFlags_NoNav);
    if (!s->ready) dimText(g_far.on ? "Öteki bilgisayara soruluyor..." : "Listeleniyor..."), plat::every(50);
    else if (!s->error.empty()) dimText(s->error.c_str(), true);
    else if (s->all.empty()) dimText(doc->img().x64 ? "Çalışan 64 bit program yok." : "Çalışan 32 bit program yok.");
    std::string q = s->filter;
    for (char& c : q) c = (char)tolower((unsigned char)c);
    for (auto& p : s->all) {
      std::string n = p.name + " " + p.title;
      for (char& c : n) c = (char)tolower((unsigned char)c);
      if (n.find(q) == n.npos && std::to_string(p.pid).find(q) == std::string::npos) continue;
      ImGui::PushID((int)p.pid);
      if (navItem("p", Ico::Chip, (p.name + (p.title.empty() ? "" : "  ·  " + p.title)).c_str(), false, true, std::to_string(p.pid).c_str())) {
        RunOptions o;
        o.pid = p.pid, o.collect = S.form.collect, o.plugins = pluginsToLoad(doc->img().x64), o.events = cfg.stopEvents, o.person = true;
        S.form.error.clear(), S.automatic = false, S.starting = true, S.ended = false, S.now = S.before = nullptr, S.logRows.clear();
        closeDialog(), dbg(), moved();
        debugWork.post("başlat", [d = doc, o] {
          Debugger& D = d->s->debugger();
          D.onChange([] { plat::wake(); });
          std::string err;
          const bool ok = D.start(*d->s, o, err);
          later([ok, err] { S.starting = false; if (!ok) S.form.error = err == "vazgeçildi" ? "" : err, S.ended = true; });
        });
      }
      ImGui::PopID();
    }
    ImGui::EndChild();
    if (button("Vazgeç", Look::Plain)) closeDialog();
  });
}

// Her karede: motorun durumuna bakar, durduysa görüntüyü ister, bittiyse kaydeder
void pump() {
  Debugger& D = dbg();
  if (D.alive()) S.ended = false;
  if (D.paused()) {
    if (S.asked != D.serial()) {
      S.asked = D.serial();
      // Otomatik çalıştırmada yakalanmayan istisna programı bekletmesin
      if (S.automatic && D.where().why == "istisna") return doRun();
      debugWork.post("görüntü", [d = doc] {
        Debugger& E = d->s->debugger();
        if (!E.paused()) return;
        auto r = readSnap(*d);
        if (r) later([d, r] { if (doc && doc->s->run == d->s->run) take(r); });
      });
    }
  } else if (!S.ended && !S.starting && !bridgeRunning() && !callBusy() && (D.state() == Debugger::State::Ended || D.state() == Debugger::State::Idle)) {
    S.ended = true, S.now = nullptr, S.live = nullptr, S.showLive = false;
    act("bitir", [d = doc](Debugger& E, std::string&) { return E.stop(), d->s->saveRun(), true; });
    if (D.state() == Debugger::State::Idle) return;  // başlayamamıştı
    if (S.automatic) go(Page::Run);
    else toast(D.where().why == "koptu" ? "Öteki bilgisayarla bağlantı koptu" : "Program bitti", D.where().why == "koptu" ? Ico::Warning : Ico::Check);
  }
  if (D.state() == Debugger::State::Running) plat::every(150);
}

// ---------------------------------------------------------------- değiştirme pencereleri

void askValue(const std::string& name, u64 old, std::function<bool(Debugger&, u64, std::string&)> set) {
  auto t = std::make_shared<std::string>(hex(old));
  openDialog("deger", 460, [t, name, set](bool opening) {
    title((name + " değerini değiştir").c_str());
    dimText("Onaltılık sayı ya da x64dbg ifadesi: 1F4, rsp+20, kernel32.Sleep", true);
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##deger", "0", *t, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
    gap(6);
    ok |= button("Değiştir", Look::Primary);
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok) return;
    act("", [d = doc, x = *t, set](Debugger& D, std::string& e) {
      const auto v = D.evaluate(x, d->s.get());
      return v ? set(D, *v, e) : (e = "Anlaşılmadı: " + x, false);
    });
    closeDialog();
  });
}
}  // namespace

void watchPlace(u64 at, int size, bool reads) {
  act("", [at, size, reads](Debugger& D, std::string& e) { return D.watch(at, size, reads, e); });
  S.tab = TValues, toast(reads ? "İzleniyor: program devam edince okuyan ve yazan komutlar listelenir" : "İzleniyor: program devam edince yazan komutlar listelenir", Ico::Eye);
}

void askStop(u64 va) {
  if (!doc || !doc->img().contains(va)) return;
  const auto o = doc->s->overrides();
  const auto it = o->stops.find(va);
  auto s = std::make_shared<Overrides::Stop>(it == o->stops.end() ? Overrides::Stop{} : it->second);
  openDialog("nokta", 560, [s, va, had = it != o->stops.end()](bool opening) {
    title("Durma noktası");
    dimText((hex(va) + "   " + doc->p().label(va)).c_str());
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##kosul", "Koşul: rcx == 5   (boşsa her seferinde)", s->condition, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue);
    gap(4);
    ok |= input("##yazi", "Günlüğe yaz: değer {rcx}, metin {s:rdx}", s->log, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue);
    gap(4);
    toggle("Durmadan geç, yalnız günlüğe yaz", s->silent);
    gap(6);
    ok |= button("Kaydet", Look::Primary);
    ImGui::SameLine();
    if (had) {
      if (button("Kaldır", Look::Plain, Ico::Trash)) return setStop(va, std::nullopt), closeDialog();
      ImGui::SameLine();
    }
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (ok) s->on = true, setStop(va, *s), closeDialog();
  });
}
void setStop(u64 va, const std::optional<Overrides::Stop>& s) { doc->s->setStop(va, s), touched(); }
void toggleStop(u64 va) {
  if (!doc || !doc->img().contains(va)) return;
  if (doc->p().importIndex(va) < 0) {
    if (!doc->img().isCode(va)) return toast("Durma noktası yalnız koda konur", Ico::Info);
    va = doc->lst->addressOf(doc->lst->lineOf(va));  // komutun başı
  }
  const auto o = doc->s->overrides();
  const bool had = o->stops.count(va) != 0;
  setStop(va, had ? std::nullopt : std::optional(Overrides::Stop{}));
}
bool hasStop(u64 va, bool* on) {
  const auto o = doc->s->overrides();
  const auto it = o->stops.find(va);
  if (it == o->stops.end()) return false;
  if (on) *on = it->second.on;
  return true;
}

u64 pausedAt() { return doc && doc->s->debugging() && S.now && dbg().paused() ? S.now->file : 0; }
bool debugAlive() { return doc && doc->s->debugging(); }
bool debugPaused() { return debugAlive() && dbg().paused(); }
bool debugBusy() { return debugWork.busy() || S.starting || (debugAlive() && dbg().paused() && (!S.now || S.now->serial != dbg().serial())); }
std::string debugNote() {
  if (!debugAlive()) return {};
  Debugger& D = dbg();
  if (!D.paused()) return std::format("Program {}", debugStateName(D.state()));
  return "Program durdu: " + stopText(D.where());
}
void debugStart(bool automatic) { askBegin(automatic); }

void debugMenu(u64 va) {
  if (!doc->img().isCode(va) && doc->p().importIndex(va) < 0) return;
  bool on = false;
  const bool had = hasStop(va, &on);
  if (ImGui::MenuItem(had ? "Durma noktasını kaldır" : "Durma noktası koy", "F2")) had ? setStop(va, std::nullopt) : toggleStop(va);
  if (ImGui::MenuItem("Koşullu durma noktası...")) askStop(va);
  if (!debugAlive()) return;
  const bool paused = dbg().paused();
  const u64 live = dbg().data().toLive(va);
  if (ImGui::MenuItem("Buraya kadar çalıştır", "F4", false, paused && live)) doRunTo(live);
  if (ImGui::MenuItem("Buradan devam ettir", nullptr, false, paused && live)) {
    moved();
    act("", [live, x64 = doc->img().x64](Debugger& D, std::string& e) { return D.setRegister(x64 ? "rip" : "eip", live, e); });
  }
}

// F2 her kod sayfasında, ötekiler program çalışırken; true: tuş kullanıldı
bool debugKeys() {
  ImGuiIO& io = ImGui::GetIO();
  if (!doc || popupOpen() || io.KeyAlt) return false;
  auto key = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, false); };
  auto again = [](ImGuiKey k) { return ImGui::IsKeyPressed(k, true); };
  const bool code = here.page == Page::Debug || here.page == Page::Asm || here.page == Page::Code;
  if (code && !io.KeyCtrl && key(ImGuiKey_F2)) {
    if (S.showLive && here.page == Page::Debug && S.live && S.liveView.cursor() < S.live->rows.size()) {
      const u64 at = S.live->rows[S.liveView.cursor()].va;
      const bool had = S.now && std::any_of(S.now->breaks.begin(), S.now->breaks.end(), [&](const nester::DebugBreak& b) { return b.at == at; });
      act("", [at, had](Debugger& D, std::string& e) { return had ? D.clearBreak(at, e) : D.setBreak(at, "", "", false, e); });
    } else {
      toggleStopHere();
    }
    return true;
  }
  if (!debugAlive()) {
    if (here.page == Page::Debug && !S.starting && !io.KeyCtrl && (key(ImGuiKey_F9) || key(ImGuiKey_F5))) return askBegin(false), true;
    return false;
  }
  Debugger& D = dbg();
  if (key(ImGuiKey_F12) || (key(ImGuiKey_F5) && io.KeyCtrl)) return D.paused() ? void() : doPause(), true;
  if (key(ImGuiKey_F2) && io.KeyCtrl) return doStop(), true;
  if (!D.paused()) return false;
  if (key(ImGuiKey_F9) && io.KeyCtrl) return doStep(2), true;
  if (io.KeyCtrl) return false;
  if (key(ImGuiKey_F9) || key(ImGuiKey_F5)) return doRun(), true;
  if (again(ImGuiKey_F7) || again(ImGuiKey_F11)) return doStep(0), true;
  if (again(ImGuiKey_F8) || again(ImGuiKey_F10)) return (cfg.dbgC && here.page == Page::Debug && !S.showLive) || here.page == Page::Code ? stepLine() : doStep(1), true;
  if (key(ImGuiKey_F4))
    if (const u64 live = D.data().toLive(here.va)) return doRunTo(live), true;
  return false;
}

namespace {

// ---------------------------------------------------------------- bellek

struct Memory {
  u64 at = 0, cur = 0, anchor = 0;   // ilk satır, imleç, seçimin öteki ucu
  std::vector<u8> data, ok, old;     // okunan parça ve bir önceki hâli
  u64 base = 0, oldBase = 0, serial = ~0ull;
  size_t want = 0;
  double when = 0;
  bool asked = false, drag = false, ascii = false, focused = false;
  int half = -1;                     // yazılan ilk rakam

  void go(u64 a) {
    at = a & ~15ull, cur = anchor = a, half = -1, serial = ~0ull;
    S.tab = TMemory;
  }
  std::pair<u64, u64> range() const { return {std::min(cur, anchor), std::max(cur, anchor)}; }
  const u8* byte(u64 a) const { return a >= base && a - base < data.size() && ok[(size_t)(a - base)] ? &data[(size_t)(a - base)] : nullptr; }
  bool fresh(u64 a) const {          // son duraktan beri değişti mi
    const u8* b = byte(a);
    return b && a >= oldBase && a - oldBase < old.size() && old[(size_t)(a - oldBase)] != *b;
  }

  void read(size_t n) {
    const u64 now = dbg().serial();
    const bool step = serial != now, slow = dbg().state() == Debugger::State::Running && ImGui::GetTime() - when > 0.25;
    if (asked || (!step && !slow && base == at && want >= n)) return;
    asked = true, want = n, when = ImGui::GetTime();
    debugWork.post("bellek", [this, d = doc, a = at, n, now, step] {
      std::vector<u8> k;
      auto b = d->s->debugger().read(a, n, &k);
      later([this, a, now, step, b = std::move(b), k = std::move(k)]() mutable {
        if (step && serial != ~0ull) old = data, oldBase = base;
        else if (base != a) old.clear();
        data = std::move(b), ok = std::move(k), base = a, serial = now, asked = false;
      });
    });
  }
  void write(u64 a, std::vector<u8> v) {
    for (size_t i = 0; i < v.size(); i++)
      if (a + i >= base && a + i - base < data.size()) data[(size_t)(a + i - base)] = v[i];
    act("", [a, v](Debugger& D, std::string& e) { return D.write(a, v, e); });
  }
  std::vector<u8> selected() const {
    std::vector<u8> v;
    for (auto [a, b] = range(); a <= b && v.size() < 1 << 16; a++) {
      const u8* p = byte(a);
      if (!p) break;
      v.push_back(*p);
    }
    return v;
  }
  void draw(ImVec2 z);
};
Memory M;

void askFind() {
  struct Find { std::string what; std::vector<u64> hits; std::vector<DebugMeaning> means; bool busy = false, done = false; };
  auto s = std::make_shared<Find>();
  openDialog("bul", 620, [s](bool opening) {
    title("Çalışan bellekte ara");
    dimText("Metin yaz ya da baytlar: 48 8B ?? 05", true);
    gap(4);
    if (opening) ImGui::SetKeyboardFocusHere();
    if (input("##ne", "merhaba", s->what, -1, Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue) && !s->what.empty() && !s->busy) {
      std::string p;
      size_t digits = 0;
      for (char c : s->what)
        if (isxdigit((unsigned char)c) || c == '?') digits++;
        else if (c != ' ') digits = SIZE_MAX / 2;
      std::vector<std::string> pats;
      if (digits % 2 == 0 && digits >= 4 && s->what.find(' ') != std::string::npos) {
        pats.push_back(s->what);
      } else {  // metin: tek baytlı ve geniş hâli
        std::string a, w;
        for (char c : s->what) a += std::format("{:02X}", (u8)c);
        for (wchar_t c : toWide(s->what)) w += std::format("{:02X}{:02X}", (u8)c, (u8)(c >> 8));
        pats = {a, w};
      }
      s->busy = true, s->done = false;
      debugWork.post("ara", [s, d = doc, pats] {
        std::vector<u64> v;
        for (auto& q : pats)
          for (u64 a : d->s->debugger().find(q, 300, false)) v.push_back(a);
        auto m = d->s->debugger().explain(*d->s, v);
        later([s, v, m] { s->hits = v, s->means = m, s->busy = false, s->done = true; });
      });
    }
    gap(4);
    if (s->busy) dimText("Aranıyor...");
    else if (s->done) dimText(s->hits.empty() ? "Bulunamadı" : std::format("{} yer", s->hits.size()).c_str());
    if (!s->hits.empty()) {
      ImGui::BeginChild("yerler", {0, px(300)}, 0, ImGuiWindowFlags_NoNav);
      ImGuiListClipper c;
      c.Begin((int)s->hits.size(), px(26));
      while (c.Step())
        for (int i = c.DisplayStart; i < c.DisplayEnd; i++) {
          const ImVec2 p = ImGui::GetCursorScreenPos();
          const float w = ImGui::GetContentRegionAvail().x;
          ImGui::PushID(i);
          ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
          const bool r = ImGui::InvisibleButton("y", {w, px(26)});
          ImGui::PopStyleVar();
          ImGui::PopID();
          ImDrawList* dl = ImGui::GetWindowDrawList();
          if (ImGui::IsItemHovered()) dl->AddRectFilled(p, {p.x + w, p.y + px(26)}, C.hover, px(5));
          ui::text(dl, {p.x + px(8), p.y + px(4)}, C.accent, hex(s->hits[(size_t)i]), Face::Mono, 14);
          textClip(dl, {p.x + px(150), p.y + px(4)}, w - px(158), C.dim, s->means[(size_t)i].text, Face::Mono, 14);
          if (r) M.go(s->hits[(size_t)i]), closeDialog();
        }
      ImGui::EndChild();
    }
    gap(4);
    if (button("Kapat", Look::Plain)) closeDialog();
  });
}

void Memory::draw(ImVec2 z) {
  const ImVec2 p0 = ImGui::GetCursorScreenPos();
  // Üstte: nereye gidilsin
  ImGui::SetCursorScreenPos({p0.x + px(10), p0.y + px(4)});
  if (input("##git", "Adres, ad ya da ifade: rsp, main, kernel32.Sleep, 140003000", S.goTo, px(400), Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue) && !S.goTo.empty()) {
    u64 va = 0;
    if (doc->p().find(S.goTo, va) && doc->img().contains(va) && dbg().data().toLive(va)) go(dbg().data().toLive(va));
    else act("", [this, d = doc, x = S.goTo](Debugger& D, std::string& e) {
      const auto v = D.evaluate(x, d->s.get());
      if (!v) return e = "Anlaşılmadı: " + x, false;
      return later([this, a = *v] { go(a); }), true;
    });
  }
  ImGui::SameLine(0, px(8));
  if (button("Ara", Look::Plain, Ico::Search)) askFind();
  if (S.now) {
    ImGui::SameLine(0, px(4));
    if (button("Yığın", Look::Plain)) go(S.now->regs.sp());
  }
  const float top = px(42);
  const ImVec2 p{p0.x, p0.y + top};
  z.y = std::max(px(20), z.y - top);
  ImGui::SetCursorScreenPos(p);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
  ImGui::BeginChild("bellek", z, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  ImDrawList* d = ImGui::GetWindowDrawList();
  ImGuiIO& io = ImGui::GetIO();
  if (!at && S.now) at = S.now->regs.sp() & ~15ull, cur = anchor = S.now->regs.sp();
  const float cw = cellW(), fh = codeSize * scale, lh = std::floor(fh * 1.36f);
  const int lines = std::max(1, (int)(z.y / lh)), digits = doc->img().x64 ? 12 : 8;
  const float x0 = p.x + px(14), xh = x0 + cw * (float)(digits + 2), xa = xh + cw * 50;
  read((size_t)(lines + 1) * 16);
  ImGui::InvisibleButton("alan", {std::max(1.0f, z.x - px(13)), z.y}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
  const bool hov = ImGui::IsItemHovered();
  if (hov && io.MouseWheel != 0 && !io.KeyCtrl) at -= (u64)(i64)(io.MouseWheel * 3) * 16;
  auto pick = [&](u64& a) {
    const int l = std::clamp((int)std::floor((io.MousePos.y - p.y) / lh), 0, lines);
    ascii = io.MousePos.x >= xa - cw;
    int c = ascii ? (int)std::floor((io.MousePos.x - xa) / cw) : (int)std::floor((io.MousePos.x - xh + cw * 0.5f - (io.MousePos.x > xh + cw * 24 ? cw : 0)) / (cw * 3));
    a = at + (u64)l * 16 + (u64)std::clamp(c, 0, 15);
  };
  u64 a = 0;
  if (hov && ImGui::IsMouseClicked(0)) ImGui::SetWindowFocus(), pick(a), cur = a, anchor = io.KeyShift ? anchor : a, half = -1, drag = true;
  if (drag) {
    if (!ImGui::IsMouseDown(0)) drag = false;
    else pick(cur);
  }
  if (hov && ImGui::IsMouseReleased(1)) {
    pick(a);
    if (const auto [x, y] = range(); a < x || a > y) cur = anchor = a;
    ImGui::OpenPopup("belleksag");
  }
  focused = ImGui::IsWindowFocused();
  if (focused && !popupOpen() && !io.WantTextInput) {
    auto step = [&](i64 n) {
      cur += (u64)n, half = -1;
      if (!io.KeyShift) anchor = cur;
      if (cur < at) at = cur & ~15ull;
      else if (cur >= at + (u64)lines * 16) at = (cur & ~15ull) - (u64)(lines - 1) * 16;
    };
    if (!io.KeyCtrl && !io.KeyAlt) {
      if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) step(-1);
      if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) step(1);
      if (ImGui::IsKeyPressed(ImGuiKey_UpArrow)) step(-16);
      if (ImGui::IsKeyPressed(ImGuiKey_DownArrow)) step(16);
      if (ImGui::IsKeyPressed(ImGuiKey_PageUp)) step(-16 * lines);
      if (ImGui::IsKeyPressed(ImGuiKey_PageDown)) step(16 * lines);
      // Yazılan rakamlar doğrudan belleğe gider
      for (ImWchar c : io.InputQueueCharacters) {
        if (!byte(cur)) break;
        if (ascii) {
          if (c >= 0x20 && c < 0x7F) write(cur, {(u8)c}), step(1);
        } else if (c < 0x80 && isxdigit((int)c)) {
          const int v = c <= '9' ? c - '0' : (c | 32) - 'a' + 10;
          if (half < 0) half = v;
          else write(cur, {(u8)(half << 4 | v)}), step(1);
        }
      }
    }
    if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_C, false)) {
      std::string s;
      for (u8 b : selected()) s += (s.empty() ? "" : " ") + std::format("{:02X}", b);
      plat::copyText(s), toast("Baytlar kopyalandı", Ico::Copy);
    }
  }
  const auto [sa, sz] = range();
  static const char* const dig = "0123456789ABCDEF";
  for (int l = 0; l <= lines; l++) {
    const u64 row = at + (u64)l * 16;
    const float y = std::floor(p.y + (float)l * lh), ty = std::floor(y + (lh - fh) / 2);
    ui::text(d, {x0, ty}, cur >= row && cur < row + 16 ? C.dim : C.off, std::format("{:0{}X}", row, digits), Face::Mono);
    for (int c = 0; c < 16; c++) {
      const u64 va = row + (u64)c;
      const float hx = xh + cw * (float)(c * 3) + (c > 7 ? cw : 0), ax = xa + cw * (float)c;
      const u8* b = byte(va);
      if (va >= sa && va <= sz) {
        d->AddRectFilled({hx - cw * 0.4f, y}, {hx + cw * 2.4f, y + lh}, C.pick);
        d->AddRectFilled({ax, y}, {ax + cw, y + lh}, C.pick);
      }
      if (va == cur) d->AddRect({hx - cw * 0.4f, y}, {hx + cw * 2.4f, y + lh}, C.accent, px(3), std::max(1.0f, px(1)));
      if (!b) {
        d->AddText(F.mono, fh, {hx, ty}, alpha(C.off, 0.5f), "??");
        continue;
      }
      const u8 v = *b;
      const bool typing = va == cur && half >= 0;
      const ImU32 col = typing ? C.accent : fresh(va) ? C.bad : !v ? alpha(C.off, 0.6f) : v >= 0x20 && v < 0x7F ? C.string : v == 0xFF ? C.number : C.text;
      const char h2[2] = {typing ? dig[half] : dig[v >> 4], typing ? '_' : dig[v & 15]};
      d->AddText(F.mono, fh, {hx, ty}, col, h2, h2 + 2);
      const char ch = v >= 0x20 && v < 0x7F ? (char)v : '.';
      d->AddText(F.mono, fh, {ax, ty}, fresh(va) ? C.bad : v >= 0x20 && v < 0x7F ? C.text : alpha(C.off, 0.6f), &ch, &ch + 1);
    }
    // Göstergeler: satırdaki sözcüklerin anlamı yazmaçlarla aynı yerden
  }
  if (S.now)
    for (auto& r : S.now->regions)
      if (at >= r.base && at < r.base + r.size && r.size > (u64)lines * 16) {
        double t = (double)((at - r.base) / 16);
        if (scrollBar("kay", {p.x + z.x - px(13), p.y}, {px(13), z.y}, t, (double)(r.size / 16), (double)lines)) at = r.base + (u64)t * 16;
        break;
      }
  if (beginMenu("belleksag")) {
    const size_t n = (size_t)(sz - sa + 1);
    const u64 file = dbg().data().toFile(sa);
    dimText(std::format("{:X}, {} bayt", sa, n).c_str());
    ImGui::Separator();
    if (ImGui::MenuItem("Kopyala", "Ctrl+C")) {
      std::string s;
      for (u8 b : selected()) s += (s.empty() ? "" : " ") + std::format("{:02X}", b);
      plat::copyText(s);
    }
    if (ImGui::MenuItem("Gösterdiği yere git")) {
      const size_t w = doc->img().x64 ? 8 : 4;
      act("", [this, sa, w](Debugger& D, std::string& e) {
        const auto b = D.read(sa, w);
        if (b.size() < w) return e = "Burası okunamıyor", false;
        u64 v = 0;
        std::memcpy(&v, b.data(), w);
        return later([this, v] { go(v); }), true;
      });
    }
    const int w = sa % 8 == 0 && doc->img().x64 && n > 4 ? 8 : sa % 4 == 0 ? 4 : sa % 2 == 0 ? 2 : 1;
    if (ImGui::MenuItem("Buraya kim yazıyor?")) watchPlace(sa, w, false);
    if (ImGui::MenuItem("Buraya kim dokunuyor? (okuyan da)")) watchPlace(sa, w, true);
    if (ImGui::BeginMenu("Doldur")) {
      if (ImGui::MenuItem("00")) write(sa, std::vector<u8>(n, 0));
      if (ImGui::MenuItem("90 (nop)")) write(sa, std::vector<u8>(n, 0x90));
      ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Buranın kodunu göster")) {
      if (file && doc->img().isCode(file)) app::go(file, Page::Debug);
      else showLive(sa);
    }
    if (ImGui::MenuItem("Buradaki hâlini dosyaya kaydet", nullptr, false, file != 0)) {
      std::string err;
      const auto v = selected();
      if (!v.empty() && doc->s->patch(file, v, err)) touched(), toast("Yamalara eklendi. Yamalar sayfasından dosyaya yazabilirsin", Ico::Pencil);
      else toast(err.empty() ? "Burası okunamıyor" : err, Ico::Warning);
    }
    if (ImGui::MenuItem("Hex sayfasında göster", nullptr, false, file != 0)) app::go(file, Page::Hex);
    endMenu();
  }
  ImGui::SetCursorScreenPos(p), ImGui::Dummy({1, 1});
  ImGui::EndChild();
}

// ---------------------------------------------------------------- yazmaçlar ve yığın

void valueMenu(const char* id, const std::string& name, u64 v, const DebugMeaning& m, std::function<bool(Debugger&, u64, std::string&)> set) {
  if (!beginMenu(id)) return;
  dimText((name + " = " + hex(v)).c_str());
  ImGui::Separator();
  if (ImGui::MenuItem("Değiştir...", "çift tıkla")) askValue(name, v, set);
  if (ImGui::MenuItem("Sıfırla")) act("", [set](Debugger& D, std::string& e) { return set(D, 0, e); });
  ImGui::Separator();
  if (ImGui::MenuItem("Bellekte göster")) M.go(v);
  if (m.file && ImGui::MenuItem("Kodda göster")) go(m.file, doc->img().isCode(m.file) ? Page::Debug : Page::Hex);
  if (!m.file && m.kind == DebugMeaning::Api && ImGui::MenuItem("Kodunu göster")) showLive(v);
  if (ImGui::MenuItem("Değeri kopyala")) plat::copyText(hex(v));
  if (!m.text.empty() && ImGui::MenuItem("Anlamını kopyala")) plat::copyText(m.text);
  endMenu();
}

void registers(ImVec2 z) {
  if (S.tab == TRecord && recordStep()) return recordRegisters(z);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(10), px(8)});
  ImGui::BeginChild("yazmaclar", z, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  if (!S.now) return ImGui::EndChild();
  const Snap& N = *S.now;
  const float rh = px(22), w = ImGui::GetContentRegionAvail().x;
  const int digits = doc->img().x64 ? 16 : 8;
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float vx = px(40), mx = vx + ui::width(std::string((size_t)digits, '0'), Face::Mono, 14) + px(12);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  u64 flags = 0;
  for (size_t i = 0; i < N.regs.r.size(); i++) {
    const auto& [n, v] = N.regs.r[i];
    if (n == "eflags") { flags = v; continue; }
    const bool err = n == "hata";
    if (n == "rip" || n == "eip" || err) ImGui::Dummy({w, px(6)});
    const ImVec2 p = ImGui::GetCursorScreenPos();
    ImGui::PushID((int)i);
    ImGui::InvisibleButton("y", {w, rh}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    const bool hov = ImGui::IsItemHovered();
    if (S.reg == (int)i || hov) d->AddRectFilled({p.x - px(4), p.y}, {p.x + w + px(4), p.y + rh}, S.reg == (int)i ? C.select : C.hover, px(4));
    const float y = p.y + (rh - lineOf(Face::Mono, 14)) / 2;
    const bool changed = S.before && S.before->regs.get(n) != v;
    ui::text(d, {p.x, y}, C.dim, n, Face::Mono, 14);
    if (err) {
      const std::string t = std::to_string(v) + "  " + errorText(v);
      textClip(d, {p.x + vx, y}, w - vx, v ? C.text : C.off, t, Face::Mono, 14);
    } else {
      ui::text(d, {p.x + vx, y}, changed ? C.bad : v ? C.text : C.off, std::format("{:0{}X}", v, digits), Face::Mono, 14);
      const DebugMeaning& m = N.means[i];
      textClip(d, {p.x + mx, y}, w - mx, meaningColor(m.kind), m.text, Face::Mono, 14);
      if (hov && m.text.size() > 20) tip(m.text.c_str());
      auto set = [n = n](Debugger& D, u64 x, std::string& e) { return D.setRegister(n, x, e); };
      if (ImGui::IsItemClicked()) S.reg = (int)i;
      if (hov && ImGui::IsMouseDoubleClicked(0)) askValue(n, v, set);
      if (ImGui::IsItemClicked(1)) S.reg = (int)i, ImGui::OpenPopup("ysag");
      valueMenu("ysag", n, v, m, set);
    }
    ImGui::PopID();
  }
  ImGui::PopStyleVar();
  gap(8);
  // Bayraklar: tıklayınca tersine döner
  static const struct { const char* n; int bit; const char* what; } fl[] = {{"ZF", 6, "Sonuç sıfır / eşit"}, {"CF", 0, "Taşma (işaretsiz)"}, {"SF", 7, "Sonuç eksi"}, {"OF", 11, "Taşma (işaretli)"}, {"PF", 2, "Çift sayıda 1 biti"}, {"AF", 4, "Yarım taşma"}, {"DF", 10, "Metin komutları geriye doğru"}};
  for (size_t i = 0; i < std::size(fl); i++) {
    const bool on = flags >> fl[i].bit & 1, ch = S.before && ((S.before->regs.get("eflags") ^ flags) >> fl[i].bit & 1);
    if (i % 4) ImGui::SameLine(0, px(6));
    if (chipButton(std::format("{} {}##{}", fl[i].n, (int)on, i).c_str(), ch ? C.bad : on ? C.accent : C.off, (std::string(fl[i].what) + "\nTıkla: tersine çevir").c_str()))
      act("", [v = flags ^ (1ull << fl[i].bit)](Debugger& D, std::string& e) { return D.setRegister("eflags", v, e); });
  }
  gap(8);
  if (chipButton(S.xmm ? "XMM gizle" : "XMM göster", C.dim)) S.xmm = !S.xmm;
  if (S.xmm) {
    gap(4);
    for (size_t i = 0; i < N.regs.xmm.size(); i++) {
      const auto& b = N.regs.xmm[i];
      const ImVec2 p = ImGui::GetCursorScreenPos();
      std::string s;
      for (int k = 15; k >= 0; k--) s += std::format("{:02X}", b[(size_t)k]);
      const bool ch = S.before && i < S.before->regs.xmm.size() && S.before->regs.xmm[i] != b;
      ImGui::Dummy({w, px(18)});
      ui::text(d, p, C.dim, std::format("xmm{}", i), Face::Mono, 13);
      textClip(d, {p.x + px(46), p.y}, w - px(46), ch ? C.bad : std::all_of(b.begin(), b.end(), [](u8 x) { return !x; }) ? C.off : C.text, s, Face::Mono, 13);
      float f4[4];
      double f8[2];
      std::memcpy(f4, b.data(), 16), std::memcpy(f8, b.data(), 16);
      if (ImGui::IsItemHovered()) tip(std::format("float  {:g}  {:g}  {:g}  {:g}\ndouble  {:g}  {:g}", f4[0], f4[1], f4[2], f4[3], f8[0], f8[1]).c_str());
    }
  }
  if (std::any_of(N.regs.st.begin(), N.regs.st.end(), [](double v) { return v != 0; })) {
    gap(4);
    for (size_t i = 0; i < N.regs.st.size(); i++) dimText(std::format("st({})  {:g}", i, N.regs.st[i]).c_str());
  }
  ImGui::EndChild();
}

void stackPane(ImVec2 z) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(10), px(6)});
  ImGui::BeginChild("yigin", z, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  if (!S.now) return ImGui::EndChild();
  const Snap& N = *S.now;
  const float rh = px(21), w = ImGui::GetContentRegionAvail().x;
  const size_t word = doc->img().x64 ? 8 : 4;
  const int digits = (int)word * 2;
  const float vx = px(52), mx = vx + ui::width(std::string((size_t)digits, '0'), Face::Mono, 14) + px(12);
  ImDrawList* d = ImGui::GetWindowDrawList();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  ImGuiListClipper c;
  c.Begin((int)N.stack.size(), rh);
  while (c.Step())
    for (int k = c.DisplayStart; k < c.DisplayEnd; k++) {
      const size_t i = (size_t)k;
      const u64 at = N.regs.sp() + i * word, v = N.stack[i];
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImGui::PushID(k);
      ImGui::InvisibleButton("s", {w, rh}, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
      const bool hov = ImGui::IsItemHovered();
      if (S.slot == k || hov) d->AddRectFilled({p.x - px(4), p.y}, {p.x + w + px(4), p.y + rh}, S.slot == k ? C.select : C.hover, px(4));
      const float y = p.y + (rh - lineOf(Face::Mono, 14)) / 2;
      // Dönüş adresleri çağrı yığınında da vardır
      const bool ret = std::any_of(N.frames.begin(), N.frames.end(), [&](const DebugFrame& f) { return v && f.sp == at && f.from == v; });
      ui::text(d, {p.x, y}, k ? C.off : C.accent, k ? std::format("+{:X}", i * word) : std::string(doc->img().x64 ? "rsp" : "esp"), Face::Mono, 14);
      ui::text(d, {p.x + vx, y}, ret ? C.accent : v ? C.text : C.off, std::format("{:0{}X}", v, digits), Face::Mono, 14);
      const DebugMeaning& m = N.stackMeans[i];
      textClip(d, {p.x + mx, y}, w - mx, ret ? C.accent : meaningColor(m.kind), ret ? "dönüş: " + m.text : m.text, Face::Mono, 14);
      if (hov && m.text.size() > 24) tip(m.text.c_str());
      auto set = [at, word](Debugger& D, u64 x, std::string& e) { return D.write(at, std::span((const u8*)&x, word), e); };
      if (ImGui::IsItemClicked()) S.slot = k;
      if (hov && ImGui::IsMouseDoubleClicked(0)) askValue(std::format("{:X}", at), v, set);
      if (ImGui::IsItemClicked(1)) S.slot = k, ImGui::OpenPopup("ssag");
      valueMenu("ssag", std::format("[{:X}]", at), v, m, set);
      ImGui::PopID();
    }
  ImGui::PopStyleVar();
  ImGui::EndChild();
}

}  // namespace

void liveMemory(u64 at) { M.go(at); }
void liveCode(u64 at, u64 file) {
  if (!file && debugAlive()) file = dbg().data().toFile(at);
  if (file && doc->img().isCode(file)) S.showLive = false, go(file, Page::Debug, doc->p().functionContaining(file) != curFunc());
  else if (at && debugAlive()) showLive(at);
  else if (at) toast("Bu kod dosyanın dışında; görmek için program çalışıyor olmalı", Ico::Info);
}

namespace {

// Bellekten bir parçayı olduğu gibi dosyaya yazar; okunamayan yerler sıfır kalır
void saveMemory(u64 at, u64 size) {
  const std::wstring p = plat::pickSave(L"Belleği dosyaya kaydet", std::format(L"{}_{:X}.bin", toWide(doc->name), at), {{L"Ham veri", L"*.bin"}, {L"Bütün dosyalar", L"*.*"}});
  if (p.empty()) return;
  act("", [p, at, size](Debugger& D, std::string& e) {
    std::ofstream o(std::filesystem::path(p), std::ios::binary);
    size_t got = 0;
    for (u64 i = 0; i < size && o; i += 1 << 20) {
      std::vector<u8> ok;
      const auto b = D.read(at + i, (size_t)std::min<u64>(1 << 20, size - i), &ok);
      got += (size_t)std::count(ok.begin(), ok.end(), (u8)1);
      o.write((const char*)b.data(), (std::streamsize)b.size());
    }
    if (!o) return e = "Dosya yazılamadı", false;
    later([got] { toast(human(got) + " yazıldı", Ico::Save); });
    return true;
  });
}

// ---------------------------------------------------------------- alttaki sekmeler

void goLive(u64 at, const DebugMeaning& m) { liveCode(at, m.file); }

void stopsTab(ImVec2 z) {
  const auto o = doc->s->overrides();
  std::vector<std::pair<u64, Overrides::Stop>> v(o->stops.begin(), o->stops.end());
  // x64dbg komutlarının ve eklentilerin koydukları, donanım ve bellek noktaları: Neşter'in listesinde yoktur
  struct Item { u64 va = 0; Overrides::Stop t; int other = -1; u64 hits = 0; };
  std::vector<Item> all;
  std::vector<bool> known(S.now ? S.now->breaks.size() : 0);
  for (auto& [va, t] : v) {
    Item x{va, t};
    const std::string api = doc->p().importIndex(va) >= 0 ? doc->p().label(va) : "";
    for (size_t i = 0; i < known.size(); i++) {
      const auto& b = S.now->breaks[i];
      if (b.type == 1 && (api.empty() ? dbg().data().toFile(b.at) == va : S.now->breakAt[i].text.ends_with(api))) known[i] = true, x.hits = b.hits;
    }
    all.push_back(std::move(x));
  }
  for (size_t i = 0; i < known.size(); i++)
    if (const auto& b = S.now->breaks[i]; !known[i] && !b.once) {
      Item x;
      x.t.condition = b.condition, x.t.on = b.on, x.other = (int)i, x.hits = b.hits;
      all.push_back(std::move(x));
    }
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(4)});
  static std::string add;
  if (input("##ekle", "Nerede dursun? Fonksiyon, adres ya da API: main, CreateFileW", add, px(400), Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue) && !add.empty()) {
    u64 va = 0;
    if (doc->p().find(add, va) && doc->img().contains(va)) setStop(va, Overrides::Stop{}), add.clear();
    else if (debugAlive()) act("", [d = doc, x = add](Debugger& D, std::string& e) { const auto a = D.evaluate(x, d->s.get()); return a ? D.setBreak(*a, "", "", false, e) : (e = "Bulunamadı: " + x, false); }), add.clear();
    else toast("Bulunamadı: " + add, Ico::Warning);
  }
  ImGui::SameLine(0, px(8));
  eventsButton();
  ImGui::SetCursorScreenPos({p.x + px(4), p.y + px(42)});
  if (all.empty()) return ImGui::BeginChild("bos", {z.x, z.y - px(42)}), dimText("  Henüz durma noktası yok. Kodda bir satırdayken F2'ye bas ya da yukarıya bir API adı yaz."), ImGui::EndChild();
  const auto e = S.stops.draw("noktalar", {z.x - px(8), z.y - px(44)}, {{"", 34}, {"Yer", -4}, {"Tür", 90}, {"Koşul", -2}, {"Günlük yazısı", -2}, {"Kaç kez", 80}}, all.size(), [&](size_t i, int c) -> Cell {
    const auto& [va, t, other, hits] = all[i];
    if (!c) return {"", t.on ? C.bad : C.off, false, Ico::Dot};
    if (c == 2) {
      const int type = other < 0 ? 1 : S.now->breaks[(size_t)other].type;
      return {type == 2 ? "donanım" : type == 4 ? "bellek" : other < 0 ? "" : "x64dbg", C.dim};
    }
    if (c == 1 && other >= 0) {
      const std::string& s = S.now->breakAt[(size_t)other].text;
      return {s.empty() ? hex(S.now->breaks[(size_t)other].at) : s, t.on ? C.text : C.off, true};
    }
    if (c == 1) {
      const int f = doc->p().functionContaining(va);
      const u64 off = f >= 0 ? va - doc->fn((u32)f).va : 0;
      return {f >= 0 ? funcTitle((u32)f) + (off ? std::format("+0x{:X}", off) : "") : doc->p().label(va), t.on ? C.text : C.off, true};
    }
    if (c == 3) return {t.condition, 0, true};
    if (c == 4) return {t.log, C.dim, true};
    return {hits ? std::to_string(hits) : "", C.dim};
  });
  if (e.doubled >= 0) all[(size_t)e.doubled].other < 0 ? liveCode(0, all[(size_t)e.doubled].va) : liveCode(S.now->breaks[(size_t)all[(size_t)e.doubled].other].at);
  if (e.context >= 0) ImGui::OpenPopup("noktasag");
  if (S.stops.sel >= 0 && (size_t)S.stops.sel < all.size() && beginMenu("noktasag")) {
    auto [va, t, other, hits] = all[(size_t)S.stops.sel];
    if (other >= 0) {
      const auto b = S.now->breaks[(size_t)other];
      if (ImGui::MenuItem("Yerine git", "çift tıkla")) b.type == 4 ? liveMemory(b.at) : liveCode(b.at);
      if (ImGui::MenuItem("Kaldır")) act("", [b](Debugger& D, std::string& out) { return D.command(std::format("{} {:X}", b.type == 2 ? "bphwc" : b.type == 4 ? "bpmc" : "bc", b.at), out); });
      return endMenu();
    }
    if (ImGui::MenuItem(t.on ? "Kapat" : "Aç")) t.on = !t.on, setStop(va, t);
    if (ImGui::MenuItem("Koşul ve günlük...")) askStop(va);
    if (ImGui::MenuItem("Kaldır", "F2")) setStop(va, std::nullopt);
    if (ImGui::MenuItem("Hepsini kaldır")) for (auto& [a, q] : v) setStop(a, std::nullopt);
    endMenu();
  }
}

void logTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  if (S.logRows.size() > 20000) S.logRows.clear();
  const auto more = dbg().log(S.logRows.size());
  for (auto& l : more) {
    Row r;
    r.text = shown(l);
    r.spans.push_back({0, (uint32_t)r.text.size(), C.dim});
    S.logRows.push_back(std::move(r));
  }
  LineView::Source s;
  s.count = S.logRows.size(), s.gutter = px(8);
  s.row = [](size_t i) -> const Row& { return S.logRows[i]; };
  if (!more.empty() && s.count) S.log.reveal(s.count - 1, false);
  const float ih = px(42);
  S.log.draw("gunluk", {z.x, std::max(px(20), z.y - ih)}, s);
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + z.y - ih + px(5)});
  if (input("##komut", "x64dbg komutu: bp CreateFileW, rsp+20, log \"{rax}\"", S.command, z.x - px(20), Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue) && !S.command.empty()) {
    act("", [d = doc, c = S.command](Debugger&, std::string& e) { return d->s->command("x64dbg " + c, e); });
    S.command.clear(), ImGui::SetKeyboardFocusHere(-1);
  }
}

void outputTab(ImVec2 z) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float ih = px(42);
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + px(4)});
  ImGui::BeginChild("cikti", {z.x - px(20), std::max(px(20), z.y - ih - px(4))}, 0, ImGuiWindowFlags_NoNav);
  const std::string o = doc->s->run->output();
  {
    Use u(Face::Mono, 14.5f);
    if (o.empty()) dimText("Program henüz bir şey yazmadı. Pencereli programların çıktısı olmaz.");
    else ImGui::TextUnformatted(o.size() > 60000 ? o.c_str() + o.size() - 60000 : o.c_str());
  }
  if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY() - px(30)) ImGui::SetScrollHereY(1);
  ImGui::EndChild();
  ImGui::SetCursorScreenPos({p.x + px(10), p.y + z.y - ih + px(5)});
  if (input("##girdi", "Programa yaz (Enter gönderir)", S.input, z.x - px(20), Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue)) {
    act("", [t = S.input + "\r\n"](Debugger& D, std::string& e) { return D.input(t) || (e = "Program girdi beklemiyor", false); });
    S.input.clear(), ImGui::SetKeyboardFocusHere(-1);
  }
}

void tabs(ImVec2 z) {
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {0, 0});
  ImGui::BeginChild("alt", z, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  const ImVec2 p = ImGui::GetWindowPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  const float h = px(32);
  d->AddRectFilled(p, {p.x + z.x, p.y + h}, C.panel);
  d->AddRectFilled({p.x, p.y + h - 1}, {p.x + z.x, p.y + h}, C.border);
  float x = p.x + px(6);
  const bool menus = S.now && std::any_of(S.now->menus.begin(), S.now->menus.end(), [](const DebugMenu& m) { return m.entry; });
  std::vector<std::pair<int, std::string>> list;
  float whole = px(6);
  for (int i = 0; i < TCount; i++) {
    if (i == TPlugins && !menus) continue;
    std::string s = kTabs[i];
    if (i == TStops)
      if (const size_t n = doc->s->overrides()->stops.size()) s += std::format("  {}", n);
    whole += ui::width(s, Face::Text, 14.5f) + px(20);
    list.push_back({i, std::move(s)});
  }
  auto tab = [&](const char* id, const std::string& s, bool on) {
    const float w = ui::width(s, Face::Text, 14.5f) + px(20);
    ImGui::SetCursorScreenPos({x, p.y});
    const bool hit = ImGui::InvisibleButton(id, {w, h});
    ui::text(d, {x + px(10), p.y + (h - lineOf(Face::Text, 14.5f)) / 2}, on || ImGui::IsItemHovered() ? C.text : C.dim, s, Face::Text, 14.5f);
    if (on) d->AddRectFilled({x + px(8), p.y + h - px(2.5f)}, {x + w - px(8), p.y + h}, C.accent);
    x += w;
    return hit;
  };
  // Sığmayanlar "Diğer" menüsündedir; seçilen onlardan biriyse düğmede onun adı yazar
  const float room = p.x + z.x - (whole > z.x ? px(130) : 0);
  size_t shown_ = 0;
  for (; shown_ < list.size() && x + ui::width(list[shown_].second, Face::Text, 14.5f) + px(20) <= room; shown_++)
    if (tab(std::format("t{}", list[shown_].first).c_str(), list[shown_].second, S.tab == list[shown_].first)) S.tab = list[shown_].first;
  if (shown_ < list.size()) {
    std::string s = "Diğer";
    bool on = false;
    for (size_t k = shown_; k < list.size(); k++)
      if (list[k].first == S.tab) s = list[k].second, on = true;
    if (tab("diger", s + "  ", on)) ImGui::OpenPopup("digerleri");
    icon(d, Ico::Down, {x - px(12), p.y + h / 2 + px(1)}, 13, C.dim);
    if (beginMenu("digerleri")) {
      for (size_t k = shown_; k < list.size(); k++)
        if (ImGui::MenuItem(list[k].second.c_str(), nullptr, S.tab == list[k].first)) S.tab = list[k].first;
      endMenu();
    }
  }
  ImGui::SetCursorScreenPos({p.x, p.y + h});
  const ImVec2 in{z.x, z.y - h};
  const Snap* N = S.now.get();
  float head = 0;  // tablonun üstünde duran düğmelerin boyu
  auto grid = [&](Grid& g, const char* id, const std::vector<Column>& cols, size_t n, const std::function<Cell(size_t, int)>& cell) {
    ImGui::SetCursorScreenPos({p.x + px(4), p.y + h + head + px(2)});
    return g.draw(id, {in.x - px(8), in.y - head - px(4)}, cols, n, cell);
  };
  switch (S.tab) {
    case TMemory: M.draw(in); break;
    case TLog: logTab(in); break;
    case TStops: stopsTab(in); break;
    case TOutput: outputTab(in); break;
    case TRecord: recordTab(in); break;
    case TResults: resultsTab(in); break;
    case TScript: scriptTab(in); break;
    case TThings: thingsTab(in); break;
    case TSieve: sieveTab(in); break;
    case TModules: modulesTab(in); break;
    case TValues: valuesTab(in); break;
    case TStack:
      if (N && !doc->img().x64) {  // 32 bitte istisna işleyicileri de yığındadır
        ImGui::SetCursorScreenPos({p.x + px(10), p.y + h + px(6)});
        segmented("zincir", S.chain, {"Çağrılar", "SEH zinciri"});
        head = px(40);
        if (S.chain) {
          const auto e = grid(S.seh, "seh", {{"İstisnayı yakalayan kod", -3}, {"Adresi", 170}, {"Yığındaki yeri", 170}}, N->seh.size(), [&](size_t i, int c) -> Cell {
            if (c == 0) return {N->sehAt[i].text, meaningColor(N->sehAt[i].kind), true};
            return {hex(c == 1 ? N->seh[i].second : N->seh[i].first), C.dim, true};
          });
          if (e.clicked >= 0) goLive(N->seh[(size_t)e.clicked].second, N->sehAt[(size_t)e.clicked]);
          break;
        }
      }
      if (N) {
        const auto e = grid(S.frames, "cagrilar", {{"Fonksiyon", -3}, {"Çağıran", -3}, {"Yığındaki yeri", 170}}, N->frames.size(), [&](size_t i, int c) -> Cell {
          if (c == 0) return {N->frameAt[i].text.empty() ? hex(N->frames[i].at) : N->frameAt[i].text, meaningColor(N->frameAt[i].kind), true};
          if (c == 1) return {N->frameFrom[i].text.empty() ? (N->frames[i].from ? hex(N->frames[i].from) : "") : N->frameFrom[i].text, meaningColor(N->frameFrom[i].kind), true};
          return {hex(N->frames[i].sp), C.off, true};
        });
        if (e.doubled >= 0) goLive(N->frames[(size_t)e.doubled].from, N->frameFrom[(size_t)e.doubled]);
        if (e.clicked >= 0) goLive(N->frames[(size_t)e.clicked].at, N->frameAt[(size_t)e.clicked]);
      }
      break;
    case TThreads:
      if (N) {
        const auto e = grid(S.threads, "isler", {{"No", 90}, {"Nerede", -3}, {"Başladığı yer", -3}, {"Durum", 130}, {"Ad", -2}}, N->threads.size(), [&](size_t i, int c) -> Cell {
          const auto& t = N->threads[i];
          if (c == 0) return {std::to_string(t.tid), t.current ? C.accent : C.text, true};
          if (c == 1) return {N->threadAt[i].text, meaningColor(N->threadAt[i].kind), true};
          if (c == 2) return {N->threadStart[i].text, meaningColor(N->threadStart[i].kind), true};
          if (c == 3) return {t.current ? "gösterilen" : t.suspended ? "donduruldu" : "", C.dim};
          return {t.name, C.dim};
        });
        if (e.doubled >= 0) moved(), act("", [t = N->threads[(size_t)e.doubled].tid](Debugger& D, std::string& er) { return D.selectThread(t, er); });
        if (e.context >= 0) ImGui::OpenPopup("issag");
        if (S.threads.sel >= 0 && (size_t)S.threads.sel < N->threads.size() && beginMenu("issag")) {
          const auto t = N->threads[(size_t)S.threads.sel];
          if (ImGui::MenuItem("Buna geç", "çift tıkla")) moved(), act("", [t](Debugger& D, std::string& er) { return D.selectThread(t.tid, er); });
          if (ImGui::MenuItem(t.suspended ? "Çöz" : "Dondur")) act("", [t](Debugger& D, std::string& er) { return D.freezeThread(t.tid, !t.suspended, er); });
          endMenu();
        }
      }
      break;
    case TMap:
      if (N) {
        const auto e = grid(S.map, "harita", {{"Adres", 170}, {"Boy", 110}, {"İzin", 220}, {"Tür", 100}, {"Ne", -1}}, N->regions.size(), [&](size_t i, int c) -> Cell {
          const auto& r = N->regions[i];
          if (c == 0) return {hex(r.base), C.text, true};
          if (c == 1) return {human(r.size), C.dim};
          if (c == 2) return {protectName(r.protect), (r.protect & 0xF0) && (r.protect & 0xFF) >= PAGE_EXECUTE_READWRITE ? C.warn : C.dim};
          if (c == 3) return {r.type == MEM_IMAGE ? "modül" : r.type == MEM_MAPPED ? "eşlenmiş" : "özel", C.dim};
          return {r.info, 0};
        });
        if (e.doubled >= 0) M.go(N->regions[(size_t)e.doubled].base);
        if (e.context >= 0) ImGui::OpenPopup("bolgesag");
        if (S.map.sel >= 0 && (size_t)S.map.sel < N->regions.size() && beginMenu("bolgesag")) {
          const DebugRegion r = N->regions[(size_t)S.map.sel];
          if (ImGui::MenuItem("Bellekte göster", "çift tıkla")) M.go(r.base);
          if (ImGui::MenuItem("Kodunu göster", nullptr, false, (r.protect & 0xF0) != 0)) liveCode(r.base);
          if (ImGui::BeginMenu("İznini değiştir")) {
            static const std::pair<const char*, u32> kinds[] = {{"Yalnız okunur", PAGE_READONLY}, {"Okunur, yazılır", PAGE_READWRITE}, {"Okunur, çalışır", PAGE_EXECUTE_READ}, {"Okunur, yazılır, çalışır", PAGE_EXECUTE_READWRITE}, {"Erişim yok", PAGE_NOACCESS}};
            for (auto& [name, prot] : kinds)
              if (ImGui::MenuItem(name, nullptr, (r.protect & 0xFF) == prot)) act("", [r, prot = prot](Debugger& D, std::string& e2) { return D.protect(r.base, r.size, prot, e2); });
            ImGui::EndMenu();
          }
          ImGui::Separator();
          if (ImGui::MenuItem("Dosyaya kaydet...")) later([r] { saveMemory(r.base, r.size); });
          if (ImGui::MenuItem("Adresini kopyala")) plat::copyText(hex(r.base));
          endMenu();
        }
      }
      break;
    case TPlugins:
      if (N) {
        ImGui::SetCursorScreenPos({p.x + px(12), p.y + h + px(10)});
        ImGui::BeginChild("eklentimenusu", {in.x - px(24), in.y - px(14)}, 0, ImGuiWindowFlags_NoNav);
        std::function<std::string(int)> way = [&](int id) -> std::string {
          for (auto& m : N->menus)
            if (m.id == id) { const std::string up = m.parent >= 256 ? way(m.parent) : ""; return up.empty() ? m.title : up + " / " + m.title; }
          return "";
        };
        for (auto& m : N->menus)
          if (m.entry && m.title != "-") {
            ImGui::PushID(m.id);
            const std::string group = way(m.parent);
            if (button((m.title + "##m").c_str())) {
              const u64 code = S.showLive && S.live && S.liveView.cursor() < S.live->rows.size() ? S.live->rows[S.liveView.cursor()].va : dbg().data().toLive(here.va);
              act("", [id = m.id, code, memory = M.cur](Debugger& D, std::string&) { return D.clickMenu(id, code, memory), true; });
            }
            ImGui::SameLine(0, px(10)), ImGui::AlignTextToFramePadding(), dimText(group.c_str());
            ImGui::PopID();
          }
        ImGui::EndChild();
      }
      break;
    default: break;
  }
  ImGui::EndChild();
}

// ---------------------------------------------------------------- üst çubuk ve kod

void splitterH(const char* id, float& h, float lo, float hi, float w) {  // alttaki alanın boyunu değiştirir
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float z = px(7);
  ImGui::InvisibleButton(id, {std::max(1.0f, w), z});
  const bool act_ = ImGui::IsItemActive(), hov = ImGui::IsItemHovered();
  if (act_ || hov) ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
  if (act_) h -= ImGui::GetIO().MouseDelta.y / scale;
  h = std::clamp(h, lo, std::max(lo, hi));
  ImGui::GetWindowDrawList()->AddRectFilled({p.x, p.y + std::floor(z / 2)}, {p.x + w, p.y + std::floor(z / 2) + std::max(1.0f, px(act_ || hov ? 2 : 1))}, act_ || hov ? C.accent : C.border);
}

void topBar(float w) {
  Debugger& D = dbg();
  const bool paused = D.paused();
  const float h = px(46);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(10), px(7)});
  ImGui::BeginChild("komutlar", {w, h}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  ImGui::PopStyleVar();
  const ImVec2 p = ImGui::GetWindowPos();
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (iconButton("devam", Ico::Play, "Devam et (F9)", paused, false, 32)) doRun();
  ImGui::SameLine(0, px(3));
  if (iconButton("duraklat", Ico::Pause, "Duraklat (F12)", D.state() == Debugger::State::Running, false, 32)) doPause();
  ImGui::SameLine(0, px(3));
  if (iconButton("bitir", Ico::Stop, "Programı bitir (Ctrl+F2)", true, false, 32)) doStop();
  ImGui::SameLine(0, px(12));
  if (iconButton("gir", Ico::StepInto, "Bir komut ilerle, çağrının içine gir (F7)", paused, false, 32)) doStep(0);
  ImGui::SameLine(0, px(3));
  if (iconButton("gec", Ico::StepOver, cfg.dbgC && !S.showLive ? "Bir satır ilerle (F8)" : "Bir komut ilerle, çağrının üstünden geç (F8)", paused, false, 32)) cfg.dbgC && !S.showLive ? stepLine() : doStep(1);
  ImGui::SameLine(0, px(3));
  if (iconButton("cik", Ico::StepOut, "Fonksiyon dönene kadar çalıştır (Ctrl+F9)", paused, false, 32)) doStep(2);
  ImGui::SameLine(0, px(3));
  if (iconButton("imlec", Ico::Target, "İmlecin olduğu satıra kadar çalıştır (F4)", paused && !S.showLive, false, 32)) doRunTo(D.data().toLive(here.va));
  ImGui::SameLine(0, px(16));
  const ImVec2 q = ImGui::GetCursorScreenPos();
  // Sağda: görünüm; ortada durum
  float right = px(210);
  const DebugFrame* own = nullptr;  // kendi koduna dönülecek yer
  if (paused && S.now && !S.now->file)
    for (auto& f : S.now->frames)
      if (D.data().toFile(f.from)) { own = &f; break; }
  if (own) right += px(180);
  const float room = p.x + w - right - q.x - px(10), cy = p.y + h / 2;
  std::string s;
  ImU32 c = C.good;
  if (S.starting || D.state() == Debugger::State::Starting) {
    s = "Başlatılıyor", c = C.dim;
  } else if (paused) {
    c = C.warn;
    const DebugStop at = D.where();
    std::string where = hex(at.at);
    if (S.now && S.now->at.at == at.at && !S.now->frameAt.empty() && !S.now->frameAt[0].text.empty()) where = S.now->frameAt[0].text;
    std::string why = S.now && S.now->at.at == at.at && !S.now->call.empty() ? S.now->call : stopText(at);
    s = "Durdu: " + why + "  ·  " + where;
    if (const std::string pc = D.place(); !pc.empty()) s += "  ·  " + pc;
  } else {
    s = std::format("Çalışıyor  {:.0f} sn", ImGui::GetTime() - S.since);
    if (const std::string at = D.place(); !at.empty()) s += "  ·  " + at;
    if (const size_t n = doc->s->run->eventCount()) s += std::format("  ·  {} olay toplandı", n);
  }
  const float sw = std::max(1.0f, std::min(room, px(20) + ui::width(s, Face::Bold, 15.5f)));
  if (ImGui::InvisibleButton("nerede", {sw, px(32)}) && paused) showStop();
  if (paused) tip("Durduğu yere git");
  d->AddCircleFilled({q.x + px(5), cy}, px(4.5f), c);
  textClip(d, {q.x + px(18), cy - lineOf(Face::Bold, 15.5f) / 2}, room - px(18), paused && ImGui::IsItemHovered() ? C.accent : C.text, s, Face::Bold, 15.5f);
  ImGui::SetCursorScreenPos({p.x + w - right, p.y + px(8)});
  if (own) {
    if (button("Kendi koduna dön", Look::Outline, Ico::Back, px(170))) doRunTo(own->from);
    tip("Bu programın kodundaki dönüş yerine kadar çalıştırır");
    ImGui::SameLine(0, px(10));
  }
  int view = cfg.dbgC;
  if (segmented("gorunum", view, {"Assembly", "C kodu"})) cfg.dbgC = view != 0, S.showLive = false, jump++;
  ImGui::EndChild();
  const ImVec2 b = ImGui::GetCursorScreenPos();
  ImGui::GetWindowDrawList()->AddRectFilled({b.x, p.y + h - 1}, {b.x + w, p.y + h}, C.border);
}

void codeArea(ImVec2 z) {
  if (!S.showLive || !S.live) return drawDebugCode(z, cfg.dbgC, !M.focused);
  const ImVec2 p = ImGui::GetCursorScreenPos();
  const float h = px(30);
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + z.x, p.y + h}, alpha(C.accent, 0.10f));
  const bool own = dbg().data().toFile(S.live->from) != 0;
  textClip(d, {p.x + px(14), p.y + (h - lineOf(Face::Text, 14.5f)) / 2}, z.x - px(60), C.text, S.live->head + (own ? "   dosyadakinden farklı: bellekteki hâli gösteriliyor" : "   bu dosyanın dışında"), Face::Text, 14.5f);
  ImGui::SetCursorScreenPos({p.x + z.x - px(34), p.y + px(2)});
  if (iconButton("dosyaya", Ico::Close, "Dosyanın koduna dön", true, false, 26)) S.showLive = false;
  ImGui::SetCursorScreenPos({p.x, p.y + h});
  const int digits = doc->img().x64 ? 12 : 8;
  LineView::Source s;
  s.count = S.live->rows.size();
  s.gutter = px(26) + cellW() * (float)digits + px(12);
  s.row = [](size_t i) -> const Row& { return S.live->rows[i]; };
  s.paintGutter = [&](ImDrawList* g, size_t i, ImVec2 q, float lh) {
    const u64 va = S.live->rows[i].va;
    const bool now = S.now && S.now->at.at == va && dbg().paused();
    if (now) g->AddRectFilled(q, {q.x + z.x, q.y + lh}, alpha(C.warn, 0.16f));
    if (S.now && std::any_of(S.now->breaks.begin(), S.now->breaks.end(), [&](const nester::DebugBreak& b) { return b.at == va; })) g->AddCircleFilled({q.x + px(12), q.y + lh / 2}, px(5), C.bad);
    if (now) g->AddTriangleFilled({q.x + px(8), q.y + lh / 2 - px(5)}, {q.x + px(18), q.y + lh / 2}, {q.x + px(8), q.y + lh / 2 + px(5)}, C.warn);
    ui::text(g, {q.x + px(26), q.y + (lh - lineOf(Face::Mono)) / 2}, i == S.liveView.cursor() ? C.dim : C.off, std::format("{:0{}X}", va, digits), Face::Mono);
  };
  S.liveView.draw("canli", {z.x, z.y - h}, s);
}

void nextBand(float w, float h) {
  const ImVec2 p = ImGui::GetCursorScreenPos();
  ImGui::Dummy({w, h});
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled(p, {p.x + w, p.y + h}, C.panel);
  d->AddRectFilled(p, {p.x + w, p.y + 1}, C.border);
  if (!S.now) return;
  float y = p.y + px(6);
  for (auto& l : S.now->next) {
    if (y + px(18) > p.y + h) break;
    const bool jump_ = l.starts_with("Atla");
    textClip(d, {p.x + px(14), y}, w - px(28), jump_ ? (l == "Atlayacak" ? C.good : C.dim) : C.text, l, Face::Mono, 14);
    y += px(20);
  }
}

// ---------------------------------------------------------------- çalışmıyorken

void pathField(const char* id, const char* hint, std::string& s, float w, bool folder) {
  if (g_far.on) return void(input(id, hint, s, w, Face::Text));  // oradaki klasörler buradan seçilemez
  input(id, hint, s, w - px(42), Face::Text);
  ImGui::SameLine(0, px(6));
  ImGui::PushID(id);
  if (iconButton("sec", Ico::Folder, folder ? "Klasör seç" : "Program seç", true, false, 32))
    later([&s, folder] {
      const std::wstring p = folder ? plat::pickFolder(L"Çalışma klasörü") : plat::pickFile(L"DLL'i yükleyecek program", {{L"Programlar", L"*.exe"}});
      if (!p.empty()) s = toUtf8(p);
    });
  ImGui::PopID();
}

// Program nerede çalışsın: burada ya da nester-uzak.exe'nin açık olduğu bilgisayarda
void placeFields(float w) {
  int at = g_far.on;
  if (segmented("yer", at, {"Bu bilgisayar", "Uzak bilgisayar"})) g_far.on = at != 0, S.form.error.clear();
  gap(8);
  if (!g_far.on) return;
  dimText("Öteki bilgisayarda nester-uzak.exe'yi aç: adresi ve şifreyi o gösterir. Gereken her şeyi Neşter kendisi gönderir.", true);
  gap(6);
  const float half = (w - px(10)) / 2;
  const ImVec2 p = ImGui::GetCursorScreenPos();
  dimText("Adresi");
  ImGui::SetCursorScreenPos({p.x + half + px(10), p.y});
  dimText("Şifresi");
  const bool typed = input("##uzakadres", "192.168.1.20", cfg.remote, half, Face::Mono) | (ImGui::SameLine(0, px(10)), input("##uzaksifre", "K7F3M-92QDX", g_far.key, half, Face::Mono));
  if (typed) g_far.about.clear(), g_far.error.clear();
  gap(4);
  dimText("Dosyanın oradaki yolu (boşsa buradaki, yanındaki DLL'leriyle gönderilir)");
  input("##oradaki", "C:\\Oyun\\oyun.exe", S.form.there, w, Face::Text);
  gap(6);
  const bool can = !cfg.remote.empty() && !g_far.key.empty() && !g_far.trying && !S.starting;
  if (button("Bağlantıyı dene", Look::Outline, Ico::Link, 0, can)) {
    g_far.trying = true, g_far.about.clear(), g_far.error.clear();
    saveSettings();
    debugWork.post("uzak", [r = wantedPlace()] {
      std::string about, err;
      const bool ok = Debugger::tryRemote(r, about, err);
      later([ok, about, err] { g_far.trying = false, g_far.about = ok ? about : "", g_far.error = ok ? "" : err; });
    });
  }
  ImGui::SameLine(0, px(8));
  if (button("nester-uzak.exe", Look::Plain, Ico::Folder)) plat::showInFolder(moduleDir() + L"\\nester-uzak.exe");
  tip("Öteki bilgisayara kopyalanacak tek dosya bu; klasörünü açar");
  if (g_far.trying) {
    ImGui::SameLine(0, px(12));
    const ImVec2 q = ImGui::GetCursorScreenPos();
    spinner(ImGui::GetWindowDrawList(), {q.x + px(8), q.y + px(16)}, px(7), C.dim), ImGui::Dummy({px(20), px(32)}), plat::every(30);
  }
  if (!g_far.about.empty() || !g_far.error.empty()) {
    gap(4);
    ImGui::PushStyleColor(ImGuiCol_Text, g_far.error.empty() ? C.good : C.bad);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted((g_far.error.empty() ? "Bağlanıldı: " + g_far.about : g_far.error).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
  }
  gap(8);
}

void startCard() {
  const ImVec2 z = ImGui::GetContentRegionAvail(), p = ImGui::GetCursorScreenPos();
  const float w = std::min(px(700), z.x - px(40));
  ImGui::SetCursorScreenPos({p.x + (z.x - w) / 2, p.y + std::max(px(16), z.y * 0.10f)});
  StartForm& form = S.form;
  const Image& I = doc->img();
  const std::string why = whyNotRun();
  const bool ready = why.empty();
  beginCard("baslat", {w, 0}, 22, ImGuiChildFlags_AutoResizeY);
  const float in = ImGui::GetContentRegionAvail().x;
  title("Programı çalıştır");
  dimText("Neşter dosyayı x64dbg'nin motoruyla çalıştırır, gördüğü gerçek değerleri C koduna ve bulgulara kendisi yazar.", true);
  gap(10);
  syncPlace(dbg(), false);
  placeFields(in);
  if (I.dll) {
    dimText("Çağrılacak işlev ve değerleri (boşsa DLL yalnız yüklenir)");
    input("##islev", "Islev 5 metin:merhaba", form.call, in, Face::Mono);
    gap(4);
    dimText("DLL'i yükleyecek program (boşsa Neşter'in küçük yükleyicisi)");
    pathField("##ev", "C:\\...\\oyun.exe", form.host, in, false);
  }
  if (!I.dll || !form.host.empty()) {
    dimText("Argümanlar");
    input("##arg", "yok", form.args, in, Face::Mono);
  }
  gap(4);
  dimText("Çalışma klasörü");
  pathField("##klasor", "dosyanın kendi klasörü", form.dir, in, true);
  gap(8);
  toggle("Değerleri kendiliğinden topla", form.collect, "Çağrıların argümanları ve sonuçları, çözülen metinler, yürüyen kod");
  gap(2);
  toggle("Programın çıktısını yakala", form.capture, "Konsol programlarının yazdıkları burada görünür");
  gap(12);
  if (button("Otomatik çalıştır", Look::Primary, Ico::Play, 0, ready && !S.starting)) askBegin(true);
  tip("Programı sonuna kadar çalıştırır, bitince ne yaptığını özetler");
  ImGui::SameLine(0, px(8));
  if (button("Adım adım başlat", Look::Outline, Ico::StepInto, 0, ready && !S.starting)) askBegin(false);
  tip("Giriş noktasında durur; sonrasını sen yürütürsün");
  ImGui::SameLine(0, px(8));
  if (button("Çalışana bağlan...", Look::Plain, Ico::Link, 0, ready && !S.starting)) askAttach();
  if (S.starting) ImGui::SameLine(0, px(12)), spinner(ImGui::GetWindowDrawList(), {ImGui::GetCursorScreenPos().x + px(8), ImGui::GetCursorScreenPos().y + px(16)}, px(7), C.dim), ImGui::Dummy({px(20), px(32)}), plat::every(30);
  if (!ready || !form.error.empty()) {
    gap(8);
    ImGui::PushStyleColor(ImGuiCol_Text, C.bad);
    ImGui::PushTextWrapPos(0);
    ImGui::TextUnformatted((ready ? form.error : why).c_str());
    ImGui::PopTextWrapPos();
    ImGui::PopStyleColor();
  }
  endCard();
  const ImVec2 q = ImGui::GetCursorScreenPos();
  ImGui::SetCursorScreenPos({p.x + (z.x - w) / 2, q.y + px(10)});
  if (doc->s->run->runs()) {
    if (button("Son çalışmanın sonuçları", Look::Plain, Ico::Eye)) go(Page::Run);
    ImGui::SameLine(0, px(10)), ImGui::AlignTextToFramePadding(), dimText(doc->s->run->titles().back().c_str());
  }
  if (const size_t k = recordSize()) {
    ImGui::SetCursorScreenPos({p.x + (z.x - w) / 2, ImGui::GetCursorScreenPos().y + px(4)});
    if (button("Son kayıtta gez", Look::Plain, Ico::Clock)) recordShow(true), S.tab = TRecord;
    ImGui::SameLine(0, px(10)), ImGui::AlignTextToFramePadding(), dimText(std::format("{} komut", k).c_str());
  }
  const size_t n = doc->s->overrides()->stops.size();
  if (n) ImGui::SetCursorScreenPos({p.x + (z.x - w) / 2 + px(8), ImGui::GetCursorScreenPos().y + px(4)}), dimText(std::format("{} durma noktası var; program orada durur.", n).c_str());
  ImGui::Dummy({1, 1});
}

// Program kapandı ama kaydı duruyor: kod, seçili adımın yazmaçları ve adımlar
void recordPage() {
  S.tab = TRecord;
  const ImVec2 p = ImGui::GetCursorScreenPos(), z = ImGui::GetContentRegionAvail();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  const float top = px(46), sw = px(7), body = z.y - top;
  const float bw = std::min(px(cfg.dbgW), z.x * 0.5f), bh = std::min(px(cfg.dbgH), body * 0.6f), lw = z.x - bw - sw, ch = body - bh - sw;
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled({p.x, p.y + top - 1}, {p.x + z.x, p.y + top}, C.border);
  textClip(d, {p.x + px(14), p.y + (top - lineOf(Face::Bold, 15.5f)) / 2}, z.x - px(300), C.text, "Program bitti, kaydı duruyor", Face::Bold, 15.5f);
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(6), px(4)});
  const float cw = ui::width("Kaydı kapat", Face::Text, 15.5f) + px(48);
  ImGui::SetCursorScreenPos({p.x + z.x - cw - px(10), p.y + px(7)});
  if (button("Kaydı kapat", Look::Outline, Ico::Close, cw)) recordShow(false);
  ImGui::SetCursorScreenPos({p.x + z.x - cw - px(20) - ui::width("Assembly", Face::Text, 15) - ui::width("C kodu", Face::Text, 15) - px(48), p.y + px(8)});
  int view = cfg.dbgC;
  if (segmented("gorunum", view, {"Assembly", "C kodu"})) cfg.dbgC = view != 0, jump++;
  const float y = p.y + top;
  ImGui::SetCursorScreenPos({p.x, y});
  ImGui::BeginChild("kod", {lw, ch}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  drawDebugCode(ImGui::GetContentRegionAvail(), cfg.dbgC, true);
  ImGui::EndChild();
  ImGui::SetCursorScreenPos({p.x + lw + sw, y});
  if (recordStep()) recordRegisters({bw, ch});
  ImGui::SetCursorScreenPos({p.x, y + ch});
  splitterH("alt", cfg.dbgH, 120, 700, z.x);
  ImGui::SetCursorScreenPos({p.x, y + ch + sw});
  ImGui::BeginChild("adimlar", {z.x, bh}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  recordTab(ImGui::GetContentRegionAvail());
  ImGui::EndChild();
  ImGui::SetCursorScreenPos({p.x + lw, y});
  ImGui::BeginChild("ayrac", {sw, ch}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  splitter("yan", cfg.dbgW, 260, 800, -1);  // adımlar bütün eni kaplar: yalnız üst bölümü ayırır
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
}

const bool g_reg = [] {
  onDocChange([](bool same) {
    if (same) return;
    S = {}, M = {}, g_sent = {};  // yeni dosyanın hata ayıklayıcısına yer daha verilmedi
  });
  return true;
}();

}  // namespace

void pumpDebug() {
  if (doc && (S.starting || !S.ended || debugAlive())) pump(), pumpWindows();
}

bool debugMemory(u64 va) {
  const u64 live = debugAlive() ? dbg().data().toLive(va) : 0;
  if (!live) return false;
  M.go(live);
  if (here.page != Page::Debug) go(Page::Debug);
  return true;
}
bool debugTab(const std::string& name) {
  for (int i = 0; i < TCount; i++)
    if (name == kTabs[i]) return S.tab = i, true;
  return false;
}
void leaveDebug(bool wait) {
  debugWork.clear();
  if (!debugAlive()) return;
  auto end = [d = doc] { d->s->debugger().stop(false), d->s->saveRun(); };
  wait ? end() : debugWork.post("", end);
}

void debugFollow() {
  if (here.page == Page::Debug || here.page == Page::Asm || here.page == Page::Code) moved();
  else S.follow = false;
}
void debugForAssistant(const Doc& d, bool follow) {
  d.s->prepareRun = [plugins = pluginsToLoad(d.img().x64), events = cfg.stopEvents](RunOptions& o) { o.plugins = plugins, o.events = events, o.person = true; };
  d.s->debugger().onChange([] { plat::wake(); });
  syncPlace(d.s->debugger(), true);
  S.form.error.clear(), S.automatic = false, S.now = S.before = nullptr, S.live = nullptr, S.showLive = false, S.missed = false, S.logRows.clear();
  if (follow) debugFollow();
  else S.follow = false;
}
void debugForCall(const Doc& d) {
  debugForAssistant(d, false);
  d.s->prepareRun = [base = d.s->prepareRun, args = toWide(S.form.args), dir = toWide(S.form.dir)](RunOptions& o) { base(o), o.args = args, o.dir = dir; };
}
void debugEnd() { doStop(); }
std::string runPlace() {
  if (!doc) return {};
  syncPlace(dbg(), false);
  return g_far.on ? cfg.remote : "";
}
std::string whyNotRun() {
  const Image& I = doc->img();
  std::string why;
  if (Debugger::available(I.x64, &why) && !I.driver && !doc->path.empty() && I.kind == Image::Pe) return {};
  if (!why.empty()) return why;
  return I.kind != Image::Pe ? "Bu bir " + I.kindName() + ": tek başına çalıştırılamaz." : I.driver ? "Sürücüler (.sys) böyle çalıştırılamaz." : "Bu dosya diskte değil: önce dışa aktarıp öyle aç.";
}

void drawDebug() {
  if (std::exchange(S.missed, false) && S.now) showStop();
  if (S.seen != jump) {  // başka bir yere gidildiyse dosyanın kodu gösterilir
    S.seen = jump;
    if (here.va != S.lastVa) S.showLive = false;
    S.lastVa = here.va;
  }
  if (!debugAlive() && !S.starting) return recordOpen() ? recordPage() : startCard();
  const std::string doing = dbg().doing();  // öteki bilgisayara dosya gönderiliyor
  if ((S.starting && !debugAlive()) || !doing.empty()) {
    const ImVec2 z = ImGui::GetContentRegionAvail(), p = ImGui::GetCursorScreenPos();
    const std::string what = doing.empty() ? "Program başlatılıyor" : doing;
    spinner(ImGui::GetWindowDrawList(), {p.x + z.x / 2, p.y + z.y / 2 - px(16)}, px(13), C.dim);
    ui::text(ImGui::GetWindowDrawList(), {p.x + z.x / 2 - ui::width(what) / 2, p.y + z.y / 2 + px(8)}, C.dim, what);
    if (!doing.empty()) {
      const float w = ui::width("Vazgeç") + px(40);
      ImGui::SetCursorScreenPos({p.x + (z.x - w) / 2, p.y + z.y / 2 + px(44)});
      if (button("Vazgeç", Look::Outline, Ico::None, w)) dbg().cancelStart();
    }
    return plat::every(30);
  }
  const ImVec2 p = ImGui::GetCursorScreenPos(), z = ImGui::GetContentRegionAvail();
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {0, 0});
  topBar(z.x);
  const float top = px(46), sw = px(7), body = z.y - top;
  const float bw = std::min(px(cfg.dbgW), z.x * 0.5f), bh = std::min(px(cfg.dbgH), body * 0.6f);
  const float nh = px(12) + px(20) * (float)std::clamp<size_t>(S.now ? S.now->next.size() : 1, 1, 4);
  const float lw = z.x - bw - sw, ch = body - bh - sw;
  const float y = p.y + top;
  ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(6), px(4)});
  ImGui::SetCursorScreenPos({p.x, y});
  ImGui::BeginChild("kod", {lw, ch - nh}, 0, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
  codeArea(ImGui::GetContentRegionAvail());
  ImGui::EndChild();
  ImGui::SetCursorScreenPos({p.x, y + ch - nh});
  nextBand(lw, nh);
  ImGui::SetCursorScreenPos({p.x + lw + sw, y});
  registers({bw, ch});
  ImGui::SetCursorScreenPos({p.x, y + ch});
  splitterH("alt", cfg.dbgH, 120, 700, z.x);
  ImGui::SetCursorScreenPos({p.x, y + ch + sw});
  M.focused = false;
  tabs({lw, bh});
  ImGui::SetCursorScreenPos({p.x + lw + sw, y + ch + sw});
  stackPane({bw, bh});
  ImGui::SetCursorScreenPos({p.x + lw, y});
  splitter("yan", cfg.dbgW, 260, 800, -1);
  ImGui::PopStyleVar(2);
}

}  // namespace app
