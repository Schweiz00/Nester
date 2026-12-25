#include "nester/debugger.h"
#include "nester/diff.h"
#include "nester/session.h"
#include "nester/toolchain.h"

#include <windows.h>

#include <shlobj.h>

#include <chrono>
#include <future>
#include <regex>

namespace nester {
using namespace x86;

const char* findingLevelName(Finding::Level l) {
  static const char* const n[] = {"bilgi", "not", "uyarı", "dikkat"};
  return n[(size_t)l];
}
const char* searchKindName(SearchHit::Kind k) {
  static const char* const n[] = {"fonksiyon", "metin", "içe aktarma", "dışa aktarma", "sınıf", "yorum", "sayı", "bayt", "C kodu", "komut"};
  return n[(size_t)k];
}

// ---------------------------------------------------------------- açılış

std::unique_ptr<Session> Session::open(const std::wstring& path, std::string& err, const Program::Progress& progress, const std::atomic<bool>* cancel, const Image::RawCode* as, bool* unknown) {
  if (progress) progress(0, "Dosya okunuyor");
  std::shared_ptr<const Image> img = image(path, err, as, unknown);
  // Paketli dosya önce emülatörde açılır; analiz açılmış hâli üzerinde yapılır. Açılamazsa dosyanın kendisi incelenir.
  std::shared_ptr<const Unpacked> un;
  if (img && packed(*img)) {
    auto u = std::make_shared<Unpacked>(unpack(*img, progress, cancel));
    if (cancel && *cancel) return err = "Analiz durduruldu", nullptr;
    if (u->img) img = u->img;
    un = std::move(u);
  }
  auto s = img ? open(std::move(img), err, progress, cancel) : nullptr;
  if (s) s->unpacked = std::move(un);
  if (s && as && s->img->kind == Image::Raw) s->dirty_ = true;  // seçim notlara yazılsın, bir daha sorulmasın
  return s;
}

namespace {
std::wstring notesOf(const Image& I) { return userFolder() + L"\\notlar\\" + toWide(I.sha256.substr(0, 32)) + L".txt"; }
// Ham kodun nasıl okunduğu notlarda durur: "h 1000 64"
std::string rawLine(const Image& I) { return I.kind == Image::Raw ? std::format("h {:X} {}\n", I.raw.at, I.raw.x64 ? 64 : 32) : ""; }
std::optional<Image::RawCode> rawFrom(std::string_view notes) {
  const size_t k = notes.find("\nh ");
  unsigned long long at = 0;
  int bits = 0;
  if (k == notes.npos || sscanf(std::string(notes.substr(k + 3, 40)).c_str(), "%llx %d", &at, &bits) != 2) return {};
  return Image::RawCode{bits == 64, at};
}
// Notlardaki yama satırları: "p RVA ESKİBAYTLAR YENİBAYTLAR"
Patches savedPatches(const Image& I) {
  Patches r;
  std::vector<u8> d;
  std::string err;
  if (I.live || !readFile(notesOf(I), d, err)) return r;
  auto bytes = [](std::string_view h) {
    std::vector<u8> b;
    for (size_t i = 0; i + 1 < h.size(); i += 2) b.push_back((u8)strtoul(std::string(h.substr(i, 2)).c_str(), nullptr, 16));
    return b;
  };
  const std::string_view s((const char*)d.data(), d.size());
  for (size_t i = s.find('\n'); i != s.npos && ++i < s.size();) {
    const size_t j = s.find('\n', i);
    const std::string_view ln = s.substr(i, j == s.npos ? s.npos : j - i);
    i = j;
    if (!ln.starts_with("p ")) continue;
    const size_t a = ln.find(' ', 2), b = a == ln.npos ? a : ln.find(' ', a + 1);
    if (b == ln.npos) continue;
    const u64 rva = strtoull(std::string(ln.substr(2, a - 2)).c_str(), nullptr, 16);
    const auto was = bytes(ln.substr(a + 1, b - a - 1)), now = bytes(ln.substr(b + 1));
    Patches t = r;
    if (was.size() == now.size() && addPatch(I, t, I.base + rva, now, err) && !t.empty()) r = std::move(t);
  }
  return r;
}
// Bilinen dosya biçimleri: ilk baytlarına göre
std::string formatOf(std::span<const u8> d) {
  auto is = [&](std::string_view s, size_t at = 0) { return d.size() >= at + s.size() && !memcmp(d.data() + at, s.data(), s.size()); };
  if (is("MZ")) return "EXE / DLL";
  if (is("PK\x03\x04")) return "ZIP arşivi";
  if (is("7z\xBC\xAF\x27\x1C")) return "7-Zip arşivi";
  if (is("Rar!\x1A\x07")) return "RAR arşivi";
  if (is("MSCF")) return "CAB arşivi";
  if (is("\xEF\xBE\xAD\xDENullsoftInst", 4)) return "NSIS kurulum paketi";
  if (is("zlb\x1A") || is("Inno Setup Setup Data")) return "Inno Setup kurulum paketi";
  if (is("\x1F\x8B")) return "gzip verisi";
  if (is("\x89PNG")) return "PNG resmi";
  if (is("\xFF\xD8\xFF")) return "JPEG resmi";
  if (is("%PDF")) return "PDF belgesi";
  if (is("\x7F" "ELF")) return "ELF (Linux) programı";
  if (is("SQLite format 3")) return "SQLite veritabanı";
  if (is("\xD0\xCF\x11\xE0")) return "OLE belgesi / MSI";
  if (is("dex\n")) return "Android DEX";
  return {};
}
std::string patchLines(const Patches& v) {
  std::string s;
  auto hex = [&](const std::vector<u8>& b) {
    for (u8 x : b) s += std::format("{:02X}", x);
  };
  for (auto& p : v) s += std::format("p {:X} ", p.rva), hex(p.before), s += ' ', hex(p.after), s += '\n';
  return s;
}
}  // namespace

std::shared_ptr<const Image> Session::image(const std::wstring& path, std::string& err, const Image::RawCode* as, bool* unknown) {
  if (std::shared_ptr<Image> img = Image::load(path, err, as)) return img;
  std::vector<u8> f, notes;
  std::string e;
  if (as || !readFile(path, f, e) || f.empty() || Image::sniff(f) != Image::Raw) return nullptr;
  if (const std::string t = formatOf(f); !t.empty()) return err = "Bu bir Windows programı değil: " + t, nullptr;
  Image::RawCode code;
  std::shared_ptr<Image> img = Image::load(path, e, &code);  // özeti not dosyasının adıdır
  if (!img) return err = e, nullptr;
  std::optional<Image::RawCode> was;
  if (readFile(notesOf(*img), notes, e)) was = rawFrom({(const char*)notes.data(), notes.size()});
  const Image::RawGuess g = Image::guessRaw(f);
  if (unknown) *unknown = !was && g.sure < 50;
  if (!was && g.sure < 50) return err = "Bu bir Windows programı değil, ham makine koduna da benzemiyor. Yine de açmak için kaç bit olduğunu söyle: 64 ya da 32", nullptr;
  code = was ? *was : g.code, err.clear();
  return Image::load(path, err, &code);
}

std::wstring Session::rawArgs(const std::wstring& text, std::optional<Image::RawCode>& as) {
  std::wstring t = text;
  auto trim = [&] {
    while (!t.empty() && t.back() == L' ') t.pop_back();
    while (!t.empty() && t[0] == L' ') t.erase(0, 1);
    if (t.size() > 1 && t[0] == L'"' && t.back() == L'"') t = t.substr(1, t.size() - 2);
  };
  auto exists = [&] { return GetFileAttributesW(t.c_str()) != INVALID_FILE_ATTRIBUTES; };
  trim();
  if (exists()) return t;
  std::wstring rest = t, last[2];
  for (int n = 0; n < 2; n++) {
    const size_t k = t.rfind(L' ');
    if (k == t.npos) break;
    last[n] = t.substr(k + 1), t.resize(k);
    trim();
    if (last[n] != L"64" && last[n] != L"32") continue;
    as = Image::RawCode{last[n] == L"64"};
    if (n) as->at = wcstoull(last[0].c_str(), nullptr, 16);
    return t;
  }
  return rest;
}

std::unique_ptr<Session> Session::open(std::shared_ptr<const Image> img, std::string& err, const Program::Progress& progress, const std::atomic<bool>* cancel) {
  Patches saved = savedPatches(*img);
  if (std::string e; !saved.empty() && !patchedImage(*img, saved, e)) saved.clear();
  Fixes fixes;
  if (std::vector<u8> d; !img->live && readFile(notesOf(*img), d, err)) fixes = fixesFrom({(const char*)d.data(), d.size()});
  err.clear();
  return open(std::move(img), saved, fixes, err, progress, cancel);
}

std::unique_ptr<Session> Session::open(std::shared_ptr<const Image> original, const Patches& patches, const Fixes& fixes, std::string& err, const Program::Progress& progress, const std::atomic<bool>* cancel) {
  const auto t0 = std::chrono::steady_clock::now();
  std::shared_ptr<const Image> img = original;
  if (!patches.empty() && !(img = patchedImage(*original, patches, err))) return err = "Bu yama dosyanın başlığını bozuyor: " + err, nullptr;
  auto s = std::make_unique<Session>();
  s->img = img, s->original = std::move(original), s->patches_ = s->applied_ = patches, s->fixes_ = s->appliedFixes_ = fixes;
  s->run = std::make_shared<RunData>(img->base, img->mem.size(), img->x64);
  auto part = [&](float a, float b) -> Program::Progress {
    if (!progress) return {};
    return [=](float f, const std::string& t) { progress(a + (b - a) * f, t); };
  };
  auto stop = [&] {
    if (!cancel || !*cancel) return false;
    err = "Analiz durduruldu";
    return true;
  };
  // Tanıma kuralları analizle aynı anda çalışır; sonucu bulgular derlenirken alınır
  auto rules = std::async(std::launch::async, [img, cancel] { return img->kind == Image::Pe && !img->live ? runRules(*img, cancel) : RuleRun{}; });
  s->program = Program::analyze(img, part(0.02f, 0.35f), cancel, fixes);
  if (stop() || !s->program) return nullptr;
  s->compiler = s->program->build->compiler.empty() ? img->compilerGuess() : s->program->build->compiler;
  s->run->counted(s->program->build->lang != BuildInfo::Other);
  if (!img->live) s->run->load(s->runPath());
  s->program->loadNotes(s->notesPath());  // kullanıcının adları, tipleri ve imzaları analizi de yönlendirir
  s->recall();
  if (progress) progress(0.36f, "C++ sınıfları çıkarılıyor");
  s->classes = ClassMap::build(*s->program);
  if (progress) progress(0.38f, "Fonksiyon imzaları çıkarılıyor");
  s->sigs = Signatures::build(*s->program, s->classes.get());
  if (const auto o = s->program->overrides(); !o->empty()) {
    auto n = std::make_shared<Overrides>(*o);
    n->resolve(img->x64, s->knownClasses());
    s->program->setOverrides(n);
    auto user = s->userSignatures();
    for (auto& [va, g] : user) s->sigs->teach(va, g);
    s->sigs->setUser(std::move(user));
  }
  if (stop()) return nullptr;
  if (progress) progress(0.45f, "Parametre tipleri öğreniliyor");
  s->sigs->refine(s->classes.get());
  if (stop()) return nullptr;
  s->map = FunctionMap::build(*s->program, *s->sigs, s->classes.get(), part(0.6f, 0.88f), cancel);
  if (stop() || !s->map) return nullptr;
  s->secrets = Secrets::build(*s->program, *s->sigs, *s->map, part(0.88f, 0.94f), cancel);
  if (stop()) return nullptr;
  if (!s->secrets) s->secrets = std::make_unique<Secrets>();
  for (auto& [at, t] : s->secrets->notes()) s->program->setNote(at, t);
  s->resourceUses = findResourceUses(*s->program, *s->map);
  for (auto& u : s->resourceUses)
    if (!u.text.empty() && s->program->note(u.at).empty()) s->program->setNote(u.at, (u.type == "DIALOG" ? "pencere: \"" : "\"") + cEscape(u.text.substr(0, 160)) + "\"");
  if (progress) progress(0.94f, "Şifreleme ve inceleme karşıtı izler aranıyor");
  s->crypto = findCrypto(*s->program, cancel);
  s->tricks = findTricks(*s->program, *s->map, s->secrets.get());
  if (stop()) return nullptr;
  if (progress) progress(0.97f, "Bulgular derleniyor");
  if (!img->path.empty() && img->kind == Image::Pe) s->signature = checkSignature(img->path);
  if (s->recalled) s->findings.push_back({Finding::Info, "Analiz", std::format("Daha önce adlandırdığın {} fonksiyon tanındı", s->recalled), "Kodu birebir aynı olan fonksiyonlara, başka dosyada verdiğin adlar yazıldı.", {}});
  s->rules = rules.get();
  s->findFile(), s->findPacker(), s->findStrings(), s->findAbilities(), s->findHidden(), s->findDetections();
  std::stable_sort(s->findings.begin(), s->findings.end(), [](const Finding& a, const Finding& b) { return a.level > b.level; });
  static const int weight[] = {0, 3, 9, 22};
  int sum = 0;
  for (auto& f : s->findings) sum += weight[f.level];
  if (s->signature.valid) sum /= 3;
  s->attention = std::min(100, sum);
  s->seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  if (progress) progress(1, "Bitti");
  return s;
}

Engine* Session::second() const {
  std::call_once(secondOnce_, [this] { second_ = openEngine(*program, *sigs, classes.get(), secondError_); });
  return second_.get();
}
void Session::setSecond(bool on) {
  if (useSecond_.exchange(on) != on) dropCode();
}
Decompiled Session::make(u32 f, bool other) const {
  const Function& fn = program->funcs[f];
  Decompiled d;
  if (!other) {
    d = decompile(*program, *sigs, classes.get(), fn);
    if (d.ok || fn.virt || fn.blocks.empty()) return d;
  }
  Engine* e = second();
  if (!e) return other ? (d.error = secondError_, std::move(d)) : std::move(d);
  Decompiled x = e->decompile(fn);
  if (!x.ok) return other ? std::move(x) : std::move(d);
  if (!other) {
    CodeLine l;
    l.text = "// Neşter bu fonksiyonda takıldı (" + d.error + "); kod Ghidra motorundan";
    l.tokens.push_back({0, (u32)l.text.size(), Tok::Comment});
    x.lines.insert(x.lines.begin(), std::move(l));
  }
  return x;
}
Session::Session() = default;
Session::~Session() = default;

Debugger& Session::debugger() {
  if (!debugger_) debugger_ = std::make_shared<Debugger>(run);
  return *debugger_;
}
bool Session::debugging() const { return debugger_ && debugger_->alive(); }
std::wstring Session::runPath() const { return userFolder() + L"\\calisma\\" + toWide(img->sha256.substr(0, 32)) + L".txt"; }

std::shared_ptr<const Decompiled> Session::noted(u32 f, const std::shared_ptr<const Decompiled>& d) const {
  if (!d->ok || run->empty()) return d;
  const Function& fn = program->funcs[f];
  const u64 stamp = run->stamp(fn, *d);
  {
    std::shared_lock lk(lock_);
    if (auto it = noted_.find(f); it != noted_.end() && it->second.from == d && it->second.stamp == stamp) return it->second.to;
  }
  auto r = run->annotate(*this, fn, *d);
  std::unique_lock lk(lock_);
  if (noted_.size() > kMaxCode) noted_.clear();
  noted_[f] = {d, r, stamp};
  return r;
}
std::shared_ptr<const Decompiled> Session::code(u32 f) const { return noted(f, plain(f)); }

std::shared_ptr<const Decompiled> Session::plain(u32 f) const {
  {
    std::shared_lock lk(lock_);
    if (auto it = code_.find(f); it != code_.end()) return it->second;
  }
  const u64 v = codeVersion_;
  auto d = std::make_shared<Decompiled>(make(f, useSecond_));
  std::unique_lock lk(lock_);
  if (v != codeVersion_) return d;  // çevrilirken bir ad değişti: saklanmaz
  auto [it, fresh] = code_.try_emplace(f, std::move(d));
  const auto r = it->second;
  if (fresh) {
    codeOrder_.push_back(f);
    while (codeOrder_.size() > kMaxCode) code_.erase(codeOrder_.front()), codeOrder_.pop_front();
  }
  return r;
}
std::shared_ptr<const Decompiled> Session::codeOnce(u32 f) const {
  std::shared_ptr<const Decompiled> d;
  if (!useSecond_) {
    std::shared_lock lk(lock_);
    if (auto it = code_.find(f); it != code_.end()) d = it->second;
  }
  if (!d) d = std::make_shared<Decompiled>(make(f, false));
  return d->ok && !run->empty() ? run->annotate(*this, program->funcs[f], *d) : d;
}
void Session::dropCode() const {
  std::unique_lock lk(lock_);
  code_.clear(), codeOrder_.clear(), noted_.clear();
  codeVersion_++;
}

// ---------------------------------------------------------------- dosya bulguları

namespace {
std::string human(u64 n) {
  if (n < 1024) return std::format("{} bayt", n);
  if (n < 1024 * 1024) return std::format("{:.1f} KB", (double)n / 1024);
  return std::format("{:.1f} MB", (double)n / 1048576);
}
}  // namespace

void Session::findFile() {
  const Image& I = *img;
  auto add = [&](Finding::Level l, const char* g, std::string t, std::string d = {}, std::vector<u64> at = {}) { findings.push_back({l, g, std::move(t), std::move(d), std::move(at)}); };
  if (I.kind != Image::Pe) {
    size_t out = 0;
    for (auto& m : I.imports) out += m.dll == "dışarıda";
    if (I.kind == Image::Raw) add(Finding::Info, "Dosya", std::format("Ham kod: {} bit, {:X} adresinden başlıyor", I.x64 ? 64 : 32, I.raw.at), "Başlığı olmadığı için kaç bit olduğu ve adresi dosyada yazmaz.");
    else add(Finding::Info, "Dosya", I.kind == Image::Library ? std::format("{} nesne dosyasından oluşan kitaplık", I.members.size()) : "Henüz bağlanmamış nesne dosyası", "Adresler gerçek değil, Neşter'in yerleştirmesine göre." + (out ? std::format(" {} ad başka bir dosyadan bekleniyor; API listesinde “dışarıda” diye geçer.", out) : ""));
    for (auto& w : I.warnings) add(Finding::Notice, "Dosya", "Dosyada olağandışı bir şey var", w);
    return;
  }
  // İmza
  if (signature.valid) add(Finding::Info, "Dosya", "Sayısal imzası geçerli", signature.signer.empty() ? "" : "İmzalayan: " + signature.signer);
  else if (signature.present) add(Finding::Warning, "Dosya", "Sayısal imzası geçersiz", signature.detail + (signature.signer.empty() ? "" : ", imzalayan: " + signature.signer));
  else if (!I.path.empty()) add(Finding::Info, "Dosya", "Sayısal imzası yok");
  for (auto& w : I.warnings) add(Finding::Notice, "Dosya", "Başlıkta olağandışı bir şey var", w);
  // Güvenlik önlemleri
  const u16 c = I.dllChars;
  std::vector<std::string> on, off;
  auto flag = [&](bool v, const char* n) { (v ? on : off).push_back(n); };
  flag((c & 0x40) && !I.relocs.empty(), "ASLR (adres rastgeleleme)");
  if (I.x64) flag((c & 0x20) && (c & 0x40), "64 bit yüksek entropili ASLR");
  flag((c & 0x100) || I.x64, "DEP (veride kod çalıştırmama)");
  flag((c & 0x4000) != 0, "CFG (akış koruması)");
  flag(I.securityCookie != 0, "Yığın çerezi (/GS)");
  auto join = [](const std::vector<std::string>& v) {
    std::string s;
    for (auto& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
  };
  add(Finding::Info, "Koruma", std::format("{} / {} güvenlik önlemi açık", on.size(), on.size() + off.size()), (on.empty() ? "" : "Açık: " + join(on)) + (on.empty() || off.empty() ? "" : ". ") + (off.empty() ? "" : "Kapalı: " + join(off)));
  // Programdan önce çalışan kod
  if (!I.tlsCallbacks.empty()) add(Finding::Notice, "Dosya", std::format("main'den önce çalışan {} TLS geri çağrısı var", I.tlsCallbacks.size()), "Programın asıl girişinden önce yürütülür; bazı zararlı yazılımlar kodunu buraya koyar.", I.tlsCallbacks);
  // Dosyanın sonuna eklenmiş veri
  if (I.overlaySize && I.overlayOffset + I.overlaySize <= I.file.size()) {
    const std::span<const u8> d(I.file.data() + I.overlayOffset, I.overlaySize);
    const std::string f = formatOf(d);
    const double e = entropyOf(d);
    if (I.overlaySize > 64) add(f == "EXE / DLL" ? Finding::Warning : Finding::Notice, "Dosya", "Dosyanın sonuna " + human(I.overlaySize) + " veri eklenmiş", std::format("Yeri: {:#x}, entropi {:.2f}{}", I.overlayOffset, e, f.empty() ? "" : ", biçimi: " + f));
  }
  // Kaynaklar
  for (auto& r : I.resources) {
    const u8* p = I.at(I.base + r.rva, r.size);
    if (!p || r.size < 64) continue;
    const std::string f = formatOf({p, r.size});
    if (f == "EXE / DLL") add(Finding::Warning, "Dosya", "Kaynakların içinde başka bir program var", std::format("{} / {}, {}", r.type, r.name, human(r.size)), {I.base + r.rva});
    else if (f.empty() && r.entropy > 7.6 && r.size > 4096) add(Finding::Notice, "Dosya", "Kaynaklarda sıkıştırılmış ya da şifreli veri olabilir", std::format("{} / {}, {}, entropi {:.2f}", r.type, r.name, human(r.size), r.entropy), {I.base + r.rva});
    else if (!f.empty() && f != "PNG resmi" && f != "JPEG resmi") add(Finding::Notice, "Dosya", "Kaynaklarda gömülü dosya: " + f, std::format("{} / {}, {}", r.type, r.name, human(r.size)), {I.base + r.rva});
  }
  if (I.managed) add(Finding::Notice, "Dosya", "Bu bir .NET programı", "Asıl kodu .NET ara dilinde (IL); bu sürüm yalnızca makine kodunu çözer.");
}

void Session::findPacker() {
  const Image& I = *img;
  packers = identifyPackers(I);
  // Kuralların tanıdıkları, kendi tanımamızın üstüne eklenir
  auto plain = [](const std::string& s) {
    std::string r;
    for (const char c : s) if (isalnum((u8)c)) r += (char)tolower((u8)c);
    return r;
  };
  // Kimi kural yalnız girişteki birkaç bayta bakar: koruyucu dendiyse dosyada başka bir belirti de aranır
  const Section* start = I.sectionAt(I.entry());
  const bool odd = I.managed || I.imports.size() < 12 || (start && start != &I.sections.front()) ||
                   std::any_of(I.sections.begin(), I.sections.end(), [](const Section& s) { return s.exec() && (s.write() || s.entropy > 7 || !s.rawSize); });
  for (auto& h : rules.hits) {
    static const std::pair<const char*, PackerId::Kind> kinds[] = {{"packer", PackerId::Packer}, {"cruncher", PackerId::Packer}, {"cryptor", PackerId::Packer}, {"protector", PackerId::Protector},
                                                                   {"obfuscator", PackerId::Obfuscator}, {"installer", PackerId::Installer}, {"sfx", PackerId::Installer}, {"joiner", PackerId::Installer}};
    const std::string n = plain(h.name);
    const auto known = std::find_if(packers.begin(), packers.end(), [&](const PackerId& p) {
      const std::string m = plain(p.name);
      return !n.empty() && (m.find(n) != m.npos || (!m.empty() && n.find(m) != n.npos));
    });
    if (!odd && known == packers.end() && (h.type == "protector" || h.type == "cryptor")) h.guess = true;
    if (h.type == "protection") {
      findings.push_back({Finding::Notice, "Paketleme", "Koruma izi: " + h.text(), "Detect It Easy kuralı tanıdı" + std::string(h.guess ? "; kesin değil." : ".")});
      continue;
    }
    const auto k = std::find_if(std::begin(kinds), std::end(kinds), [&](auto& q) { return h.type == q.first; });
    if (k == std::end(kinds) || n.empty()) continue;
    if (h.guess) {
      findings.push_back({Finding::Notice, "Paketleme", ruleTypeName(h.type) + " olabilir: " + h.text(), "Detect It Easy kuralının tahmini; kesin değil."});
      continue;
    }
    if (known != packers.end()) {
      known->why.push_back("Detect It Easy kuralı da tanıdı: " + h.text());
      continue;
    }
    // .NET koruyucuları makine kodunu değil, ara dili karıştırır
    packers.push_back({I.managed && k->second == PackerId::Protector ? PackerId::Obfuscator : k->second, h.text(), 90, {"Detect It Easy kuralı: " + ruleTypeName(h.type)}, {}});
  }
  auto join = [](const std::vector<std::string>& v) {
    std::string d;
    for (auto& w : v) d += (d.empty() ? "" : "; ") + w;
    return d;
  };
  for (auto& k : packers) {
    const std::string why = "Nereden anlaşıldı: " + join(k.why) + std::format(" (güven %{})", k.confidence);
    if (k.kind == PackerId::Installer) {
      findings.push_back({Finding::Notice, "Paketleme", "Kurulum paketi ya da sarılmış program: " + k.name, "Asıl dosyalar bunun içinde sıkıştırılmış durur; aşağıdaki kod yalnızca onları açan kısımdır. " + why, k.at});
      continue;
    }
    if (packer.empty()) packer = k.name;
    if (k.kind == PackerId::Protector) {
      isProtected = true;
      findings.push_back({Finding::Danger, "Paketleme", k.name + " ile korunmuş", "Kodun bir bölümü bu koruyucunun özel biçiminde; aşağıdaki sonuçlar eksik kalır. " + why, k.at});
    } else if (k.kind == PackerId::Obfuscator) {
      findings.push_back({Finding::Warning, "Paketleme", k.name + " ile karıştırılmış" + (I.managed ? " (.NET)" : ""), why, k.at});
    } else {
      findings.push_back({Finding::Warning, "Paketleme", k.name + " ile paketlenmiş", "Asıl kod dosyada sıkıştırılmış duruyor; aşağıdaki sonuçlar yalnızca açıcı kısmı gösterir. " + why, k.at});
    }
  }
  // Adı bilinmeyenler için genel işaretler
  int signs = 0;
  std::vector<std::string> why;
  for (auto& s : I.sections) {
    if (s.exec() && s.write()) signs++, why.push_back(s.name + " bölümü hem yazılabilir hem çalıştırılabilir"), findings.push_back({Finding::Notice, "Paketleme", "Hem yazılabilir hem çalıştırılabilir bölüm: " + s.name, "Kendi kodunu değiştiren programlarda görülür.", {I.base + s.rva}});
    if (s.exec() && s.entropy > 7.2 && s.rawSize > 4096) signs += 2, why.push_back(std::format("{} bölümünün entropisi {:.2f}", s.name, s.entropy)), findings.push_back({Finding::Warning, "Paketleme", std::format("Kod bölümü şifreli ya da sıkıştırılmış görünüyor: {}", s.name), std::format("Entropi {:.2f}; olağan kod 6 dolayındadır.", s.entropy), {I.base + s.rva}});
    if (s.exec() && !s.rawSize && s.vsize > 4096) signs++, why.push_back(s.name + " bölümü dosyada boş, bellekte doluyor");
  }
  size_t real = 0;
  for (auto& m : I.imports) real += !m.delay;
  if (!I.managed && real < 12 && I.file.size() > 30000) signs++, why.push_back(std::format("yalnızca {} API içe aktarıyor", real));
  if (const Section* s = I.sectionAt(I.entry()); s && !I.sections.empty() && s == &I.sections.back() && I.sections.size() > 2) signs++, why.push_back("giriş noktası son bölümde");
  if (packer.empty() && signs >= 3) {
    packer = "bilinmeyen bir paketleyici";
    std::string d;
    for (auto& w : why) d += (d.empty() ? "" : "; ") + w;
    findings.push_back({Finding::Warning, "Paketleme", "Paketlenmiş görünüyor", d, {I.entry()}});
  }
}

// ---------------------------------------------------------------- metinlerdeki izler

namespace {
bool word(char c) { return std::isalnum((u8)c) || c == '_'; }
std::string lower(std::string s) {
  for (char& c : s)
    if (c >= 'A' && c <= 'Z') c = (char)(c + 32);
  return s;
}

void indicatorsOf(const std::string& s, std::vector<std::pair<const char*, std::string>>& out) {
  const std::string l = lower(s);
  auto until = [&](size_t a, std::string_view stop) {
    size_t e = a;
    while (e < s.size() && (u8)s[e] > 0x20 && stop.find(s[e]) == stop.npos) e++;
    return e;
  };
  bool url = false;
  for (const char* k : {"http://", "https://", "ftp://", "ws://", "wss://", "tcp://"})
    for (size_t a = l.find(k); a != l.npos; a = l.find(k, a + 1)) {
      const size_t e = until(a, "\"'<>`{}|");
      if (e - a > strlen(k) + 3) {
        const std::string u = s.substr(a, e - a);
        // Sertifika ve XML ad alanı adresleri iz sayılmaz
        const std::string q = lower(u);
        if (q.find("schemas.") != q.npos || q.find("www.w3.org") != q.npos || q.find("/crl") != q.npos || q.find("ocsp.") != q.npos || q.find("digicert") != q.npos) continue;
        out.push_back({"URL", u}), url = true;
      }
    }
  // IPv4
  for (size_t i = 0; i < s.size(); i++) {
    if (!std::isdigit((u8)s[i]) || (i && (word(s[i - 1]) || s[i - 1] == '.'))) continue;
    int part = 0, v[4]{};
    size_t k = i;
    for (; part < 4; part++) {
      int n = 0, d = 0;
      while (k < s.size() && std::isdigit((u8)s[k]) && d < 4) n = n * 10 + (s[k++] - '0'), d++;
      if (!d || d > 3 || n > 255) break;
      v[part] = n;
      if (part < 3) {
        if (k >= s.size() || s[k] != '.') { part = -1; break; }
        k++;
      }
    }
    if (part != 4 || (k < s.size() && (word(s[k]) || s[k] == '.'))) continue;
    const size_t back = l.rfind("version", i);
    const bool version = (back != l.npos && i - back < 12) || (!v[2] && !v[3]) || (v[0] < 10 && !v[1]);
    if (!v[0] || version || (v[0] == 127 && s.size() < 10) || v[0] == 255) { i = k; continue; }
    out.push_back({"IP adresi", s.substr(i, k - i)});
    i = k;
  }
  // E-posta
  for (size_t a = s.find('@'); a != s.npos; a = s.find('@', a + 1)) {
    size_t b = a, e = a + 1;
    while (b && (std::isalnum((u8)s[b - 1]) || std::string_view("._%+-").find(s[b - 1]) != std::string_view::npos)) b--;
    while (e < s.size() && (std::isalnum((u8)s[e]) || s[e] == '.' || s[e] == '-')) e++;
    const std::string dom = s.substr(a + 1, e - a - 1);
    const size_t dot = dom.rfind('.');
    if (a - b >= 2 && dot != dom.npos && dot && dom.size() - dot >= 3 && dom.size() - dot <= 7 && std::all_of(dom.begin() + (ptrdiff_t)dot + 1, dom.end(), [](char c) { return std::isalpha((u8)c); })) out.push_back({"E-posta", s.substr(b, e - b)});
  }
  // Kayıt defteri
  for (const char* k : {"software\\", "system\\currentcontrolset", "hkey_", "hkcu\\", "hklm\\"})
    if (const size_t a = l.find(k); a != l.npos && (!a || l[a - 1] == '\\' || !word(l[a - 1]))) {
      out.push_back({"Kayıt defteri", s.substr(a, 260)});
      break;
    }
  // Dosya yolları ve programlar
  if (!url) {
    bool path = false;
    for (size_t i = 0; i + 3 < s.size() && !path; i++)
      if (std::isalpha((u8)s[i]) && s[i + 1] == ':' && s[i + 2] == '\\' && (!i || !word(s[i - 1]))) out.push_back({"Dosya yolu", s.substr(i, until(i, "\"<>|") - i)}), path = true;
    if (!path && (s.find('%') != s.npos) && (l.find("%appdata%") != l.npos || l.find("%temp%") != l.npos || l.find("%programdata%") != l.npos || l.find("%userprofile%") != l.npos || l.find("%systemroot%") != l.npos || l.find("%windir%") != l.npos)) out.push_back({"Dosya yolu", s}), path = true;
    if (!path)
      for (const char* k : {".exe", ".bat", ".ps1", ".vbs", ".sys", ".scr"})
        if (const size_t a = l.find(k); a != l.npos && a && a + 4 <= l.size() && (a + 4 == l.size() || !word(l[a + 4])) && s.size() < 260) {
          size_t b = a;
          while (b && (word(s[b - 1]) || s[b - 1] == '-' || s[b - 1] == '\\' || s[b - 1] == '.')) b--;
          if (a - b >= 2) { out.push_back({"Program adı", s.size() < 120 ? s : s.substr(b, a + 4 - b)}); break; }
        }
  }
}
}  // namespace

void Session::findStrings() {
  std::map<std::pair<std::string, std::string>, size_t> seen;
  auto take = [&](const std::string& text, u64 va, const std::vector<u32>& fs) {
    std::vector<std::pair<const char*, std::string>> v;
    indicatorsOf(text, v);
    for (auto& [k, t] : v) {
      auto [it, isNew] = seen.try_emplace({k, t}, indicators.size());
      if (isNew) indicators.push_back({k, t, va, {}});
      for (u32 f : fs)
        if (auto& w = indicators[it->second].funcs; std::find(w.begin(), w.end(), f) == w.end()) w.push_back(f);
    }
  };
  std::unordered_map<u32, std::vector<u32>> users;
  for (size_t i = 0; i < map->info.size(); i++)
    for (u32 k : map->info[i].strings) users[k].push_back((u32)i);
  for (size_t k = 0; k < program->strings.size(); k++) {
    auto it = users.find((u32)k);
    take(program->strings[k].text, program->strings[k].va, it == users.end() ? std::vector<u32>() : it->second);
  }
  for (size_t i = 0; i < map->info.size(); i++)
    for (auto& [at, t] : map->info[i].builtStrings) take(t, at, {(u32)i});
  for (auto& h : secrets->strings) {
    const int f = program->functionContaining(h.func ? h.func : h.at);
    take(h.text, h.at, f < 0 ? std::vector<u32>() : std::vector<u32>{(u32)f});
  }
  static const char* const order[] = {"URL", "IP adresi", "E-posta", "Kayıt defteri", "Dosya yolu", "Program adı"};
  auto rank = [&](const Indicator& i) { return std::pair(std::find_if(std::begin(order), std::end(order), [&](const char* o) { return i.kind == o; }) - order, i.funcs.empty()); };
  std::stable_sort(indicators.begin(), indicators.end(), [&](const Indicator& a, const Indicator& b) { return rank(a) < rank(b); });
  // Açılışta kendini başlatma
  for (auto& i : indicators)
    if (i.kind == "Kayıt defteri" && lower(i.text).find("currentversion\\run") != std::string::npos) {
      std::vector<u64> at;
      for (u32 f : i.funcs) at.push_back(program->funcs[f].va);
      if (at.empty()) at.push_back(i.va);
      findings.push_back({Finding::Warning, "Yetenek", "Windows açılışında kendini başlatabilir", i.text, at});
      break;
    }
}

// ---------------------------------------------------------------- yetenekler

void Session::findAbilities() {
  std::map<const ApiTag*, Capability> m;
  std::map<const ApiTag*, std::map<u32, u32>> use;
  for (size_t i = 0; i < map->info.size(); i++) {
    const FuncKind k = map->info[i].kind;
    if (k == FuncKind::Library || k == FuncKind::Startup || program->funcs[i].library) continue;
    for (auto& c : map->info[i].calls) {
      if (c.name.empty()) continue;
      const ApiTag* t = apiTag(c.name);
      if (!t) continue;
      Capability& q = m[t];
      q.tag = t, use[t][(u32)i]++;
      if (std::find(q.apis.begin(), q.apis.end(), c.name) == q.apis.end()) q.apis.push_back(c.name);
    }
  }
  // Go ve Rust programları Windows API'sini dilin kitaplığı üzerinden çağırır: konu, çağrılan paketten anlaşılır
  if (program->build->lang != BuildInfo::Other) {
    struct Package { const char* prefix; const char* api; };  // api: aynı konudaki bir Windows API'si
    static const Package packs[] = {
        {"os/exec.", "CreateProcessW"}, {"os.StartProcess", "CreateProcessW"}, {"net.Dial", "connect"}, {"net.(*Dialer)", "connect"}, {"net.Listen", "listen"}, {"net.(*ListenConfig)", "listen"}, {"net.Lookup", "getaddrinfo"},
        {"net.(*Resolver)", "getaddrinfo"}, {"net/", "connect"}, {"crypto/tls.", "connect"}, {"golang.org/x/net/", "connect"}, {"golang.org/x/crypto/ssh", "connect"}, {"google.golang.org/grpc", "connect"},
        {"golang.org/x/sys/windows/registry.", "RegOpenKeyExW"}, {"golang.org/x/sys/windows/svc", "OpenServiceW"}, {"crypto/", "CryptEncrypt"}, {"golang.org/x/crypto/", "CryptEncrypt"},
        {"os.Open", "CreateFileW"}, {"os.Create", "CreateFileW"}, {"os.ReadFile", "CreateFileW"}, {"os.WriteFile", "CreateFileW"}, {"os.Remove", "DeleteFileW"}, {"os.Rename", "MoveFileW"}, {"os.Mkdir", "CreateDirectoryW"},
        {"os.ReadDir", "FindFirstFileW"}, {"path/filepath.Walk", "FindFirstFileW"}, {"io/ioutil.", "CreateFileW"}, {"os/user.", "GetUserNameW"}, {"os.Hostname", "GetComputerNameW"},
        {"std::process::Command", "CreateProcessW"}, {"std::net::", "connect"}, {"tokio::net::", "connect"}, {"reqwest::", "connect"}, {"hyper::", "connect"}, {"std::fs::", "CreateFileW"}, {"winreg::", "RegOpenKeyExW"}};
    for (size_t i = 0; i < program->funcs.size(); i++) {
      if (program->funcs[i].library) continue;
      for (u64 c : program->funcs[i].callees) {
        const int k = program->functionIndex(c);
        if (k < 0 || !program->funcs[(size_t)k].library) continue;
        const std::string n = program->symbol(c);
        const ApiTag* t = nullptr;
        for (std::string_view pre : {"golang.org/x/sys/windows.", "syscall."})  // sarmalayıcının adı API'nin adıdır
          if (n.starts_with(pre)) t = apiTag(n.substr(pre.size()));
        for (auto& q : packs)
          if (!t && n.starts_with(q.prefix)) t = apiTag(q.api);
        if (!t) continue;
        Capability& q = m[t];
        q.tag = t, use[t][(u32)i]++;
        if (std::find(q.apis.begin(), q.apis.end(), n) == q.apis.end()) q.apis.push_back(n);
      }
    }
    // Rust'ta adlar silinmiştir; hangi paketlerin derlendiği ise bellidir
    static const Package crates[] = {
        {"reqwest", "connect"}, {"hyper", "connect"}, {"ureq", "connect"}, {"rustls", "connect"}, {"native-tls", "connect"}, {"tungstenite", "connect"}, {"tokio-tungstenite", "connect"}, {"quinn", "connect"}, {"ssh2", "connect"},
        {"russh", "connect"}, {"hickory-resolver", "getaddrinfo"}, {"trust-dns-resolver", "getaddrinfo"}, {"lettre", "connect"}, {"ring", "CryptEncrypt"}, {"aes", "CryptEncrypt"}, {"aes-gcm", "CryptEncrypt"},
        {"chacha20poly1305", "CryptEncrypt"}, {"rsa", "CryptEncrypt"}, {"winreg", "RegOpenKeyExW"}, {"windows-registry", "RegOpenKeyExW"}, {"windows-service", "OpenServiceW"}, {"arboard", "OpenClipboard"},
        {"clipboard-win", "OpenClipboard"}, {"scrap", "BitBlt"}, {"screenshots", "BitBlt"}, {"xcap", "BitBlt"}, {"rdev", "SetWindowsHookExW"}, {"device_query", "GetAsyncKeyState"}, {"enigo", "SendInput"}, {"dll-syringe", "CreateRemoteThread"}};
    if (program->build->lang == BuildInfo::Rust)
      for (auto& p : program->build->packages)
        for (auto& q : crates)
          if (p.substr(0, p.find(' ')) == q.prefix)
            if (const ApiTag* t = apiTag(q.api)) m[t].tag = t, m[t].apis.push_back(p);
  }
  for (auto& [t, q] : m) {
    for (auto& [f, n] : use[t]) q.funcs.push_back({f, n});
    std::sort(q.funcs.begin(), q.funcs.end(), [](auto& a, auto& b) { return a.second > b.second; });
    std::sort(q.apis.begin(), q.apis.end());
    capabilities.push_back(std::move(q));
  }
  struct Say { const char* id; Finding::Level level; const char* title; };
  static const Say say[] = {{"enjeksiyon", Finding::Danger, "Başka süreçlerin belleğine müdahale ediyor"}, {"hataayik", Finding::Warning, "Hata ayıklayıcı denetimi yapan API'leri çağırıyor"}, {"girdi", Finding::Warning, "Klavye ya da fareyi izliyor"},
                            {"ekran", Finding::Warning, "Ekran görüntüsü alıyor"}, {"pano", Finding::Notice, "Panoyu okuyor ya da değiştiriyor"}, {"servis", Finding::Notice, "Windows servislerini yönetiyor"}, {"ag", Finding::Notice, "Ağ bağlantısı kuruyor"},
                            {"calistir", Finding::Notice, "Başka programlar çalıştırıyor"}, {"kripto", Finding::Notice, "Şifreleme ya da özet işlevleri kullanıyor"}, {"yetki", Finding::Notice, "Yetki ve güvenlik ayarlarına dokunuyor"}, {"kayit", Finding::Info, "Kayıt defterini kullanıyor"},
                            {"dosya", Finding::Info, "Dosya okuyup yazıyor"}};
  // Aynı konudaki sıradan API'ler (klavye düzenini okumak, hata ayıklama iletisi yazmak) uyarı sayılmaz
  auto any = [](const Capability& q, std::initializer_list<const char*> names) {
    return std::any_of(q.apis.begin(), q.apis.end(), [&](const std::string& a) { return std::any_of(names.begin(), names.end(), [&](const char* n) { return a.starts_with(n); }); });
  };
  for (auto& q : capabilities)
    for (auto& s0 : say)
      if (!strcmp(s0.id, q.tag->id)) {
        Say s = s0;
        if (!strcmp(s.id, "girdi") && !any(q, {"SetWindowsHook", "GetAsyncKeyState", "GetKeyboardState", "RegisterRawInputDevices", "GetRawInput", "BlockInput", "SendInput", "keybd_event", "mouse_event", "rdev", "device_query", "enigo"})) continue;
        if (!strcmp(s.id, "girdi") && !any(q, {"SetWindowsHook", "GetAsyncKeyState", "GetKeyboardState", "RegisterRawInputDevices", "GetRawInput", "rdev", "device_query"})) s.level = Finding::Notice, s.title = "Klavye ya da fare girdisi üretiyor";
        if (!strcmp(s.id, "hataayik") && !any(q, {"DebugActiveProcess", "CheckRemoteDebuggerPresent", "NtQueryInformationProcess", "ZwQueryInformationProcess", "NtSetInformationThread", "ZwSetInformationThread", "WaitForDebugEvent", "SetThreadContext", "NtRemoveProcessDebug"})) s.level = Finding::Info;
        std::string d;
        for (size_t i = 0; i < q.apis.size() && i < 8; i++) d += (i ? ", " : "") + q.apis[i];
        if (q.apis.size() > 8) d += std::format(" ve {} API daha", q.apis.size() - 8);
        std::vector<u64> at;
        for (size_t i = 0; i < q.funcs.size() && i < 12; i++) at.push_back(program->funcs[q.funcs[i].first].va);
        findings.push_back({s.level, "Yetenek", s.title, d, at});
      }
  std::sort(capabilities.begin(), capabilities.end(), [](const Capability& a, const Capability& b) { return a.funcs.size() > b.funcs.size(); });
}

// ---------------------------------------------------------------- gizlenenler ve numaralar

void Session::findHidden() {
  auto add = [&](Finding::Level l, std::string t, std::string d, std::vector<u64> at) { findings.push_back({l, "Gizleme", std::move(t), std::move(d), std::move(at)}); };
  std::vector<u64> at;
  std::string sample;
  size_t n = 0;
  for (auto& h : secrets->strings) {
    if (h.weak || h.kind == HiddenString::Built) continue;
    n++;
    if (at.size() < 12) at.push_back(h.at);
    if (n <= 5) sample += (n > 1 ? ", " : "") + ("“" + h.text.substr(0, 60) + "”");
  }
  if (n) add(Finding::Warning, std::format("{} şifreli metin çözüldü", n), sample + (n > 5 ? " ..." : ""), at);
  at.clear(), sample.clear(), n = 0;
  for (auto& h : secrets->strings) {
    if (h.weak || h.kind != HiddenString::Built) continue;
    n++;
    if (at.size() < 12) at.push_back(h.at);
    if (n <= 5) sample += (n > 1 ? ", " : "") + ("“" + h.text.substr(0, 60) + "”");
  }
  if (n) add(Finding::Notice, std::format("{} metin çalışırken parça parça kuruluyor", n), sample, at);
  if (!secrets->hashes.empty()) {
    at.clear(), sample.clear();
    for (size_t i = 0; i < secrets->hashes.size(); i++) {
      if (at.size() < 12) at.push_back(secrets->hashes[i].at);
      if (i < 6) sample += (i ? ", " : "") + secrets->hashes[i].name;
    }
    add(Finding::Danger, std::format("{} API adı yerine özeti yazılmış", secrets->hashes.size()), "Hangi API'leri kullandığını saklıyor: " + sample, at);
  }
  for (auto& f : secrets->files) add(Finding::Danger, "İçinde gömülü başka bir program var", std::format("Dosyada {:#x} konumunda, {}{}", f.offset, human(f.data.size()), f.key.empty() ? "" : ", anahtar: " + f.key), f.va ? std::vector<u64>{f.va} : std::vector<u64>());
}

void Session::findDetections() {
  // Aynı numaranın bütün yerleri tek bulgu
  std::map<std::string, size_t> seen;
  for (auto& t : tricks) {
    auto [it, fresh] = seen.try_emplace(t.title, findings.size());
    if (fresh) findings.push_back({t.weak ? Finding::Notice : Finding::Warning, t.kind == Trick::Hiding ? "Gizleme" : "Analiz karşıtı", t.title, t.detail, {}});
    Finding& f = findings[it->second];
    if (f.detail != t.detail && f.detail.size() < 300 && f.detail.find(t.detail) == f.detail.npos) f.detail += "; " + t.detail;
    if (f.at.size() < 24) f.at.push_back(t.at);
  }
  std::map<std::string, std::pair<std::string, std::vector<u64>>> alg;
  for (auto& c : crypto) {
    if (c.weak) continue;
    auto& [d, at] = alg[c.name];
    if (d.find(c.what) == d.npos) d += (d.empty() ? "" : ", ") + c.what;
    if (c.funcs.empty()) at.push_back(c.va);
    for (u32 f : c.funcs)
      if (at.size() < 12) at.push_back(program->funcs[f].va);
  }
  if (!alg.empty()) {
    Finding f{Finding::Info, "Şifreleme", "Tanınan algoritmalar: ", "", {}};
    size_t n = 0;
    for (auto& [name, v] : alg) {
      f.title += (n ? ", " : "") + name;
      f.detail += (n++ ? "; " : "") + name + ": " + v.first;
      f.at.insert(f.at.end(), v.second.begin(), v.second.end());
    }
    findings.push_back(std::move(f));
  }
}

// ---------------------------------------------------------------- arama

// * her şey, ? tek harf
static bool glob(std::string_view p, std::string_view s) {
  size_t i = 0, j = 0, star = p.npos, mark = 0;
  while (j < s.size()) {
    if (i < p.size() && (p[i] == '?' || p[i] == s[j]) && p[i] != '*') i++, j++;
    else if (i < p.size() && p[i] == '*') star = i++, mark = j;
    else if (star != p.npos) i = star + 1, j = ++mark;
    else return false;
  }
  while (i < p.size() && p[i] == '*') i++;
  return i == p.size();
}
std::string Session::insnPattern(u64 from, u64 to) const {
  std::string r;
  Insn in;
  size_t n = 0;
  for (u64 a = from; a < to && program->decode(a, in) && n < 40; a = in.next(), n++) {
    const std::string s = format(in);
    std::string t;
    for (size_t i = 0; i < s.size();) {
      const bool start = isdigit((u8)s[i]) && (!i || !(isalnum((u8)s[i - 1]) || s[i - 1] == '_'));
      if (!start) { t += s[i++]; continue; }
      while (i < s.size() && isalnum((u8)s[i])) i++;
      t += '*';
    }
    r += (r.empty() ? "" : "; ") + t;
  }
  return r;
}

std::vector<SearchHit> Session::search(const std::string& raw, const SearchOptions& o, const std::atomic<bool>* cancel) const {
  std::vector<SearchHit> r;
  std::string q = raw;
  while (!q.empty() && q.back() == ' ') q.pop_back();
  while (!q.empty() && q.front() == ' ') q.erase(0, 1);
  if (q.empty()) return r;
  bool rx = o.regex, onlyText = false;
  if (q.size() > 2 && q.front() == '/' && q.back() == '/') rx = true, q = q.substr(1, q.size() - 2);
  if (q.size() > 2 && q.front() == '"' && q.back() == '"') onlyText = true, q = q.substr(1, q.size() - 2);
  const std::string lq = o.matchCase ? q : lower(q);
  std::optional<std::regex> re;
  if (rx) {
    try {
      re.emplace(q, o.matchCase ? std::regex::ECMAScript : std::regex::ECMAScript | std::regex::icase);
    } catch (const std::regex_error&) {
      return r;
    }
  }
  auto match = [&](const std::string& s) {
    if (re) {
      try {
        return std::regex_search(s.size() > 4096 ? s.substr(0, 4096) : s, *re);
      } catch (const std::regex_error&) {
        return false;
      }
    }
    return (o.matchCase ? s : lower(s)).find(lq) != std::string::npos;
  };
  auto full = [&] { return r.size() >= o.max || (cancel && *cancel); };
  auto owner = [&](u64 va) {
    const int k = program->functionContaining(va);
    return k < 0 ? 0 : program->funcs[(size_t)k].va;
  };
  // Adres
  if (!rx && !onlyText) {
    char* e = nullptr;
    const u64 v = strtoull(q.c_str(), &e, 16);
    if (e && !*e && q.size() >= 5 && img->contains(v)) r.push_back({owner(v) ? SearchHit::Function : SearchHit::Number, v, owner(v), program->label(v)});
  }
  // Komut dizisi: "mov *, [rcx+*]; ...; call *"
  if (o.bytes && !rx && !onlyText && (q.find(';') != q.npos || q.find('*') != q.npos)) {
    std::vector<std::string> want;
    bool ok = true;
    for (size_t i = 0; i <= q.size();) {
      const size_t j = std::min(q.find(';', i), q.size());
      std::string p = lower(q.substr(i, j - i));
      while (!p.empty() && p.back() == ' ') p.pop_back();
      while (!p.empty() && p.front() == ' ') p.erase(0, 1);
      for (size_t k; (k = p.find("  ")) != p.npos;) p.erase(k, 1);
      i = j + 1;
      if (p.empty()) continue;
      if (p != "..." && p != "*") {
        size_t n = 0;
        while (n < p.size() && (isalnum((u8)p[n]) || p[n] == '*' || p[n] == '?')) n++;
        ok &= n >= 2 && (n == p.size() || p[n] == ' ');  // komut adıyla başlamalı
      }
      want.push_back(std::move(p));
    }
    if (ok && !want.empty() && want[0] != "...") {
      std::mutex mx;
      parallelFor(program->funcs.size(), [&](size_t i) {
        if (cancel && *cancel) return;
        const Function& f = program->funcs[i];
        std::vector<std::array<std::string, 2>> text;  // çıplak ve adlı yazımı
        std::vector<u64> at, next;
        std::vector<std::pair<u64, u64>> spans;
        for (auto& b : f.blocks) spans.push_back({b.start, b.end});
        std::sort(spans.begin(), spans.end());
        Insn in;
        for (auto& [a0, a1] : spans)
          for (u64 a = a0; a < a1 && program->decode(a, in); a = in.next()) text.push_back({lower(format(in)), lower(format(in, program->formatOptions()))}), at.push_back(a), next.push_back(in.next());
        auto fits = [&](size_t k, const std::string& p) { return p == "*" || glob(p, text[k][0]) || glob(p, text[k][1]); };
        for (size_t s = 0; s < at.size(); s++) {
          if (!fits(s, want[0])) continue;
          size_t k = s + 1, w = 1;
          for (; w < want.size(); w++) {
            if (want[w] == "...") {  // araya en çok 12 komut girebilir
              if (++w >= want.size()) break;
              size_t gap = 0;
              while (k < at.size() && gap <= 12 && !fits(k, want[w])) k++, gap++;
              if (k >= at.size() || gap > 12) break;
            } else if (k >= at.size() || at[k] != next[k - 1] || !fits(k, want[w])) {
              break;
            }
            k++;
          }
          if (w < want.size()) continue;
          std::lock_guard g(mx);
          if (r.size() < o.max) r.push_back({SearchHit::Insn, at[s], f.va, text[s][1] + (want.size() > 1 ? std::format("   ({} komut)", k - s) : "")});
        }
      });
      std::sort(r.begin(), r.end(), [](const SearchHit& a, const SearchHit& b) { return a.va < b.va; });
      if (!r.empty() || q.find(';') != q.npos) return r;
    }
  }
  // Bayt kalıbı: "48 8B ?? 05"
  if (o.bytes && !rx && !onlyText) {
    std::vector<int> pat;
    bool ok = q.size() >= 5;
    for (size_t i = 0; ok && i < q.size();) {
      if (q[i] == ' ') { i++; continue; }
      if (q[i] == '?') { pat.push_back(-1), i += i + 1 < q.size() && q[i + 1] == '?' ? 2 : 1; continue; }
      if (i + 1 < q.size() && std::isxdigit((u8)q[i]) && std::isxdigit((u8)q[i + 1]) && (i + 2 >= q.size() || q[i + 2] == ' ' || q[i + 2] == '?')) pat.push_back((int)strtoul(q.substr(i, 2).c_str(), nullptr, 16)), i += 2;
      else ok = false;
    }
    if (ok && pat.size() >= 2 && pat[0] >= 0) {
      const auto& m = img->mem;
      for (size_t i = 0; i + pat.size() <= m.size() && !full(); i++) {
        const u8* p = (const u8*)std::memchr(&m[i], pat[0], m.size() - pat.size() + 1 - i);
        if (!p) break;
        i = (size_t)(p - m.data());
        size_t k = 1;
        while (k < pat.size() && (pat[k] < 0 || m[i + k] == pat[k])) k++;
        if (k == pat.size()) r.push_back({SearchHit::Bytes, img->base + i, owner(img->base + i), program->label(img->base + i)});
      }
      return r;
    }
  }
  if (o.names && !onlyText) {
    for (auto& f : program->funcs) {
      if (full()) return r;
      const std::string n = program->functionName(f);
      if (match(n)) r.push_back({SearchHit::Function, f.va, f.va, n});
    }
    for (auto& i : img->imports)
      if (!full() && match(i.name)) r.push_back({SearchHit::Import, i.iat, 0, i.dll + "!" + i.name});
    for (auto& e : img->exports)
      if (!full() && match(e.name)) r.push_back({SearchHit::Export, e.va, 0, e.name});
    for (auto& c : classes->classes)
      if (!full() && match(c.name)) r.push_back({SearchHit::Class, c.vtables.empty() ? c.typeInfo : c.vtables[0].va, 0, c.name});
  }
  if (o.strings)
    for (auto& s : program->strings) {
      if (full()) return r;
      if (match(s.text)) {
        u64 fn = 0;
        for (const auto& x : program->xrefsTo(s.va))
          if (const u64 own = owner(x.from)) { fn = own; break; }
        r.push_back({SearchHit::String, s.va, fn, s.text});
      }
    }
  // Sayı: kodda geçen değerler
  if (o.numbers && !rx && !onlyText) {
    char* e = nullptr;
    const bool hex = q.size() > 2 && q[0] == '0' && (q[1] == 'x' || q[1] == 'X');
    const u64 v = strtoull(q.c_str(), &e, hex ? 16 : 10);
    if (e && !*e && (hex || std::isdigit((u8)q[0])) && v > 9) {
      std::mutex mx;
      parallelFor(program->funcs.size(), [&](size_t i) {
        if (cancel && *cancel) return;
        Insn in;
        for (auto& b : program->funcs[i].blocks)
          for (u64 a = b.start; a < b.end && program->decode(a, in); a = in.next())
            for (int k = 0; k < in.nops; k++) {
              const Operand& p = in.op[k];
              const u64 z = maskOf(std::clamp<int>(in.opsz, 1, 8));
              if ((p.isImm() && ((u64)p.imm & z) == v) || (p.isMem() && !p.absMem() && p.disp > 0 && (u64)p.disp == v)) {
                std::lock_guard g(mx);
                if (r.size() < o.max) r.push_back({SearchHit::Number, a, program->funcs[i].va, format(in, program->formatOptions())});
                break;
              }
            }
      });
      std::sort(r.begin(), r.end(), [](const SearchHit& a, const SearchHit& b) { return std::tie(a.kind, a.va) < std::tie(b.kind, b.va); });
    }
  }
  if (o.comments)
    for (auto& f : program->funcs)
      for (auto& b : f.blocks)
        for (u64 a = b.start; a < b.end && !full(); a++)
          if (const std::string c = program->comment(a); !c.empty() && match(c)) r.push_back({SearchHit::Comment, a, f.va, c});
  if (o.code) {
    std::mutex mx;
    parallelFor(program->funcs.size(), [&](size_t i) {
      const Function& f = program->funcs[i];
      if (f.thunk || f.library || (cancel && *cancel)) return;
      const auto d = codeOnce((u32)i);
      for (auto& l : d->lines)
        if (match(l.text)) {
          std::lock_guard g(mx);
          if (r.size() < o.max) r.push_back({SearchHit::Code, l.va ? l.va : f.va, f.va, l.text.substr(std::min(l.text.find_first_not_of(' '), l.text.size()))});
        }
    });
    std::sort(r.begin(), r.end(), [](const SearchHit& a, const SearchHit& b) { return std::tie(a.kind, a.va) < std::tie(b.kind, b.va); });
  }
  return r;
}

// ---------------------------------------------------------------- değişiklikler

void Session::apply(const Edit& e, bool forward) {
  const std::string& v = forward ? e.after : e.before;
  dirty_ = true;
  if (e.kind == Edit::Batch) {
    for (size_t i = 0; i < e.parts.size(); i++) apply(e.parts[forward ? i : e.parts.size() - 1 - i], forward);
    return;
  }
  if (e.kind == Edit::Patch) {
    patches_ = forward ? e.now : e.was;
    if (debugging()) debugger_->setPatches(patches_);  // program çalışıyorsa değişiklik onda da hemen geçerli olur
    return;
  }
  if (e.kind == Edit::Fixing) return void(fixes_ = forward ? e.fixesNow : e.fixesWas);
  if (e.kind == Edit::Type) {
    program->setOverrides(forward ? e.typesNow : e.typesWas);
    if (debugging()) debugger_->setStops(*this);
    if (e.quiet) return void(codeVersion_++);
    sigs->setUser(userSignatures());
    return dropCode();
  }
  if (e.kind == Edit::Name) {
    if (const int f = program->functionIndex(e.va); f >= 0 && v.empty() && !img->live) unnamed_[functionHash(*program, program->funcs[(size_t)f])] = forward ? e.before : e.after;
    program->rename(e.va, v);
  } else {
    program->setComment(e.va, v);
  }
  dropCode();
}
void Session::rename(u64 va, const std::string& name) {
  Edit e{Edit::Name, va, program->isUserNamed(va) ? program->symbol(va) : std::string(), name, {}, {}};
  if (e.before == e.after) return;
  apply(e, true);
  undo_.push_back(std::move(e)), redo_.clear();
}
void Session::comment(u64 va, const std::string& text) {
  Edit e{Edit::Comment, va, program->comment(va), text, {}, {}};
  if (e.before == e.after) return;
  apply(e, true);
  undo_.push_back(std::move(e)), redo_.clear();
}
// ---------------------------------------------------------------- tipler

UserTypes::Opaque Session::knownClasses() const {
  return [c = classes.get()](const std::string& n) { return c && c->byName(n) >= 0; };
}
std::unordered_map<u64, Signature> Session::userSignatures() const {
  std::unordered_map<u64, Signature> r;
  const auto o = program->overrides();
  if (o->protos.empty()) return r;
  const UserTypes none(img->x64);
  const UserTypes& u = o->types ? *o->types : none;
  const TypeScope scope(o->types.get(), program->debug.get());
  std::string e;
  for (auto& [va, text] : o->protos)
    if (ApiProto a; u.parseProto(text, a, e, knownClasses())) {
      a.name.clear();
      r[va] = Signatures::fromProto(a, img->x64, sigs->inferred(va));
    }
  return r;
}
void Session::setMark(u64 va, const std::optional<std::string>& note) {
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (note) o->marks[va] = *note;
  else o->marks.erase(va);
  change(std::move(o), true);
}
void Session::setTag(u64 func, const std::string& tags) {
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (tags.empty()) o->tags.erase(func);
  else o->tags[func] = tags;
  change(std::move(o), true);
}
void Session::setStop(u64 va, const std::optional<Overrides::Stop>& s) {
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (s) o->stops[va] = *s;
  else o->stops.erase(va);
  change(std::move(o), true);
}
// Başka dosyalarda adını verdiğin fonksiyonlar burada da adıyla çıkar
void Session::recall() {
  KnownFunctions k;
  if (img->live || !k.load(KnownFunctions::path()) || !k.size()) return;
  const size_t n = program->funcs.size();
  std::vector<u64> hash(n);
  parallelFor(n, [&](size_t i) {
    const Function& f = program->funcs[i];
    size_t len = 0;
    if (f.thunk || f.blocks.empty()) return;
    if (const u64 h = functionHash(*program, f, &len); len >= KnownFunctions::kLeast) hash[i] = h;
  });
  std::unordered_map<u64, int> count;  // aynı koddan birkaç tane varsa hangisi olduğu bilinemez
  for (u64 h : hash) count[h]++;
  for (size_t i = 0; i < n; i++) {
    const u64 va = program->funcs[i].va;
    const KnownFunctions::Entry* e = hash[i] && count[hash[i]] == 1 && program->symbol(va).empty() ? k.find(hash[i]) : nullptr;
    if (!e) continue;
    program->setAutoName(va, e->name), recalled++;
    program->setNote(va, e->file + " dosyasında bu adı vermiştin" + (e->comment.empty() ? "" : ": " + e->comment));
  }
}
void Session::change(std::shared_ptr<Overrides> o, bool quiet) {
  Edit e;
  e.kind = Edit::Type, e.typesWas = program->overrides(), e.typesNow = std::move(o), e.quiet = quiet;
  apply(e, true);
  undo_.push_back(std::move(e)), redo_.clear();
}
bool Session::addTypes(const std::string& source, std::string& err, std::vector<std::string>* names) {
  auto o = std::make_shared<Overrides>(*program->overrides());
  auto u = o->types ? std::make_shared<UserTypes>(*o->types) : std::make_shared<UserTypes>(img->x64);
  std::vector<std::string> made;
  if (!u->add(source, err, &made)) return false;
  if (made.empty()) return err = "metinde tip tanımı yok", false;
  if (names) *names = std::move(made);
  o->types = std::move(u);
  o->resolve(img->x64, knownClasses());
  return change(std::move(o)), true;
}
bool Session::removeType(const std::string& name, std::string& err) {
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (!o->types) return err = "böyle bir tip yok: " + name, false;
  auto u = std::make_shared<UserTypes>(*o->types);
  if (!u->remove(name, err)) return false;
  o->types = std::move(u);
  o->resolve(img->x64, knownClasses());
  return change(std::move(o)), true;
}
bool Session::setProto(u64 func, const std::string& text, std::string& err) {
  if (program->functionIndex(func) < 0) return err = "bu adreste fonksiyon yok", false;
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (text.empty()) {
    if (!o->protos.erase(func)) return true;
    return change(std::move(o)), true;
  }
  const UserTypes none(img->x64);
  ApiProto a;
  if (!(o->types ? *o->types : none).parseProto(text, a, err, knownClasses())) return false;
  o->protos[func] = text;
  return change(std::move(o)), true;
}
bool Session::setGlobalType(u64 va, const std::string& type, std::string& err) {
  if (!img->contains(va)) return err = "adres dosyada yok", false;
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (type.empty()) {
    if (!o->globals.erase(va)) return true;
    return change(std::move(o)), true;
  }
  const UserTypes none(img->x64);
  Overrides::Typed t;
  if (!(o->types ? *o->types : none).parseType(type, t.t, err, knownClasses())) return false;
  t.text = type, t.ok = true;
  o->globals[va] = std::move(t);
  return change(std::move(o)), true;
}
bool Session::setLocal(u64 func, const std::string& key, const std::string& name, const std::string& type, std::string& err) {
  for (size_t i = 0; i < name.size(); i++)
    if (!(isalnum((u8)name[i]) || name[i] == '_' || (u8)name[i] >= 0x80) || (!i && isdigit((u8)name[i]))) return err = "adda yalnız harf, rakam ve alt çizgi olabilir", false;
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (name.empty() && type.empty()) {
    if (!o->locals.erase({func, key})) return true;
    return change(std::move(o)), true;
  }
  Overrides::Local l;
  l.name = name, l.type.text = type;
  const UserTypes none(img->x64);
  if (!type.empty()) {
    if (!(o->types ? *o->types : none).parseType(type, l.type.t, err, knownClasses())) return false;
    l.type.ok = true;
  }
  o->locals[{func, key}] = std::move(l);
  return change(std::move(o)), true;
}
void Session::setNumber(u64 at, u64 value, const std::string& form) {
  auto o = std::make_shared<Overrides>(*program->overrides());
  if (form.empty()) o->numbers.erase({at, value});
  else o->numbers[{at, value}] = form;
  change(std::move(o));
}
std::string Session::protoText(u32 f) const {
  const auto o = program->overrides();
  if (auto it = o->protos.find(program->funcs[f].va); it != o->protos.end()) return it->second;
  const auto d = code(f);
  for (auto& l : d->lines) {
    if (l.text.empty() || l.text[0] == ' ' || l.text.back() != '{' || l.text.find('(') == l.text.npos) continue;
    std::string s;
    size_t at = 0;
    for (auto& t : l.tokens) {  // yazmaç notları çıkar, ad sade kalır
      if (t.kind == Tok::Comment) s += l.text.substr(at, t.pos - at), at = t.pos + t.len;
      if (t.kind == Tok::Func) {
        std::string n = l.text.substr(t.pos, t.len);
        for (char& c : n)
          if (!isalnum((u8)c) && c != '_' && (u8)c < 0x80) c = '_';
        s += l.text.substr(at, t.pos - at) + n, at = t.pos + t.len;
      }
    }
    s += l.text.substr(at);
    while (!s.empty() && (s.back() == '{' || s.back() == ' ')) s.pop_back();
    for (size_t k; (k = s.find("  ")) != s.npos;) s.erase(k, 1);
    for (size_t k; (k = s.find(" ,")) != s.npos;) s.erase(k, 1);
    for (size_t k; (k = s.find(" )")) != s.npos;) s.erase(k, 1);
    return s;
  }
  return "";
}

void Session::setPatches(Patches list) {
  if (list == patches_) return;
  Edit e{Edit::Patch, 0, {}, {}, patches_, std::move(list)};
  apply(e, true);
  undo_.push_back(std::move(e)), redo_.clear();
}
void Session::rejectPatches() {
  patches_ = applied_, fixes_ = appliedFixes_;
  for (auto* v : {&undo_, &redo_})
    if (!v->empty() && (v->back().kind == Edit::Patch || v->back().kind == Edit::Fixing)) v->pop_back();
}
void Session::setFixes(Fixes list) {
  if (list == fixes_) return;
  Edit e;
  e.kind = Edit::Fixing, e.fixesWas = fixes_, e.fixesNow = std::move(list);
  apply(e, true);
  undo_.push_back(std::move(e)), redo_.clear();
}
bool Session::setFix(u64 va, Fix f, std::string& err) {
  if (!img->contains(va)) return err = "adres dosyanın dışında", false;
  const u32 rva = (u32)(va - img->base);
  Insn in;
  if ((f.place == Fix::Func || f.place == Fix::Inner) && !(img->isCode(va) && program->decode(va, in))) return err = "orada çözülebilen bir komut yok", false;
  if (f.place == Fix::Data && (!f.size || !img->contains(va, f.size))) return err = "verinin boyu gerekli", false;
  Fixes v = fixes_;
  if (f.place == Fix::Func || f.place == Fix::Data)  // yeni bilgi, üstüne geldiği verinin yerini alır
    for (auto it = v.begin(); it != v.end();) {
      const u32 from = it->first, to = from + it->second.size, end = rva + (f.place == Fix::Data ? f.size : 1);
      if (it->second.place != Fix::Data || from >= end || to <= rva || from == rva) { ++it; continue; }
      if (f.place == Fix::Data && to > end) v.emplace(end, Fix{Fix::Data, -1, to - end});
      if (from < rva) it->second.size = rva - from, ++it;
      else it = v.erase(it);
    }
  if (f.place == Fix::Data) v.erase(v.upper_bound(rva), v.lower_bound(rva + f.size));  // içindekiler geçersiz kalır
  if (f.empty()) v.erase(rva);
  else v[rva] = f;
  setFixes(std::move(v));
  return true;
}
std::unique_ptr<Session> Session::renewed(std::string& err) const {
  auto n = open(original, patches_, fixes_, err);
  if (n) n->adopt(*this);
  return n;
}
bool Session::patch(u64 va, std::span<const u8> bytes, std::string& err) {
  Patches v = patches_;
  if (!addPatch(*original, v, va, bytes, err)) return false;
  setPatches(std::move(v));
  return true;
}
void Session::adopt(const Session& old) {
  program->copyNotes(*old.program);
  undo_ = old.undo_, redo_ = old.redo_, patches_ = old.patches_, fixes_ = old.fixes_, dirty_ = old.dirty_;
  run = old.run, debugger_ = old.debugger_, unpacked = old.unpacked;
  sigs->setUser(userSignatures());
  dropCode();
}
bool Session::undo() {
  if (undo_.empty()) return false;
  apply(undo_.back(), false);
  redo_.push_back(std::move(undo_.back())), undo_.pop_back();
  return true;
}
bool Session::redo() {
  if (redo_.empty()) return false;
  apply(redo_.back(), true);
  undo_.push_back(std::move(redo_.back())), redo_.pop_back();
  return true;
}

std::wstring Session::notesPath() const { return notesOf(*img); }
bool Session::saveNotes() {
  const std::wstring p = notesPath();
  if (!img->live) {  // verdiğin adlar başka dosyalarda da tanınsın
    KnownFunctions k;
    k.load(KnownFunctions::path());
    bool ch = k.learn(*program);
    for (auto& [h, n] : unnamed_) ch |= k.forget(h, n);
    if (ch) k.save(KnownFunctions::path());
    unnamed_.clear();
  }
  SHCreateDirectoryExW(nullptr, p.substr(0, p.rfind(L'\\')).c_str(), nullptr);
  if (!program->saveNotes(p, rawLine(*img) + patchLines(patches_) + fixLines(fixes_))) return false;
  dirty_ = false;
  return true;
}

}  // namespace nester
