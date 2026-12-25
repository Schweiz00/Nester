// Bakma komutları: analizin sonucunu kısa satırlarla verir. Yapay zekâ bağlantısı az yazıyla çok şey görsün diye her liste
// önem sırasındadır, süzgeç ve adet alır, sığmayanı sayar.
#include "nester/listing.h"
#include "nester/session.h"
#include "nester/toolchain.h"

namespace nester {

extern const char* const kLookHelp;
const char* const kLookHelp =
    "ozet                        dosya, bulgular, yetenekler ve önemli fonksiyonlar tek bakışta\n"
    "bulgular | numaralar | gizli | algoritmalar | izler | yetenekler | bolumler   [SÜZGEÇ] [ADET]\n"
    "                            numaralar: incelemeyi zorlaştıranlar; gizli: çözülen metinler ve API özetleri; izler: adresler, yollar, anahtarlar\n"
    "fonksiyonlar [SÜZGEÇ] [ADET]   önem sırasıyla, görevleriyle; süzgeç adında, görevinde ve konusunda aranır\n"
    "incele FONKSİYON            görevi, adımları, metinleri, çağıranları, çağırdıkları, görülen değerleri\n"
    "asm ADRES [ADET]            makine komutları\n"
    "kullanim ADRES|API [ADET]   nerelerden kullanılıyor\n"
    "yol NEREDEN [NEREYE]        çağrı yolu; tek ad verilirse başlangıçtan oraya\n"
    "metinler | apiler | disa-aktarilan | siniflar   [SÜZGEÇ] [ADET]\n"
    "oku ADRES [BOY]             dosyadaki baytlar\n";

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
std::string quoted(const std::string& s, bool wide = false, size_t most = 120) { return (wide ? "L\"" : "\"") + cEscape(clip(s, most)) + "\""; }

// Büyük küçük harf ayrımı olmadan aramak için; Türkçe harfler de
std::string folded(std::string_view s) {
  std::string r;
  r.reserve(s.size());
  for (size_t i = 0; i < s.size(); i++) {
    const u8 a = (u8)s[i], b = i + 1 < s.size() ? (u8)s[i + 1] : 0;
    if (a < 0x80) r += (char)tolower(a);
    else if (a == 0xC4 && (b == 0xB0 || b == 0xB1)) r += 'i', i++;
    else if ((a == 0xC4 || a == 0xC5) && b == 0x9E) r += (char)a, r += '\x9F', i++;
    else if (a == 0xC3 && (b == 0x87 || b == 0x96 || b == 0x9C)) r += (char)a, r += (char)(b + 0x20), i++;
    else r += (char)a;
  }
  return r;
}

// "[SÜZGEÇ] [ADET]": sondaki sayı adettir; tırnak içindeki yazı sayı da olsa süzgeçtir
struct Pick {
  std::string filter;
  size_t most;
  Pick(std::string a, size_t usual) : most(usual) {
    const bool marks = !a.empty() && a[0] == '"';
    if (marks) filter = wordOf(a);
    size_t k = a.size();
    while (k && isdigit((u8)a[k - 1])) k--;
    if (k < a.size() && a.size() - k < 7 && (!k || a[k - 1] == ' ')) most = std::max<size_t>(1, strtoul(a.c_str() + k, nullptr, 10)), a.erase(k);
    while (!a.empty() && isspace((u8)a.back())) a.pop_back();
    if (!marks) filter = a;
    filter = folded(filter);
  }
  bool fits(std::string_view s) const { return filter.empty() || folded(s).find(filter) != std::string::npos; }
};

// text(i): süzgecin baktığı yazı (boşsa satır atlanır); row(i): yazılacak satır
std::string rows(size_t n, const Pick& p, const std::function<std::string(size_t)>& text, const std::function<std::string(size_t)>& row) {
  std::string out;
  size_t hit = 0;
  for (size_t i = 0; i < n; i++) {
    const std::string t = text(i);
    if (t.empty() || !p.fits(t)) continue;
    if (hit++ < p.most) out += row(i) + "\n";
  }
  if (hit > p.most) out += std::format("... {} tane daha\n", hit - p.most);
  return hit ? out : p.filter.empty() ? "yok\n" : "süzgece uyan yok\n";
}

}  // namespace

bool Session::lookCommand(const std::string& cmd, std::string a, std::string& out, bool& known) const {
  const Program& P = *program;
  const Image& I = *img;
  known = true;
  auto fail = [&](const std::string& s) { return out = s, false; };
  auto say = [&](std::string s) { return out = std::move(s), true; };
  auto where = [&](u64 at) {
    const int f = P.functionContaining(at);
    if (f < 0) return at ? std::format("{:X}", at) : std::string("-");
    const u64 va = P.funcs[(size_t)f].va;
    return functionName((u32)f) + (at == va ? "" : std::format("+0x{:X}", at - va));
  };
  auto address = [&](u64& va, bool cell = false) {
    const std::string w = wordOf(a);
    if (w.empty()) return fail("adres ya da ad gerekli");
    return P.find(w, va, cell) || fail("bulunamadı: " + w);
  };
  auto function = [&](int& f) {
    u64 va = 0;
    if (!address(va)) return false;
    f = P.functionContaining(va);
    return f >= 0 || fail("orada fonksiyon yok");
  };
  auto names = [&](const std::vector<u32>& v, size_t most) {
    std::string s;
    for (size_t i = 0; i < v.size() && i < most; i++) s += (i ? ", " : "") + functionName(v[i]);
    return s + (v.size() > most ? std::format(" ve {} tane daha", v.size() - most) : "");
  };
  auto role = [&](u32 f) { return map->info[f].role.empty() ? std::string() : "  " + std::string(map->info[f].guess ? "(tahmin) " : "") + map->info[f].role; };
  // API'nin kullanıldığı yerler: doğrudan ve atlama fonksiyonu üzerinden
  auto apiUses = [&](u64 iat) {
    std::vector<Xref> v;
    for (auto& x : P.xrefsTo(iat)) {
      const int f = P.functionContaining(x.from);
      if (f >= 0 && P.funcs[(size_t)f].thunk && P.funcs[(size_t)f].thunkImport >= 0) {
        for (auto& y : P.xrefsTo(P.funcs[(size_t)f].va)) v.push_back(y);
      } else {
        v.push_back(x);
      }
    }
    return v;
  };
  u64 va = 0;
  int f = -1;

  if (cmd == "ozet") {
    const u64 size = I.file.empty() ? I.mem.size() : I.file.size();
    out = std::format("dosya: {}, {} bit {}, {}, {:.1f} KB\n", I.name, I.x64 ? 64 : 32, I.kindName(), I.subsystemName(), (double)size / 1024);
    if (!compiler.empty()) out += "derleyici: " + compiler + "\n";
    if (const std::string d = I.buildDate(); !d.empty()) out += "derlendiği tarih: " + d + "\n";
    for (size_t i = 0; i < P.build->facts.size() && i < 6; i++) out += P.build->facts[i].first + ": " + P.build->facts[i].second + "\n";
    for (auto& [k, v] : I.version)
      if (!v.empty() && (k == "FileDescription" || k == "CompanyName" || k == "FileVersion")) out += k + ": " + v + "\n";
    if (I.kind == Image::Pe) out += "imza: " + (!signature.present ? std::string("yok") : (signature.valid ? "geçerli, " : "geçersiz, ") + (signature.signer.empty() ? signature.detail : signature.signer)) + "\n";
    if (unpacked && unpacked->img) {
      out += std::format("paket açıldı{}: asıl giriş noktası {:X}, {} komut, {:.1f} sn\n", unpacked->state == Unpacked::State::Partial ? " (eksikleriyle)" : "", unpacked->oep, unpacked->insns, unpacked->seconds);
      for (auto& n : unpacked->notes) out += "  " + n + "\n";
    } else if (unpacked && unpacked->state == Unpacked::State::Failed) {
      out += "paket açılamadı: " + unpacked->why + "\n";
    }
    if (!packer.empty()) out += "paketleyici ya da koruyucu: " + packer + (isProtected ? " (korunan kısımların içi okunamaz)" : "") + "\n";
    if (const std::string t = rulesText(rules); !t.empty()) out += "tanınanlar (Detect It Easy kuralları):\n" + t;
    size_t own = 0;
    for (auto& q : P.funcs) own += !q.library && !q.thunk;
    std::set<std::string> dlls;
    for (auto& m : I.imports) dlls.insert(folded(m.dll));
    out += std::format("içinde: {} fonksiyon ({} programın kendi kodu), {} metin, {} API ({} DLL), {} dışa aktarılan, {} sınıf\n", P.funcs.size(), own, P.strings.size(), I.imports.size(), dlls.size(), I.exports.size(), classes->classes.size());
    if (P.mainVa) out += std::format("ana fonksiyon: {} {:X}\n", P.label(P.mainVa), P.mainVa);
    else if (I.entry()) out += std::format("giriş noktası: {:X}\n", I.entry());
    out += std::format("dikkat puanı: {} / 100\n", attention);
    if (!findings.empty()) {
      out += "bulgular:\n";
      for (size_t i = 0; i < findings.size() && i < 12; i++) out += std::format("  [{}] {}: {}\n", findingLevelName(findings[i].level), findings[i].group, clip(findings[i].title, 160));
      if (findings.size() > 12) out += std::format("  ... {} tane daha\n", findings.size() - 12);
    }
    if (!capabilities.empty()) {
      out += "yetenekler: ";
      for (size_t i = 0; i < capabilities.size(); i++) out += std::format("{}{} ({})", i ? ", " : "", capabilities[i].tag->title, capabilities[i].funcs.size());
      out += "\n";
    }
    if (!crypto.empty()) {
      std::vector<std::string> v;
      for (auto& c : crypto)
        if (std::find(v.begin(), v.end(), c.name) == v.end()) v.push_back(c.name);
      out += "algoritmalar: ";
      for (size_t i = 0; i < v.size() && i < 20; i++) out += (i ? ", " : "") + v[i];
      out += "\n";
    }
    std::map<std::string, size_t> kinds;
    for (auto& i : indicators) kinds[i.kind]++;
    if (!kinds.empty()) {
      out += "izler: ";
      size_t n = 0;
      for (auto& [k, c] : kinds) out += std::format("{}{} {}", n++ ? ", " : "", c, k);
      out += "\n";
    }
    if (!secrets->strings.empty() || !tricks.empty()) out += std::format("çözülen gizli metin: {}, incelemeyi zorlaştıran numara: {}\n", secrets->strings.size(), tricks.size());
    out += "önemli fonksiyonlar:\n";
    size_t n = 0;
    for (u32 k : map->ranking()) {
      if (P.funcs[k].library || P.funcs[k].thunk) continue;
      if (n++ == 15) break;
      out += std::format("  {:X} {}{}\n", P.funcs[k].va, functionName(k), clip(role(k), 200));
    }
    return out += run->runs() ? std::format("çalıştırma kaydı: {} (calisma ile özeti)\n", run->runs()) : "çalıştırma kaydı: yok\n", true;
  }

  if (cmd == "bulgular")
    return say(rows(findings.size(), {a, 60}, [&](size_t i) { return std::string(findingLevelName(findings[i].level)) + " " + findings[i].group + " " + findings[i].title + " " + findings[i].detail; }, [&](size_t i) {
      const Finding& x = findings[i];
      std::string s = std::format("[{}] {}: {}", findingLevelName(x.level), x.group, x.title);
      if (!x.detail.empty()) s += "  " + clip(x.detail, 300);
      for (size_t k = 0; k < x.at.size() && k < 5; k++) s += (k ? ", " : "   ") + std::format("{:X}", x.at[k]);
      return s + (x.at.size() > 5 ? std::format(" ve {} yer", x.at.size() - 5) : "");
    }));
  if (cmd == "numaralar") {
    std::vector<std::pair<Trick, bool>> v;  // çalışırken görülenler de
    for (auto& t : tricks) v.push_back({t, false});
    for (auto& t : run->tricks(*this))
      if (t.live) v.push_back({t.t, true});
    return say(rows(v.size(), {a, 60}, [&](size_t i) { return std::string(trickKindName(v[i].first.kind)) + " " + v[i].first.title + " " + v[i].first.detail; }, [&](size_t i) {
      const Trick& t = v[i].first;
      return std::format("{:X} {}  {}{}: {}  {}{}", t.at, where(t.at), t.weak ? "belki " : "", trickKindName(t.kind), t.title, clip(t.detail, 200), v[i].second ? "  (çalışırken görüldü)" : "");
    }));
  }
  if (cmd == "gizli") {
    const auto& S = secrets->strings;
    const auto& H = secrets->hashes;
    out = rows(S.size() + H.size(), {a, 80}, [&](size_t i) { return i < S.size() ? S[i].text : H[i - S.size()].name; }, [&](size_t i) {
      if (i >= S.size()) return std::format("{:X} {}  0x{:08X} = {} ({} özeti)", H[i - S.size()].at, where(H[i - S.size()].at), H[i - S.size()].value, H[i - S.size()].name, H[i - S.size()].algorithm);
      return std::format("{:X} {}  {}{}  {}{}{}", S[i].at, where(S[i].at), S[i].weak ? "belki " : "", hiddenKindName(S[i].kind), quoted(S[i].text, S[i].wide, 200), S[i].decoder ? "  çözen " + where(S[i].decoder) : "", S[i].key.empty() ? "" : "  anahtar " + S[i].key);
    });
    for (auto& x : secrets->files) out += std::format("gömülü dosya: dosyada {:X}{}, {} bayt{}\n", x.offset, x.va ? std::format(", {:X}", x.va) : "", x.data.size(), x.key.empty() ? "" : ", anahtar " + x.key);
    return true;
  }
  if (cmd == "algoritmalar")
    return say(rows(crypto.size(), {a, 60}, [&](size_t i) { return crypto[i].name + " " + crypto[i].group + " " + crypto[i].what; }, [&](size_t i) {
      const CryptoHit& c = crypto[i];
      return std::format("{:X} {}{} ({}): {}{}", c.va, c.weak ? "belki " : "", c.name, c.group, c.what, c.funcs.empty() ? "" : "  kullanan: " + names(c.funcs, 6));
    }));
  if (cmd == "izler")
    return say(rows(indicators.size(), {a, 80}, [&](size_t i) { return indicators[i].kind + " " + indicators[i].text; }, [&](size_t i) {
      const Indicator& x = indicators[i];
      return std::format("{:X} {}: {}{}", x.va, x.kind, cEscape(clip(x.text, 300)), x.funcs.empty() ? "" : "  kullanan: " + names(x.funcs, 4));
    }));
  if (cmd == "yetenekler")
    return say(rows(capabilities.size(), {a, 60}, [&](size_t i) {
      std::string s = capabilities[i].tag->title;
      for (auto& n : capabilities[i].apis) s += " " + n;
      return s;
    }, [&](size_t i) {
      const Capability& c = capabilities[i];
      std::string s = std::string(c.tag->title) + ": ";
      for (size_t k = 0; k < c.apis.size() && k < 12; k++) s += (k ? ", " : "") + c.apis[k];
      if (c.apis.size() > 12) s += std::format(" ve {} API", c.apis.size() - 12);
      std::vector<u32> v;
      for (auto& [k, n] : c.funcs) v.push_back(k);
      return s + (v.empty() ? "" : "  yapan: " + names(v, 8));
    }));
  if (cmd == "bolumler")
    return say(rows(I.sections.size(), {a, 100}, [&](size_t i) { return I.sections[i].name + " "; }, [&](size_t i) {
      const Section& s = I.sections[i];
      return std::format("{:X}  {:8} {}{}{}  bellekte {:X}, dosyada {:X}, entropi {:.2f}", I.base + s.rva, s.name, s.read() ? "r" : "-", s.write() ? "w" : "-", s.exec() ? "x" : "-", s.vsize, s.rawSize, s.entropy);
    }));

  if (cmd == "fonksiyonlar") {
    const Pick p(a, 40);
    const std::vector<u32> order = map->ranking();
    return say(rows(order.size(), p, [&](size_t i) {
      const u32 k = order[i];
      if (p.filter.empty()) return P.funcs[k].library || P.funcs[k].thunk ? std::string() : std::string("+");
      std::string s = functionName(k) + " " + map->info[k].role;
      for (auto* t : map->info[k].tags) s += std::string(" ") + t->title;
      return s;
    }, [&](size_t i) { return std::format("{:X} {}  {} bayt{}{}", P.funcs[order[i]].va, functionName(order[i]), P.funcs[order[i]].bytes, P.funcs[order[i]].library ? ", kitaplık" : "", clip(role(order[i]), 200)); }));
  }

  if (cmd == "incele") {
    if (!function(f)) return false;
    const u32 k = (u32)f;
    const Function& F = P.funcs[k];
    const FuncInfo& N = map->info[k];
    out = std::format("{} {:X}  {} bayt, {} blok, {} döngü{}{}{}\n", functionName(k), F.va, F.bytes, F.blocks.size(), N.loops, F.library ? ", kitaplık kodu" : "", F.exported ? ", dışa aktarılıyor" : "", F.virt ? ", korunan kod" : "");
    out += "bildirimi: " + protoText(k) + "\n";
    if (!N.role.empty()) out += "görevi: " + std::string(N.guess ? "(tahmin) " : "") + N.role + "\n";
    if (const int c = classes->ownerOf(F.va); c >= 0) out += "sınıfı: " + classes->classes[(size_t)c].name + "\n";
    if (const std::string c = P.comment(F.va); !c.empty()) out += "yorum: " + c + "\n";
    std::string tags;
    for (auto* t : N.tags) tags += (tags.empty() ? "" : ", ") + std::string(t->title);
    for (auto* t : N.deepTags) tags += (tags.empty() ? "" : ", ") + std::string(t->title) + " (çağırdıkları)";
    if (!tags.empty()) out += "konuları: " + tags + "\n";
    if (!N.steps.empty()) {
      out += "adımları:\n";
      size_t n = 0, all = 0;
      const bool many = std::count_if(N.steps.begin(), N.steps.end(), [](const Step& s) { return s.weight > 0; }) > 5;  // ayrıntılar ancak az adım varsa
      for (auto& s : N.steps) {
        if (many && !s.weight) continue;
        if (all++ < 25) n++, out += std::format("  {:X} {}\n", s.at, clip(s.text, 200));
      }
      if (all > n) out += std::format("  ... {} adım daha\n", all - n);
    }
    if (!N.strings.empty() || !N.builtStrings.empty()) {
      out += "metinleri: ";
      size_t n = 0;
      for (auto& [at, t] : N.builtStrings)
        if (n < 12) out += (n++ ? ", " : "") + quoted(t, false, 100);
      for (u32 s : N.strings)
        if (n < 12) out += (n++ ? ", " : "") + quoted(P.strings[s].text, P.strings[s].wide, 100);
      const size_t all = N.strings.size() + N.builtStrings.size();
      out += all > n ? std::format(" ve {} tane daha\n", all - n) : "\n";
    }
    std::vector<std::string> apis;
    for (auto& c : N.calls)
      if (c.import >= 0 && std::find(apis.begin(), apis.end(), c.name) == apis.end()) apis.push_back(c.name);
    if (!apis.empty()) {
      out += "API'leri: ";
      for (size_t i = 0; i < apis.size() && i < 25; i++) out += (i ? ", " : "") + apis[i];
      out += apis.size() > 25 ? std::format(" ve {} tane daha\n", apis.size() - 25) : "\n";
    }
    auto edge = [&](const MapEdge& e, u32 other) { return functionName(other) + (e.kind == EdgeKind::Call ? "" : std::format(" ({}{})", edgeKindName(e.kind), e.via.empty() ? "" : " " + e.via)) + (e.count > 1 ? std::format(" x{}", e.count) : ""); };
    const auto to = map->out(k);
    const auto from = map->in(k);
    if (!to.empty()) {
      out += "çağırdıkları: ";
      for (size_t i = 0; i < to.size() && i < 25; i++) out += (i ? ", " : "") + edge(to[i], to[i].to);
      out += to.size() > 25 ? std::format(" ve {} tane daha\n", to.size() - 25) : "\n";
    }
    if (from.empty()) {
      out += "çağıranı bulunamadı\n";
    } else {
      out += "çağıranları: ";
      for (size_t i = 0; i < from.size() && i < 15; i++) out += (i ? ", " : "") + edge(map->edges[from[i]], map->edges[from[i]].from);
      out += from.size() > 15 ? std::format(" ve {} tane daha\n", from.size() - 15) : "\n";
    }
    if (const auto v = map->pathTo(k); !v.empty()) {
      out += "başlangıçtan yolu: " + functionName(map->edges[v[0]].from);
      for (u32 e : v) out += " > " + functionName(map->edges[e].to);
      out += "\n";
    }
    for (auto& t : tricks)
      if (t.func == F.va) out += std::format("numara: {:X} {}{}\n", t.at, t.weak ? "belki " : "", t.title);
    for (auto& s : secrets->strings)
      if (s.func == F.va && !s.weak) out += std::format("gizli metin: {:X} {}\n", s.at, quoted(s.text, s.wide));
    if (const auto seen = run->entriesOf(F.va); !seen.empty()) {
      out += "çalışırken görülen çağrıları:\n";
      for (size_t i = 0; i < seen.size() && i < 4; i++) {
        out += "  (";
        for (size_t n = 0; n < seen[i].args.size(); n++) out += (n ? ", " : "") + clip(run->show(*this, seen[i].args[n]), 120);
        out += ")" + (seen[i].back && seen[i].ret.type != 'v' ? " = " + clip(run->show(*this, seen[i].ret), 120) : std::string()) + "\n";
      }
      if (seen.size() > 4) out += std::format("  ... {} tane daha: degerler {}\n", seen.size() - 4, functionName(k));
    }
    return true;
  }

  if (cmd == "asm") {
    if (!address(va)) return false;
    if (!I.isCode(va)) return fail("orası kod değil; oku ile baytlarına bakılır");
    f = P.functionContaining(va);
    const bool given = !a.empty();
    const size_t most = std::clamp<size_t>(given ? strtoul(a.c_str(), nullptr, 10) : 120, 1, 3000);
    size_t n = 0;
    x86::Insn in;
    std::vector<AsmToken> tokens;
    u64 at = va;
    // Kod bölümünde veri olduğu söylenen yer: metinler ve baytlar
    auto data = [&] {
      const u64 end = std::prev(std::upper_bound(P.notCode.begin(), P.notCode.end(), at, [](u64 v, const auto& r) { return v < r.first; }))->second;
      const StringItem* s = P.stringAt(at);
      if (s && s->va == at) {
        out += std::format("{:X}  {}\n", at, clip((s->wide ? "L\"" : "\"") + cEscape(s->text) + "\"", 300));
        at = std::min(end, at + s->bytes + (s->wide ? 2 : 1));
        return;
      }
      out += std::format("{:X}  db     ", at);
      for (int k = 0; k < 16 && at < end && !(k && P.stringAt(at)); k++, at++) out += std::format(" {:02X}", *I.at(at));
      out += '\n';
    };
    for (; n < most; n++) {
      if (I.isCode(at) && !P.isCode(at)) {
        if (!given && f >= 0) return true;
        data();
        continue;
      }
      if (!P.decode(at, in)) break;
      if (!given && P.functionContaining(at) != f) return true;  // fonksiyon bitti
      tokens.clear();
      out += std::format("{:X}  {}\n", at, clip(formatTokens(P, in, tokens), 300));
      at = in.next();
    }
    if (n == most && (given || P.functionContaining(at) == f)) out += std::format("... devamı: asm {:X}\n", at);
    return n || fail("orada komut yok");
  }

  if (cmd == "kullanim") {
    const std::string w = wordOf(a);
    if (w.empty()) return fail("adres ya da ad gerekli");
    if (!P.find(w, va, true)) return fail("bulunamadı: " + w);
    struct Use { u64 at; std::string kind; };
    std::vector<Use> v;
    std::set<u64> seen;
    if (P.importAt(va)) {
      for (auto& x : apiUses(va))
        if (seen.insert(x.from).second) v.push_back({x.from, xrefKindName(x.kind)});
    } else {
      for (auto& x : P.xrefsTo(va))
        if (seen.insert(x.from).second) v.push_back({x.from, xrefKindName(x.kind)});
      if (f = P.functionIndex(va); f >= 0)  // haritanın bildiği dolaylı çağrılar
        for (u32 k : map->in((u32)f)) {
          const MapEdge& e = map->edges[k];
          if (e.kind != EdgeKind::Call && e.kind != EdgeKind::Tail && e.at && seen.insert(e.at).second) v.push_back({e.at, std::string(edgeKindName(e.kind)) + (e.via.empty() ? "" : " " + e.via)});
        }
    }
    if (v.empty()) return say("doğrudan kullanan bulunamadı; dolaylı kullanılıyor olabilir\n");
    out = std::format("{}: {} yer\n", clip(P.label(va), 200), v.size());
    return out += rows(v.size(), {a, 60}, [&](size_t i) { return where(v[i].at) + " " + v[i].kind; }, [&](size_t i) {
      x86::Insn in;
      const bool code = P.functionContaining(v[i].at) >= 0 && P.decode(v[i].at, in);
      return std::format("{:X} {}  {}  {}", v[i].at, where(v[i].at), v[i].kind, code ? clip(x86::format(in, P.formatOptions()), 160) : clip(P.label(v[i].at), 160));
    }), true;
  }

  if (cmd == "yol") {
    int g = -1;
    if (!function(f)) return false;
    std::vector<u32> v;
    if (a.empty()) {
      v = map->pathTo((u32)f);
      if (v.empty()) {
        for (auto& r : map->roots)
          if (r.func == (u32)f) return say(functionName((u32)f) + " kendisi bir başlangıç noktası: " + r.why + "\n");
        return fail("başlangıçtan oraya giden yol bulunamadı");
      }
    } else {
      if (!function(g)) return false;
      v = map->path((u32)f, (u32)g);
      if (v.empty()) return fail(f == g ? "ikisi aynı fonksiyon" : "aralarında çağrı yolu bulunamadı");
    }
    out = functionName(map->edges[v[0]].from) + "\n";
    for (u32 k : v) {
      const MapEdge& e = map->edges[k];
      out += std::format("  {:X} {}{} -> {}\n", e.at, edgeKindName(e.kind), e.via.empty() ? "" : " " + e.via, functionName(e.to));
    }
    return true;
  }

  if (cmd == "metinler")
    return say(rows(P.strings.size(), {a, 80}, [&](size_t i) { return P.strings[i].text; }, [&](size_t i) {
      const StringItem& s = P.strings[i];
      const auto x = P.xrefsTo(s.va);
      const std::string who = x.empty() ? std::string() : "  " + where(x[0].from) + (x.size() > 1 ? std::format(" ve {} yer", x.size() - 1) : "");
      return std::format("{:X} {}{}", s.va, quoted(s.text, s.wide, 200), who);
    }));
  if (cmd == "apiler")
    return say(rows(I.imports.size(), {a, 150}, [&](size_t i) { return I.imports[i].dll + "!" + I.imports[i].name; }, [&](size_t i) {
      const auto v = apiUses(I.imports[i].iat);
      return std::format("{}!{}  {} yer{}", I.imports[i].dll, I.imports[i].name, v.size(), v.empty() ? "" : "  " + where(v[0].from));
    }));
  if (cmd == "disa-aktarilan")
    return say(rows(I.exports.size(), {a, 100}, [&](size_t i) { return I.exports[i].name + " " + I.exports[i].forwarder + " "; }, [&](size_t i) {
      const Export& e = I.exports[i];
      const int k = P.functionIndex(e.va);
      return std::format("{:X} {}{}{}", e.va, e.name.empty() ? std::format("#{}", e.ordinal) : e.name, e.forwarder.empty() ? "" : " -> " + e.forwarder, k >= 0 ? clip(role((u32)k), 160) : "");
    }));
  if (cmd == "siniflar") {
    const Pick p(a, 60);
    const auto& all = classes->classes;
    std::vector<const ClassInfo*> v;
    for (auto& c : all)
      if (p.fits(c.name)) v.push_back(&c);
    const auto exact = std::find_if(v.begin(), v.end(), [&](const ClassInfo* c) { return folded(c->name) == p.filter; });
    if (v.size() != 1 && exact == v.end())
      return say(rows(v.size(), {std::to_string(p.most), 60}, [&](size_t i) { return v[i]->name; }, [&](size_t i) {
        size_t m = 0;
        for (auto& t : v[i]->vtables) m += t.methods.size();
        return std::format("{}{}  {} sanal metot{}", v[i]->name, v[i]->bases.empty() ? "" : " : " + v[i]->bases[0].name, m, v[i]->size ? std::format(", {} bayt", v[i]->size) : "");
      }));
    const ClassInfo& c = exact != v.end() ? **exact : *v[0];
    out = std::format("{} {}{}{}\n", c.isStruct ? "struct" : "class", c.name, c.size ? std::format(", {} bayt", c.size) : "", c.hasRtti ? "" : " (adı dosyada yok, Neşter verdi)");
    for (auto& b : c.bases) out += std::format("  tabanı: {}{} +0x{:X}\n", b.isVirtual ? "virtual " : "", b.name, b.offset);
    for (u64 x : c.ctors) out += std::format("  kurucu: {:X} {}\n", x, P.label(x));
    for (u64 x : c.dtors) out += std::format("  yıkıcı: {:X} {}\n", x, P.label(x));
    for (auto& t : c.vtables) {
      out += std::format("  sanal tablo {:X}, nesnede +0x{:X}:\n", t.va, t.offset);
      for (size_t i = 0; i < t.methods.size() && i < 80; i++) out += std::format("    [{}] {:X} {}\n", i, t.methods[i], P.label(t.methods[i]));
      if (t.methods.size() > 80) out += std::format("    ... {} tane daha\n", t.methods.size() - 80);
    }
    for (auto& x : c.fields) out += std::format("  +0x{:X} {} ({} bayt)\n", x.offset, x.type, x.size);
    return true;
  }

  if (cmd == "oku") {
    if (!address(va)) return false;
    const size_t have = I.available(va), n = std::min(have, std::clamp<size_t>(a.empty() ? 64 : strtoul(a.c_str(), nullptr, 0), 1, 1 << 14));
    const u8* b = I.at(va, n);
    if (!n || !b) return fail("bu adres dosyada yok");
    for (size_t i = 0; i < n; i += 16) {
      std::string h, t;
      for (size_t k = i; k < std::min(n, i + 16); k++) h += std::format("{:02X} ", b[k]), t += b[k] >= 0x20 && b[k] < 0x7F ? (char)b[k] : '.';
      out += std::format("{:X}  {:48} {}\n", va + i, h, t);
    }
    return true;
  }
  known = false;
  return false;
}

}  // namespace nester
