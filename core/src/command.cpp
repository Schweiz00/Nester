// Oturumun metin komutları: betikler, komut satırı ve yapay zekâ bağlantısı aynı yolu kullanır.
#include <filesystem>

#include "nester/debugger.h"
#include "nester/diff.h"
#include "nester/script.h"
#include "nester/session.h"
#include "nester/trace.h"

namespace nester {
extern const char* const kRunHelp;
extern const char* const kLookHelp;
extern const char* const kToolHelp;
bool samePath(const std::wstring& a, const std::wstring& b);  // debugger.cpp
namespace {

struct Args {
  std::string_view s;
  std::string word() {
    while (!s.empty() && isspace((u8)s[0])) s.remove_prefix(1);
    std::string r;
    if (!s.empty() && s[0] == '"') {
      s.remove_prefix(1);
      while (!s.empty() && s[0] != '"') r += s[0], s.remove_prefix(1);
      if (!s.empty()) s.remove_prefix(1);
      return r;
    }
    while (!s.empty() && !isspace((u8)s[0])) r += s[0], s.remove_prefix(1);
    return r;
  }
  std::wstring path() {  // dosya yolu; tırnak içinde de yazılabilir
    std::string r = rest();
    if (r.size() > 1 && r.front() == '"' && r.back() == '"') r = r.substr(1, r.size() - 2);
    return toWide(r);
  }
  std::string rest() {
    while (!s.empty() && isspace((u8)s[0])) s.remove_prefix(1);
    while (!s.empty() && isspace((u8)s.back())) s.remove_suffix(1);
    return std::string(s);
  }
};

}  // namespace

bool Session::command(const std::string& line, std::string& out) {
  Args a{line};
  const std::string cmd = a.word();
  const Program& P = *program;
  out.clear();
  auto fail = [&](const std::string& s) { return out = s, false; };
  auto say = [&](const std::string& s) { return out = s, true; };
  auto address = [&](u64& va) {
    const std::string w = a.word();
    if (w.empty()) return fail("adres ya da ad gerekli");
    return P.find(w, va) || fail("bulunamadı: " + w);
  };
  auto function = [&](int& f) {
    u64 va = 0;
    if (!address(va)) return false;
    f = P.functionContaining(va);
    return f >= 0 || fail("orada fonksiyon yok");
  };
  auto variable = [&](int f, Decompiled::VarInfo& v) {
    const std::string w = a.word();
    const auto d = code((u32)f);
    for (auto& x : d->vars)
      if (x.name == w || x.key == w) return v = x, true;
    return fail("bu fonksiyonda böyle bir değişken yok: " + w);
  };
  auto local = [&](int f, const std::string& key) {
    const auto o = overrides();
    const auto* l = o->local(P.funcs[(size_t)f].va, key);
    return l ? *l : Overrides::Local{};
  };
  u64 va = 0;
  int f = -1;
  std::string err;
  if (cmd.empty() || cmd[0] == '#') return true;
  if (cmd == "yardim") {
    const std::string all =
        "yardim [SÖZCÜK]             komutlar; SÖZCÜK verilirse yalnız içinde geçenler. yardim betik: döngü, koşul, değişken, işlev\n" +
        std::string(kLookHelp) +
        "ad ADRES YENİAD             ad verir (YENİAD yoksa kaldırır)\n"
        "yorum ADRES METİN           yorum yazar\n"
        "tip C-BİLDİRİMİ             struct / union / enum / typedef ekler ya da değiştirir\n"
        "tip-dosya YOL               bir .h dosyasındaki bütün tipler\n"
        "tip-sil AD                  tipi kaldırır\n"
        "tipler                      tanımlı tipler\n"
        "alanlar AD                  yapının alanları: uzaklık, boy, tip\n"
        "imza FONKSİYON BİLDİRİM     fonksiyonun bildirimini değiştirir\n"
        "genel ADRES TİP             genel değişkenin tipi\n"
        "yerel FONKSİYON DEĞİŞKEN YENİAD\n"
        "yerel-tip FONKSİYON DEĞİŞKEN TİP\n"
        "degiskenler FONKSİYON       adları, tipleri ve anahtarlarıyla\n"
        "sayi ADRES DEĞER BİÇİM      h d u b o c n ya da =AD; BİÇİM yoksa eski hâline döner\n"
        "kod FONKSİYON [BAŞ[-SON]]   C kodu; BAŞ-SON verilirse yalnız o satırlar\n"
        "iz FONKSİYON DEĞİŞKEN [SATIR] [ileri]   değerinin geldiği satırlar; ileri: etkilediği satırlar\n"
        "ara METİN                   ad, metin, sayı, bayt kalıbı, komut dizisi (xor *, *; ret)\n"
        "kalip ADRES ADRES           aradaki komutlardan arama kalıbı\n"
        "isaret ADRES [NOT]          yer imi koyar; isaret-sil ADRES kaldırır; isaretler hepsini yazar\n"
        "etiket FONKSİYON ETİKETLER  fonksiyonu etiketler (boşsa kaldırır); etiketler hepsini yazar\n"
        "kaynaklar                   hangi kod hangi kaynağı kullanıyor\n"
        "aktar DOSYA                 eski sürümde verdiğin adları, yorumları ve tipleri taşır\n"
        "yama ADRES KOMUT            komutu değiştirir: \"mov eax, 1; ret\", baytlar, :nop :ters :atla :atlama :don=1\n"
        "yamalar                     değiştirilen yerler; yama-sil ADRES (ya da hepsi) eski hâline döndürür\n"
        "yama-yaz YOL                yamalı kopyayı kaydeder; özgün dosyaya dokunulmaz\n"
        "fonksiyon ADRES [SON]       analizi düzeltir: burada fonksiyon başlar (SON adresinden önce biter)\n"
        "fonksiyon-degil ADRES       burada fonksiyon başlamaz; kod, oraya gelen fonksiyonundur\n"
        "veri ADRES BOY              kod sanılan yer veridir (BOY bayt; ..ADRES yazılırsa o adrese dek)\n"
        "donmez F | doner F          fonksiyon ya da API çağırana geri dönmez | döner\n"
        "duzeltmeler                 bu düzeltmeler; duzeltme-sil ADRES (ya da hepsi) kaldırır\n"
        "kaydet                      notları dosyaya yazar\n"
        "geri | ileri                son değişikliği geri alır | yineler\n" +
        std::string(kRunHelp) + std::string(kToolHelp);
    const std::string w = a.rest();
    if (w.empty()) return say(all);
    if (w == "betik") return say(scriptHelp());
    for (size_t i = 0, j; i < all.size(); i = j + 1) {
      j = std::min(all.find('\n', i), all.size());
      if (const std::string row = all.substr(i, j - i); row.find(w) != row.npos) out += row + "\n";
    }
    return !out.empty() || fail("yardımda böyle bir şey geçmiyor: " + w);
  }
  if (cmd == "ad") {
    if (!address(va)) return false;
    const std::string n = a.rest();
    // Şablonlu ve işleçli C++ adları dışında boşluk, hiçbir adda C'yi bozan harf olmaz
    if (n.find_first_of("\\\";{}\n") != n.npos || (n.find(' ') != n.npos && n.find('<') == n.npos && n.find("operator") == n.npos)) return fail("ad tek sözcük olmalı: " + n);
    return rename(va, n), true;
  }
  if (cmd == "yorum") {
    if (!address(va)) return false;
    return comment(va, a.rest()), true;
  }
  if (cmd == "tip" || cmd == "tip-dosya") {
    std::vector<std::string> names;
    std::string text = a.rest();
    if (cmd == "tip-dosya") {
      std::vector<u8> d;
      if (!readFile(a.path(), d, err)) return fail(err);
      text.assign((const char*)d.data(), d.size());
      if (text.starts_with("\xEF\xBB\xBF")) text.erase(0, 3);
    }
    if (!addTypes(text, err, &names)) return fail(err);
    for (auto& n : names) {
      const TypeDef* d = overrides()->types->find(n);
      out += std::format("{} {}{}\n", d ? typeKindName(d->kind) : "", n, d && d->size ? std::format(", {} bayt", d->size) : "");
    }
    return true;
  }
  if (cmd == "tip-sil") return removeType(a.rest(), err) || fail(err);
  if (cmd == "tipler") {
    const auto o = overrides();
    return say(o->types ? o->types->source() : "");
  }
  if (cmd == "alanlar") {
    const auto o = overrides();
    const TypeScope scope(o->types.get(), program->debug.get());
    const std::string n = a.rest();
    const ApiStruct* s = findStruct(n);
    if (!s) return fail("böyle bir yapı yok: " + n);
    const int w = img->x64 ? 0 : 1;
    out = std::format("{} {}\n", s->name, s->size[w]);
    for (auto& q : s->f) out += std::format("+0x{:X} {} {} {}\n", q.off[w], q.size[w], q.name, q.type);
    return true;
  }
  if (cmd == "imza") {
    if (!function(f)) return false;
    return setProto(P.funcs[(size_t)f].va, a.rest(), err) || fail(err);
  }
  if (cmd == "genel") {
    if (!address(va)) return false;
    return setGlobalType(va, a.rest(), err) || fail(err);
  }
  if (cmd == "yerel" || cmd == "yerel-tip") {
    Decompiled::VarInfo v;
    if (!function(f) || !variable(f, v)) return false;
    const auto l = local(f, v.key);
    const std::string t = a.rest();
    return (cmd == "yerel" ? setLocal(P.funcs[(size_t)f].va, v.key, t, l.type.text, err) : setLocal(P.funcs[(size_t)f].va, v.key, l.name, t, err)) || fail(err);
  }
  if (cmd == "degiskenler") {
    if (!function(f)) return false;
    for (auto& v : code((u32)f)->vars) out += std::format("{}  {}  [{}]{}\n", v.name, v.type, v.key, v.param >= 0 ? std::format("  parametre {}", v.param + 1) : "");
    return true;
  }
  if (cmd == "sayi") {
    if (!address(va)) return false;
    const std::string v = a.word();
    char* e = nullptr;
    const u64 n = strtoull(v.c_str(), &e, 0);
    if (v.empty() || *e) return fail("sayı anlaşılamadı: " + v);
    return setNumber(va, n, a.rest()), true;
  }
  if (cmd == "kod") {
    if (!function(f)) return false;
    const auto d = code((u32)f);
    if (!d->ok) return fail(d->error);
    if (a.rest().empty()) return say(d->text());
    const std::string w = a.word();
    char* e = nullptr;
    const size_t from = strtoul(w.c_str(), &e, 10), to = *e != '-' ? from : e[1] ? strtoul(e + 1, nullptr, 10) : d->lines.size();
    if (!from || from > d->lines.size()) return fail(std::format("bu fonksiyonun kodu {} satır", d->lines.size()));
    for (size_t i = from; i <= to && i <= d->lines.size(); i++) out += d->lines[i - 1].text + "\n";
    return true;
  }
  if (cmd == "ara") {
    for (auto& h : search(a.rest())) out += std::format("{:X} {}: {}\n", h.va, searchKindName(h.kind), h.text.substr(0, 200));
    return true;
  }
  if (cmd == "iz") {
    Decompiled::VarInfo v;
    if (!function(f) || !variable(f, v)) return false;
    const auto d = code((u32)f);
    size_t row = 0;
    bool forward = false;
    for (std::string w = a.word(); !w.empty(); w = a.word())
      if (w == "ileri") forward = true;
      else row = strtoul(w.c_str(), nullptr, 10);
    if (!row)  // satır verilmediyse: geriye giderken son, ileriye giderken ilk geçtiği yer
      for (size_t i = 0; i < d->lines.size(); i++)
        if (std::any_of(d->lines[i].tokens.begin(), d->lines[i].tokens.end(), [&](const CodeToken& t) { return t.kind == Tok::Var && t.var == v.id; }) && (!forward || !row)) row = i + 1;
    if (!row || row > d->lines.size()) return fail("böyle bir satır yok");
    const std::vector<int> r = traceVariable(*d, v.id, row - 1, forward);
    for (size_t i = 0; i < r.size(); i++)
      if (r[i] >= 0) out += std::format("{:4} {} {}\n", i + 1, r[i] ? std::format("{:<3}", r[i]) : ">  ", d->lines[i].text);
    return true;
  }
  if (cmd == "kalip") {
    u64 to = 0;
    return address(va) && address(to) && say(insnPattern(va, to));
  }
  if (cmd == "isaret" || cmd == "isaret-sil") {
    if (!address(va)) return false;
    return setMark(va, cmd == "isaret" ? std::optional(a.rest()) : std::nullopt), true;
  }
  if (cmd == "isaretler") {
    for (auto& [at, t] : overrides()->marks) out += std::format("{:X} {}  {}\n", at, P.label(at), t);
    return true;
  }
  if (cmd == "etiket") return function(f) && (setTag(P.funcs[(size_t)f].va, a.rest()), true);
  if (cmd == "etiketler") {
    for (auto& [at, t] : overrides()->tags) out += std::format("{:X} {}  {}\n", at, P.label(at), t);
    return true;
  }
  if (cmd == "kaynaklar") {
    for (auto& u : resourceUses) out += std::format("{:X} {}  {} {}/{}{}\n", u.at, functionName(u.func), u.api, u.type, u.name, u.text.empty() ? "" : "  \"" + cEscape(u.text) + "\"");
    return true;
  }
  if (cmd == "aktar") {
    std::optional<Image::RawCode> as;
    const std::wstring from = rawArgs(a.path(), as);
    const auto o = image(from, err, as ? &*as : nullptr);
    if (!o) return fail(err);
    const auto old = Session::open(o, err);
    if (!old) return fail(err);
    const TransferResult t = transfer(*old, compare(P, *old->program));
    return say(std::format("{} fonksiyon adı, {} veri adı, {} yorum, {} imza, {} değişken, {} tip", t.functions, t.data, t.comments, t.protos, t.locals, t.types));
  }
  if (cmd == "yama") {  // liste hemen değişir; yeni analizi oturumu açan yapar (stale)
    if (!address(va)) return false;
    const std::string was = editableText(P, va), what = a.rest();
    if (what.empty()) return fail("yeni komut gerekli: yama " + P.label(va) + " \"mov eax, 1; ret\"");
    const PatchPlan r = planText(P, va, what);
    if (!r.ok()) return fail(r.err.empty() ? "bu yama yapılamıyor" : r.err);
    if (!patch(r.va, r.bytes, err)) return fail(err);
    out = std::format("{:X}  {}  ->", r.va, was);
    for (u8 b : r.bytes) out += std::format(" {:02X}", b);
    out += "\n";
    for (auto& n : r.notes) out += "    " + n + "\n";
    return true;
  }
  if (cmd == "yamalar") {
    auto hex = [](const std::vector<u8>& b) {
      std::string s;
      for (size_t i = 0; i < b.size() && i < 24; i++) s += std::format("{:02X} ", b[i]);
      return s + (b.size() > 24 ? "..." : "");
    };
    for (auto& p : patches()) out += std::format("{:X} {}  {} -> {}\n", img->base + p.rva, P.label(img->base + p.rva), hex(p.before), hex(p.after));
    return out.empty() ? say("yama yok") : true;
  }
  if (cmd == "yama-sil") {
    const std::string w = a.rest();
    if (w.empty() || w == "hepsi") return setPatches({}), true;
    if (!P.find(w, va)) return fail("bulunamadı: " + w);
    const Patch* p = patchAt(patches(), (u32)(va - img->base));
    if (!p) return fail("orada yama yok");
    Patches v = patches();
    revertPatch(*original, v, img->base + p->rva, p->end() - p->rva);
    return setPatches(std::move(v)), true;
  }
  if (cmd == "yama-yaz") {
    const std::wstring to = a.path();
    if (to.empty()) return fail("dosya yolu gerekli");
    if (patches().empty()) return fail("yama yok");
    if (samePath(to, original->path)) return fail("özgün dosyanın üstüne yazılmaz; başka bir ad ver");
    const auto bytes = patchedFile(*original, patches());
    return writeFile(to, {(const char*)bytes.data(), bytes.size()}) ? say(std::format("yazıldı: {} yama, {} bayt", patches().size(), bytes.size())) : fail("yazılamadı");
  }
  if (cmd == "fonksiyon" || cmd == "fonksiyon-degil" || cmd == "veri") {  // yeni analizi oturumu açan yapar (stale)
    if (!address(va)) return false;
    const Fix* old = P.fixAt(va);
    if (const auto it = fixes_.find((u32)(va - img->base)); it != fixes_.end()) old = &it->second;
    Fix x{Fix::Func, old && cmd == "fonksiyon" ? old->returns : (i8)-1, 0};
    const std::string w = a.word();
    u64 to = 0;
    if (cmd == "fonksiyon-degil") {
      x.place = Fix::Inner;
      if (P.functionIndex(va) < 0 && !(old && old->place == Fix::Func)) return fail("orada fonksiyon başlamıyor");
    } else if (cmd == "veri") {
      x.place = Fix::Data;
      if (w.starts_with("..") ? !P.find(w.substr(2), to) : (to = va + strtoull(w.c_str(), nullptr, 0)) <= va) return fail("boy gerekli: veri " + P.label(va) + " 16 ya da veri " + P.label(va) + " ..ADRES");
    } else if (!w.empty() && !P.find(w, to)) {
      return fail("bulunamadı: " + w);
    }
    if (to && (to <= va || to - va > 0x10000000)) return fail("bitiş adresi başlangıçtan sonra olmalı");
    if (to) x.size = (u32)(to - va);
    return setFix(va, x, err) ? say(std::format("{:X}  ", va) + fixText(x, va)) : fail(err);
  }
  if (cmd == "doner" || cmd == "donmez") {
    const std::string w = a.word();
    if (w.empty()) return fail("fonksiyon ya da API adı gerekli");
    if (!P.find(w, va, true)) return fail("bulunamadı: " + w);
    if (P.importIndex(va) < 0 && P.functionIndex(va) < 0) return fail("orada fonksiyon başlamıyor");
    const auto it = fixes_.find((u32)(va - img->base));
    Fix x = it == fixes_.end() ? Fix{} : it->second;
    x.returns = cmd == "doner";
    return setFix(va, x, err) ? say(std::format("{:X} {}  ", va, P.label(va)) + fixText(x, va)) : fail(err);
  }
  if (cmd == "duzeltmeler") {
    for (auto& [rva, x] : fixes_) out += std::format("{:X} {}  {}\n", img->base + rva, P.label(img->base + rva), fixText(x, img->base + rva));
    return out.empty() ? say("düzeltme yok") : true;
  }
  if (cmd == "duzeltme-sil") {
    const std::string w = a.rest();
    if (w.empty() || w == "hepsi") return setFixes({}), true;
    if (!P.find(w, va, true) && !P.find(w, va)) return fail("bulunamadı: " + w);
    return fixes_.count((u32)(va - img->base)) ? setFix(va, {}, err) || fail(err) : fail("orada düzeltme yok");
  }
  if (cmd == "kaydet") return saveNotes() || fail("notlar yazılamadı");
  if (cmd == "geri") return undo() || fail("geri alınacak bir şey yok");
  if (cmd == "ileri") return redo() || fail("yinelenecek bir şey yok");
  if (cmd == "motor") {  // C kodunu hangi motor üretsin
    const std::string w = a.word();
    if (w == "ghidra" || w == "2") {
      if (!second()) return fail(secondError());
      setSecond(true);
    } else if (w == "neşter" || w == "nester" || w == "1") {
      setSecond(false);
    } else if (!w.empty()) {
      return fail("motor neşter ya da motor ghidra");
    }
    return out = useSecond() ? "ghidra" : "neşter", true;
  }
  bool known = false, ok = lookCommand(cmd, a.rest(), out, known);
  if (!known) ok = runCommand(cmd, a.rest(), out, known);
  if (!known) ok = toolCommand(cmd, a.rest(), out, known);
  return known ? ok : fail("bilinmeyen komut: " + cmd + " (yardim yaz)");
}

bool Session::worksStale(const std::string& line) {
  const std::string c = Args{line}.word();
  for (const char* k : {"fonksiyon", "fonksiyon-degil", "veri", "doner", "donmez", "duzeltme-sil", "duzeltmeler"})
    if (c == k) return true;
  return false;
}

Session::Need Session::need(const std::string& line) const {
  Args a{line};
  const std::string c = a.word();
  const auto in = [](std::string_view w, std::initializer_list<const char*> list) { return std::any_of(list.begin(), list.end(), [&](const char* k) { return w == k; }); };
  if (in(c, {"calistir", "baslat", "devam", "dur", "gir", "gec", "cik", "git-kadar", "bitir", "birak", "girdi", "bellek-yaz", "sayi-yaz", "menu", "kayit-al", "calisma-sil", "cagir", "cagir-birak"})) return Need::Run;
  if (c == "yazmac") return a.word().empty() ? Need::None : Need::Run;
  if (c == "yama-yaz") {
    std::error_code ec;
    return std::filesystem::exists(a.path(), ec) ? Need::Outside : Need::Save;
  }
  if (in(c, {"baglan", "surecler", "bellek-denetle", "betik-calistir", "aktar", "tip-dosya"})) return Need::Outside;
  if (in(c, {"vmp-novmp", "vmp-attack", "vmp-mergen", "vmp-dump", "vmp-fix"})) return Need::Outside;  // dışarıdan gelen araç çalışır
  if (c == "uzak") return a.rest().empty() || a.rest() == "kapat" ? Need::None : Need::Outside;
  if (c == "eklenti") {
    const std::wstring w = a.path();
    if (w.empty()) return Need::None;
    for (auto& p : Debugger::shippedPlugins(img->x64))
      if (_wcsicmp(std::filesystem::path(p).stem().c_str(), w.c_str()) == 0) return Need::Run;
    return Need::Outside;
  }
  if (c != "x64dbg") return Need::None;
  // x64dbg'nin yüzlerce komutu var; bazıları dosya yazar, kitaplık ya da eklenti yükler, sisteme dokunur. Yalnız burada adı
  // geçenler incelenen programla sınırlıdır, ötekiler her seferinde sorulur
  static const char* const plain[] = {
      "bp", "bpx", "setbpx", "bc", "bpc", "deletebpx", "be", "bpe", "enablebpx", "bd", "bpd", "disablebpx", "bph", "bphws", "sethardwarebreakpoint", "bphc", "bphwc", "deletehardwarebreakpoint", "bphe", "bphwe", "bphd", "bphwd",
      "bpm", "membp", "setmemorybpx", "bpmrange", "bpmc", "membpc", "deletememorybpx", "bpme", "bpmd", "bpdll", "bcdll", "setexceptionbpx", "deleteexceptionbpx", "bpgoto", "bplist", "bptype", "bpname", "bpcond", "bpcnd", "setbreakpointcondition",
      "bplog", "bpl", "setbreakpointlog", "bplogcondition", "setbreakpointfastresume", "setbreakpointsingleshoot", "setbreakpointsilent", "getbreakpointhitcount", "resetbreakpointhitcount", "bphwcond", "sethardwarebreakpointcondition", "bphwlog",
      "sethardwarebreakpointlog", "sethardwarebreakpointsilent", "sethardwarebreakpointfastresume", "bpmcond", "setmemorybreakpointcondition", "bpmlog", "setmemorybreakpointlog", "setmemorybreakpointsilent", "setmemorybreakpointfastresume",
      "run", "go", "r", "g", "erun", "er", "con", "debugcontinue", "pause", "sti", "stepinto", "sst", "sstep", "sto", "st", "step", "stepover", "rtr", "stepout", "skip", "instrundo", "ticnd", "traceintoconditional", "tocnd", "traceoverconditional",
      "rtu", "runtousercode", "runtoparty", "switchthread", "threadswitch", "suspendthread", "threadsuspend", "resumethread", "threadresume", "threadsetname", "alloc", "free", "fill", "memset", "memcpy", "getpagerights", "setpagerights", "addwatch",
      "delwatch", "var", "varnew", "vardel", "varlist", "find", "findall", "findallmem", "findmemall", "findasm", "asmfind", "reffind", "findref", "ref", "reffindrange", "refrange", "refstr", "strref", "reffunctionpointer", "modcallfind", "guidfind",
      "cmt", "commentset", "commentdel", "commentlist", "lbl", "labelset", "labeldel", "labellist", "bookmark", "bookmarkset", "bookmarkdel", "bookmarklist", "functionadd", "functiondel", "functionlist", "analyse", "analyze", "anal", "cfanal",
      "analx", "analxrefs", "analr", "analrecur", "analadv", "imageinfo", "modimageinfo", "getrelocsize", "exhandlers", "exinfo", "db", "dw", "dd", "dq", "da", "du", "dc", "dt", "log", "disasm", "dis", "d", "dump", "sdump", "asm", "gpa", "getcmdline",
      "getcommandline", "mnemonichelp", "mnemonicbrief", "getstr", "setstr", "strget", "strset", "zydis", "meminfo", "printstack", "logstack", "flushlog", "inc", "dec", "add", "sub", "mul", "div", "and", "or", "xor", "neg", "not", "rol", "ror", "shl",
      "shr", "sar", "push", "pop", "test", "cmp", "mov", "set", "movdqu", "vmovdqu", "rtti", "pedumpsections", "pedumppeheader", "pedumpdatadirectories"};
  const std::string text = a.rest();
  for (size_t i = 0, j; i <= text.size(); i = j + 1) {  // "komut;komut"
    bool quote = false;
    for (j = i; j < text.size() && (quote || text[j] != ';'); j++)
      if (text[j] == '"' && (j == i || text[j - 1] != '\\')) quote = !quote;
    std::string w = Args{std::string_view(text).substr(i, j - i)}.word();
    w = w.substr(0, w.find(','));
    for (char& x : w) x = (char)tolower((u8)x);
    if (!w.empty() && std::none_of(std::begin(plain), std::end(plain), [&](const char* k) { return w == k; })) return Need::Outside;
  }
  return Need::Run;
}

}  // namespace nester
