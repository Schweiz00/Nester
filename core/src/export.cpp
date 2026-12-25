// Oturumun çıktıları: HTML ve JSON rapor, tek dosyada C kodu, komut dökümü, ad listesi, tablolar.
#include <windows.h>

#include <shlobj.h>

#include <cmath>
#include <ctime>

#include "nester/listing.h"
#include "nester/session.h"
#include "nester/toolchain.h"

namespace nester {
using namespace x86;

namespace {

std::string sizeText(u64 n) {
  if (n < 1024) return std::format("{} bayt", n);
  if (n < 1024 * 1024) return std::format("{:.1f} KB", (double)n / 1024);
  return std::format("{:.1f} MB", (double)n / 1048576);
}

std::string html(std::string_view s) {
  std::string r;
  r.reserve(s.size() + 16);
  for (size_t i = 0; i < s.size(); i++) {
    const u8 c = (u8)s[i];
    if (c == '&') r += "&amp;";
    else if (c == '<') r += "&lt;";
    else if (c == '>') r += "&gt;";
    else if (c == '"') r += "&quot;";
    else if (c == '\'') r += "&#39;";
    else if (c == '\n' || c == '\t') r += (char)c;
    else if (c < 0x20 || c == 0x7F) r += std::format("\\x{:02X}", c);
    else if (const size_t n = utf8Length(s, i); n) r.append(s, i, n), i += n - 1;
    else r += "\xEF\xBF\xBD";
  }
  return r;
}

const char* tokClass(Tok k) {
  switch (k) {
    case Tok::Keyword: return "k";
    case Tok::Type: return "t";
    case Tok::Number: return "n";
    case Tok::String: return "s";
    case Tok::Comment: return "c";
    case Tok::Func: return "f";
    case Tok::Global: return "g";
    case Tok::Label: return "l";
    case Tok::Field: return "d";
    default: return nullptr;
  }
}

std::string codeHtml(const Decompiled& d, size_t maxLines) {
  std::string s;
  size_t n = 0;
  for (auto& l : d.lines) {
    if (n++ >= maxLines) {
      s += std::format("<span class=c>... {} satır daha</span>\n", d.lines.size() - maxLines);
      break;
    }
    size_t at = 0;
    for (auto& t : l.tokens) {
      if (t.pos < at || t.pos + t.len > l.text.size()) continue;
      const char* c = tokClass(t.kind);
      if (!c) continue;
      s += html(std::string_view(l.text).substr(at, t.pos - at));
      s += std::string("<span class=") + c + ">" + html(std::string_view(l.text).substr(t.pos, t.len)) + "</span>";
      at = t.pos + t.len;
    }
    s += html(std::string_view(l.text).substr(at)) + "\n";
  }
  return s;
}

// Tablo hücresi: elektronik tablo programları = + - @ ile başlayanı formül sanar, dosyadan gelen metin buna yol açmasın
std::string cell(std::string_view t) {
  std::string s = "\"";
  if (!t.empty() && std::string_view("=+-@\t\r").find(t[0]) != std::string_view::npos) s += '\'';
  for (size_t i = 0; i < t.size(); i++) {
    if (t[i] == '"') s += "\"\"";
    else if (t[i] == '\n' || t[i] == '\r') s += ' ';
    else if (const size_t n = utf8Length(t, i); n) s.append(t, i, n), i += n - 1;
    else s += "\xEF\xBF\xBD";
  }
  return s + "\"";
}

// Küçük JSON yazıcı
struct Json {
  std::string s;
  bool first = true;
  void sep() {
    if (!first) s += ',';
    first = false;
  }
  Json& key(std::string_view k) {
    sep();
    s += '"' + jsonEscape(k) + "\":";
    first = true;
    return *this;
  }
  void str(std::string_view v) { sep(), s += '"' + jsonEscape(v) + '"'; }
  void num(auto v) { sep(), s += std::format("{}", v); }
  void flag(bool v) { sep(), s += v ? "true" : "false"; }
  void adr(u64 v) { sep(), s += std::format("\"0x{:X}\"", v); }
  void open(char c) { sep(), s += c, first = true; }
  void close(char c) { s += c, first = false; }
};

}  // namespace

// ---------------------------------------------------------------- JSON

std::string Session::reportJson(size_t maxCode) const {
  const Image& I = *img;
  const Program& P = *program;
  Json j;
  auto fname = [&](u32 f) { return P.functionName(P.funcs[f]); };
  auto fnameAt = [&](u64 va) {
    const int k = va ? P.functionContaining(va) : -1;
    return k < 0 ? std::string() : fname((u32)k);
  };
  j.open('{');
  j.key("surum").num(1);
  j.key("dosya").open('{');
  j.key("ad").str(I.name), j.key("boyut").num(I.file.size()), j.key("md5").str(I.md5), j.key("sha1").str(I.sha1), j.key("sha256").str(I.sha256), j.key("imphash").str(I.imphash);
  j.key("mimari").str(I.x64 ? "x64" : "x86"), j.key("tur").str(I.kindName() == "program" ? "EXE" : I.kindName()), j.key("altSistem").str(I.subsystemName()), j.key("taban").adr(I.base), j.key("giris").adr(I.entry());
  j.key("tarih").str(I.buildDate()), j.key("derleyici").str(compiler), j.key("paketleyici").str(packer), j.key("korumali").flag(isProtected), j.key("pdb").str(I.pdbPath);
  j.key("taninanlar").open('[');
  for (auto& h : rules.hits)
    if (ruleShown(h)) j.open('{'), j.key("tur").str(ruleTypeName(h.type)), j.key("ad").str(h.name), j.key("surum").str(h.version), j.key("ayrinti").str(h.options), j.key("tahmin").flag(h.guess), j.close('}');
  j.close(']');
  j.key("imza").open('{');
  j.key("var").flag(signature.present), j.key("gecerli").flag(signature.valid), j.key("imzalayan").str(signature.signer), j.close('}');
  j.key("surumBilgisi").open('{');
  for (auto& [k, v] : I.version) j.key(k).str(v);
  j.close('}');
  j.key("derleme").open('{');
  for (auto& [k, v] : P.build->facts) j.key(k).str(v);
  j.key("paketler").open('[');
  for (auto& p : P.build->packages) j.str(p);
  j.close(']'), j.close('}'), j.close('}');
  j.key("dikkat").num(attention);
  j.key("bulgular").open('[');
  for (auto& f : findings) {
    j.open('{'), j.key("onem").str(findingLevelName(f.level)), j.key("grup").str(f.group), j.key("baslik").str(f.title), j.key("ayrinti").str(f.detail), j.key("adresler").open('[');
    for (u64 a : f.at) j.adr(a);
    j.close(']'), j.close('}');
  }
  j.close(']');
  j.key("yetenekler").open('[');
  for (auto& c : capabilities) {
    j.open('{'), j.key("kimlik").str(c.tag->id), j.key("baslik").str(c.tag->title), j.key("apiler").open('[');
    for (auto& a : c.apis) j.str(a);
    j.close(']'), j.key("fonksiyonlar").open('[');
    for (size_t i = 0; i < c.funcs.size() && i < 50; i++) j.str(fname(c.funcs[i].first));
    j.close(']'), j.close('}');
  }
  j.close(']');
  j.key("izler").open('[');
  for (auto& i : indicators) {
    j.open('{'), j.key("tur").str(i.kind), j.key("metin").str(i.text), j.key("adres").adr(i.va), j.key("fonksiyonlar").open('[');
    for (u32 f : i.funcs) j.str(fname(f));
    j.close(']'), j.close('}');
  }
  j.close(']');
  j.key("gizliMetinler").open('[');
  for (auto& h : secrets->strings) j.open('{'), j.key("metin").str(h.text), j.key("tur").str(hiddenKindName(h.kind)), j.key("adres").adr(h.at), j.key("fonksiyon").str(fnameAt(h.func)), j.key("cozucu").str(fnameAt(h.decoder)), j.key("anahtar").str(h.key), j.key("belirsiz").flag(h.weak), j.close('}');
  j.close(']');
  j.key("apiOzetleri").open('[');
  for (auto& h : secrets->hashes) j.open('{'), j.key("ad").str(h.name), j.key("algoritma").str(h.algorithm), j.key("deger").adr(h.value), j.key("adres").adr(h.at), j.close('}');
  j.close(']');
  j.key("sifreleme").open('[');
  for (auto& c : crypto) {
    j.open('{'), j.key("ad").str(c.name), j.key("kanit").str(c.what), j.key("tur").str(c.group), j.key("adres").adr(c.va), j.key("belirsiz").flag(c.weak), j.key("fonksiyonlar").open('[');
    for (u32 f : c.funcs) j.str(fname(f));
    j.close(']'), j.close('}');
  }
  j.close(']');
  j.key("numaralar").open('[');
  for (auto& t : tricks) j.open('{'), j.key("tur").str(trickKindName(t.kind)), j.key("baslik").str(t.title), j.key("ayrinti").str(t.detail), j.key("adres").adr(t.at), j.key("fonksiyon").str(fnameAt(t.func)), j.key("belirsiz").flag(t.weak), j.close('}');
  j.close(']');
  j.key("bolumler").open('[');
  for (auto& s : I.sections) j.open('{'), j.key("ad").str(s.name), j.key("adres").adr(I.base + s.rva), j.key("bellekBoyu").num(s.vsize), j.key("dosyaBoyu").num(s.rawSize), j.key("entropi").num(std::round(s.entropy * 100) / 100), j.key("izin").str(std::string(s.read() ? "r" : "-") + (s.write() ? "w" : "-") + (s.exec() ? "x" : "-")), j.close('}');
  j.close(']');
  j.key("iceAktarmalar").open('{');
  std::map<std::string, std::vector<const Import*>> per;
  for (auto& m : I.imports) per[m.dll].push_back(&m);
  for (auto& [d, v] : per) {
    j.key(d).open('[');
    for (auto* m : v) j.str(m->name);
    j.close(']');
  }
  j.close('}');
  j.key("disaAktarmalar").open('[');
  for (auto& e : I.exports) j.open('{'), j.key("ad").str(e.name), j.key("sira").num(e.ordinal), j.key("adres").adr(e.va), j.close('}');
  j.close(']');
  j.key("siniflar").open('[');
  for (auto& c : classes->classes) {
    j.open('{'), j.key("ad").str(c.name), j.key("boyut").num(c.size), j.key("tabanlar").open('[');
    for (auto& b : c.bases) j.str(b.name);
    j.close(']'), j.key("sanalMetotlar").open('[');
    for (auto& t : c.vtables)
      for (u64 m : t.methods) j.str(P.label(m));
    j.close(']'), j.close('}');
  }
  j.close(']');
  // Fonksiyonlar önem sırasıyla; ilk maxCode tanesinin C kodu da yazılır
  j.key("fonksiyonlar").open('[');
  const auto rank = map->ranking();
  std::vector<std::shared_ptr<const Decompiled>> code(std::min(maxCode, rank.size()));
  parallelFor(code.size(), [&](size_t i) { code[i] = codeOnce(rank[i]); });
  for (size_t i = 0; i < rank.size(); i++) {
    const u32 f = rank[i];
    const FuncInfo& r = map->info[f];
    j.open('{'), j.key("adres").adr(P.funcs[f].va), j.key("ad").str(fname(f)), j.key("tur").str(funcKindName(r.kind)), j.key("gorev").str(r.role), j.key("tahmin").flag(r.guess), j.key("onem").num(std::round(r.score * 10) / 10), j.key("bayt").num(P.funcs[f].bytes);
    if (!r.proto.empty()) j.key("imza").str(r.proto);
    if (!r.steps.empty()) {
      j.key("adimlar").open('[');
      for (auto& s : r.steps) j.str(s.text);
      j.close(']');
    }
    std::set<u32> callees;
    for (auto& e : map->out(f)) callees.insert(e.to);
    if (!callees.empty()) {
      j.key("cagirir").open('[');
      for (u32 c : callees) j.str(fname(c));
      j.close(']');
    }
    if (i < code.size() && code[i]->ok) j.key("kod").str(code[i]->text());
    j.close('}');
  }
  j.close(']');
  j.close('}');
  return std::move(j.s);
}

// ---------------------------------------------------------------- HTML

static const char* const kStyle = R"css(
:root{--bg:#f6f7f9;--card:#fff;--ink:#1c2230;--dim:#626b7f;--line:#dfe3ea;--accent:#2457d6;--ok:#1f8a5b;--note:#2f6fd0;--warn:#a86600;--bad:#c22f3d;--code:#f1f3f7;
--k:#7a3fb0;--t:#0f766e;--n:#a14b00;--s:#1b7a3d;--c:#7b8496;--f:#1d4fc4;--g:#8a4b08}
@media(prefers-color-scheme:dark){:root{--bg:#13161d;--card:#1b1f29;--ink:#dfe4ee;--dim:#949db1;--line:#2c3342;--accent:#7ea2ff;--ok:#4cc38a;--note:#7ab0ff;--warn:#e5a83b;--bad:#ff7580;--code:#161a23;
--k:#c79bf2;--t:#62d0c4;--n:#f0a46b;--s:#86d69b;--c:#79839a;--f:#8fb3ff;--g:#e0b878}}
*{box-sizing:border-box}body{margin:0;background:var(--bg);color:var(--ink);font:15px/1.55 "Segoe UI",system-ui,sans-serif}
main{max-width:1180px;margin:0 auto;padding:28px 20px 80px}
h1{font-size:27px;margin:0 0 4px;overflow-wrap:anywhere}h2{font-size:19px;margin:38px 0 12px}
.dim{color:var(--dim)}.mono,code,pre{font-family:"Cascadia Mono",Consolas,monospace;font-size:13px}
nav{position:sticky;top:0;z-index:2;background:var(--bg);border-bottom:1px solid var(--line);padding:10px 0;margin:18px 0 0;display:flex;flex-wrap:wrap;gap:4px 16px;align-items:center}
nav a{color:var(--accent);text-decoration:none}nav a:hover{text-decoration:underline}
nav input{margin-left:auto;min-width:210px;padding:7px 11px;border:1px solid var(--line);border-radius:8px;background:var(--card);color:var(--ink);font:inherit}
.score{display:flex;gap:18px;align-items:center;margin:20px 0 0;padding:16px 18px;background:var(--card);border:1px solid var(--line);border-radius:12px}
.score b{font-size:34px;line-height:1;font-variant-numeric:tabular-nums}
.bar{flex:1;height:9px;border-radius:9px;background:var(--line);overflow:hidden}.bar i{display:block;height:100%}
.grid{display:grid;grid-template-columns:max-content 1fr;gap:5px 20px;padding:16px 18px;background:var(--card);border:1px solid var(--line);border-radius:12px}
.grid>:nth-child(odd){color:var(--dim)}.grid>:nth-child(even){overflow-wrap:anywhere}
.f{background:var(--card);border:1px solid var(--line);border-left:4px solid var(--dim);border-radius:10px;padding:11px 16px;margin:0 0 9px;overflow-wrap:anywhere}
.f b{font-weight:600}.f .tag{float:right;margin-left:12px;font-size:12.5px;color:var(--dim)}
.f.l1{border-left-color:var(--note)}.f.l2{border-left-color:var(--warn)}.f.l3{border-left-color:var(--bad)}
.at{display:block;margin-top:3px;color:var(--dim)}
.wrap{overflow-x:auto;background:var(--card);border:1px solid var(--line);border-radius:12px}
table{border-collapse:collapse;width:100%}th,td{text-align:left;padding:7px 14px;border-bottom:1px solid var(--line);vertical-align:top}
th{font-weight:600;color:var(--dim);font-size:13px;white-space:nowrap}tr:last-child td{border-bottom:0}td{overflow-wrap:anywhere}td.a{white-space:nowrap}
details{background:var(--card);border:1px solid var(--line);border-radius:10px;margin:0 0 8px}summary{cursor:pointer;padding:10px 16px;overflow-wrap:anywhere}
details>div{padding:0 16px 14px}pre{margin:8px 0 0;padding:12px 14px;background:var(--code);border-radius:8px;overflow:auto;max-height:620px;tab-size:2}
ol{margin:4px 0;padding-left:22px}.k{color:var(--k)}.t{color:var(--t)}.n{color:var(--n)}.s{color:var(--s)}.c{color:var(--c)}pre .f{all:unset;color:var(--f)}.g{color:var(--g)}.l{color:var(--warn)}
.hide{display:none}
@media print{nav{display:none}pre{max-height:none}}
)css";

static const char* const kScript = R"js(
const q=document.getElementById('ara');
q.addEventListener('input',()=>{const w=q.value.toLocaleLowerCase('tr').trim();
for(const e of document.querySelectorAll('tbody tr,div.f,details')){e.classList.toggle('hide',w!==''&&!e.textContent.toLocaleLowerCase('tr').includes(w))}});
)js";

std::string Session::reportHtml() const {
  const Image& I = *img;
  const Program& P = *program;
  std::string s;
  auto fname = [&](u32 f) { return P.functionName(P.funcs[f]); };
  auto where = [&](const std::vector<u64>& at, size_t max = 8) {
    std::string t;
    for (size_t i = 0; i < at.size() && i < max; i++) {
      const int k = P.functionContaining(at[i]);
      t += (i ? ", " : "") + html(k >= 0 ? P.functionName(P.funcs[(size_t)k]) : P.label(at[i])) + std::format(" ({:X})", at[i]);
    }
    if (at.size() > max) t += std::format(" ve {} yer daha", at.size() - max);
    return t;
  };
  auto funcsText = [&](const std::vector<u32>& v, size_t max = 6) {
    std::string t;
    for (size_t i = 0; i < v.size() && i < max; i++) t += (i ? ", " : "") + html(fname(v[i]));
    if (v.size() > max) t += std::format(" ve {} fonksiyon daha", v.size() - max);
    return t;
  };
  auto table = [&](std::initializer_list<const char*> heads) {
    s += "<div class=wrap><table><thead><tr>";
    for (auto* h : heads) s += std::string("<th>") + h + "</th>";
    s += "</tr></thead><tbody>\n";
  };
  auto end = [&] { s += "</tbody></table></div>\n"; };
  auto adr = [&](u64 a) { return std::format("<td class=\"a mono\">{:X}</td>", a); };

  s = "<!doctype html>\n<html lang=tr><head><meta charset=utf-8><meta name=viewport content=\"width=device-width,initial-scale=1\"><title>" + html(I.name) + " raporu</title><style>" + kStyle + "</style></head><body><main>\n";
  s += "<h1>" + html(I.name) + "</h1><div class=dim>" + html(std::format("{} {}, {}, {}", I.x64 ? "64 bit" : "32 bit", I.driver ? "sürücü" : I.dll ? "DLL" : "program", I.subsystemName(), compiler)) + "</div>\n";
  const char* color = attention >= 60 ? "var(--bad)" : attention >= 25 ? "var(--warn)" : "var(--ok)";
  s += std::format("<div class=score><b style=\"color:{}\">{}</b><div style=\"flex:1\"><div class=bar><i style=\"width:{}%;background:{}\"></i></div><div class=dim style=\"margin-top:7px\">Dikkat puanı (0-100). Dosyanın ne kadar yakından incelenmesi gerektiğini gösterir; zararlı olduğunun kanıtı değildir.</div></div></div>\n", color, attention, std::max(attention, 2), color);

  struct Part { const char* id; const char* title; bool on; };
  const bool hidden = !secrets->strings.empty() || !secrets->hashes.empty() || !secrets->files.empty();
  const Part parts[] = {{"ozet", "Dosya", true}, {"bulgular", "Bulgular", true}, {"yetenekler", "Yetenekler", !capabilities.empty()}, {"fonksiyonlar", "Fonksiyonlar", true}, {"izler", "İzler", !indicators.empty()}, {"gizli", "Gizli metinler", hidden}, {"sifreleme", "Şifreleme", !crypto.empty()},
                        {"numaralar", "Analiz karşıtı", !tricks.empty()}, {"siniflar", "Sınıflar", !classes->classes.empty()}, {"bolumler", "Bölümler", true}, {"api", "API'ler", !I.imports.empty()}, {"disa", "Dışa aktarılanlar", !I.exports.empty()}, {"kaynaklar", "Kaynaklar", !I.resources.empty()}};
  s += "<nav>";
  for (auto& p : parts)
    if (p.on) s += std::string("<a href=\"#") + p.id + "\">" + p.title + "</a>";
  s += "<input id=ara type=search placeholder=\"Raporda ara\" aria-label=\"Raporda ara\"></nav>\n";

  s += "<h2 id=ozet>Dosya</h2><div class=grid>";
  auto row = [&](const char* k, const std::string& v, bool mono = false) {
    if (!v.empty()) s += std::string("<span>") + k + "</span><span" + (mono ? " class=mono" : "") + ">" + html(v) + "</span>";
  };
  row("Boyut", sizeText(I.file.size())), row("SHA-256", I.sha256, true), row("SHA-1", I.sha1, true), row("MD5", I.md5, true), row("imphash", I.imphash, true);
  row("Derleme tarihi", I.buildDate()), row("Derleyici", compiler), row("Nesne dosyaları", I.objectSummary()), row("Paketleyici", packer);
  for (auto& h : rules.hits)
    if (ruleShown(h)) s += "<span>" + html(ruleTypeName(h.type)) + "</span><span>" + html(h.text() + (h.guess ? " (tahmin)" : "")) + "</span>";
  for (auto& [k, v] : P.build->facts) s += "<span>" + html(k) + "</span><span>" + html(v) + "</span>";
  std::string packs;
  for (auto& p : P.build->packages) packs += (packs.empty() ? "" : ", ") + p;
  row("Paketler", packs);
  row("Sayısal imza", signature.valid ? "Geçerli" + (signature.signer.empty() ? "" : ": " + signature.signer) : signature.present ? "Geçersiz: " + signature.detail : "Yok");
  row("Giriş noktası", std::format("{:X}", I.entry()), true), row("PDB yolu", I.pdbPath, true);
  for (auto& [k, v] : I.version) s += "<span>" + html(k) + "</span><span>" + html(v) + "</span>";
  row("Fonksiyon", std::format("{} ({} kitaplık)", P.funcs.size(), std::count_if(P.funcs.begin(), P.funcs.end(), [](auto& f) { return f.library; })));
  row("Analiz süresi", std::format("{:.1f} saniye", seconds));
  s += "</div>\n<h2 id=bulgular>Bulgular</h2>\n";
  for (auto& f : findings) {
    s += std::format("<div class=\"f l{}\"><span class=tag>{} · {}</span><b>{}</b>", (int)f.level, html(f.group), findingLevelName(f.level), html(f.title));
    if (!f.detail.empty()) s += "<div>" + html(f.detail) + "</div>";
    if (!f.at.empty()) s += "<span class=\"at mono\">" + where(f.at) + "</span>";
    s += "</div>\n";
  }
  if (!capabilities.empty()) {
    s += "<h2 id=yetenekler>Yetenekler</h2>";
    table({"Konu", "Kullandığı API'ler", "Fonksiyonlar"});
    for (auto& c : capabilities) {
      std::string a;
      for (size_t i = 0; i < c.apis.size() && i < 14; i++) a += (i ? ", " : "") + c.apis[i];
      if (c.apis.size() > 14) a += std::format(" ve {} API daha", c.apis.size() - 14);
      std::vector<u32> v;
      for (auto& [f, n] : c.funcs) v.push_back(f);
      s += "<tr><td>" + html(c.tag->title) + "</td><td class=mono>" + html(a) + "</td><td class=mono>" + funcsText(v) + "</td></tr>\n";
    }
    end();
  }
  // Fonksiyonlar: en önemlileri kodlarıyla
  {
    s += "<h2 id=fonksiyonlar>Önemli fonksiyonlar</h2><p class=dim>Önem sırasıyla. Başlığa tıklayınca adımları ve C kodu açılır.</p>\n";
    const auto rank = map->ranking();
    std::vector<u32> top;
    for (u32 f : rank)
      if (map->info[f].kind != FuncKind::Library && map->info[f].kind != FuncKind::Startup && !P.funcs[f].library && top.size() < 60) top.push_back(f);
    std::vector<std::shared_ptr<const Decompiled>> code(top.size());
    parallelFor(top.size(), [&](size_t i) { code[i] = codeOnce(top[i]); });
    for (size_t i = 0; i < top.size(); i++) {
      const u32 f = top[i];
      const FuncInfo& r = map->info[f];
      s += "<details><summary><span class=mono>" + html(fname(f)) + "</span> <span class=dim>" + std::format("{:X}", P.funcs[f].va) + "</span><br>" + html((r.guess ? "Tahmin: " : "") + r.role) + "</summary><div>";
      if (r.steps.size() > 1) {
        s += "<ol>";
        for (size_t k = 0; k < r.steps.size() && k < 40; k++) s += "<li>" + html(r.steps[k].text) + "</li>";
        s += "</ol>";
      }
      if (code[i]->ok) s += "<pre>" + codeHtml(*code[i], 400) + "</pre>";
      s += "</div></details>\n";
    }
  }
  if (!indicators.empty()) {
    s += "<h2 id=izler>Metinlerdeki izler</h2>";
    table({"Tür", "Metin", "Kullanan"});
    for (size_t i = 0; i < indicators.size() && i < 1500; i++) s += "<tr><td>" + html(indicators[i].kind) + "</td><td class=mono>" + html(indicators[i].text) + "</td><td class=mono>" + funcsText(indicators[i].funcs, 3) + "</td></tr>\n";
    end();
  }
  if (hidden) {
    s += "<h2 id=gizli>Gizli metinler</h2>";
    table({"Adres", "Metin", "Nasıl gizlenmiş", "Fonksiyon"});
    for (auto& h : secrets->strings) {
      const int k = P.functionContaining(h.func ? h.func : h.at);
      s += "<tr>" + adr(h.at) + "<td class=mono>" + html(h.text) + "</td><td>" + html(std::string(h.weak ? "belki: " : "") + hiddenKindName(h.kind) + (h.key.empty() ? "" : ", anahtar " + h.key)) + "</td><td class=mono>" + (k < 0 ? "" : html(fname((u32)k))) + "</td></tr>\n";
    }
    for (auto& h : secrets->hashes) s += "<tr>" + adr(h.at) + "<td class=mono>" + html(h.name) + "</td><td>" + html("API özeti: " + h.algorithm) + "</td><td class=mono>" + where({h.at}) + "</td></tr>\n";
    for (auto& f : secrets->files) s += "<tr>" + adr(f.va) + "<td>" + html(std::format("Gömülü program, {}", sizeText(f.data.size()))) + "</td><td>" + html(f.key.empty() ? "açık" : "anahtar " + f.key) + "</td><td></td></tr>\n";
    end();
  }
  if (!crypto.empty()) {
    s += "<h2 id=sifreleme>Şifreleme ve özet algoritmaları</h2>";
    table({"Adres", "Algoritma", "Nereden anlaşıldı", "Kullanan"});
    for (auto& c : crypto) s += "<tr>" + adr(c.va) + "<td>" + html(c.name) + "</td><td>" + html((c.weak ? "belki: " : "") + c.what) + "</td><td class=mono>" + funcsText(c.funcs) + "</td></tr>\n";
    end();
  }
  if (!tricks.empty()) {
    s += "<h2 id=numaralar>İncelemeyi zorlaştıran numaralar</h2>";
    table({"Adres", "Ne yapıyor", "Nasıl", "Fonksiyon"});
    for (auto& t : tricks) s += "<tr>" + adr(t.at) + "<td>" + html(t.title) + "</td><td>" + html(t.detail) + "</td><td class=mono>" + (t.func ? where({t.func}) : "") + "</td></tr>\n";
    end();
  }
  if (!classes->classes.empty()) {
    s += "<h2 id=siniflar>C++ sınıfları</h2>";
    table({"Sınıf", "Tabanları", "Boyut", "Sanal metot"});
    for (size_t i = 0; i < classes->classes.size() && i < 1000; i++) {
      auto& c = classes->classes[i];
      std::string b;
      size_t m = 0;
      for (auto& x : c.bases) b += (b.empty() ? "" : ", ") + x.name;
      for (auto& t : c.vtables) m += t.methods.size();
      s += "<tr><td class=mono>" + html(c.name) + "</td><td class=mono>" + html(b) + "</td><td>" + (c.size ? std::to_string(c.size) : "") + "</td><td>" + std::to_string(m) + "</td></tr>\n";
    }
    end();
  }
  s += "<h2 id=bolumler>Bölümler</h2>";
  table({"Ad", "Adres", "Bellekte", "Dosyada", "Entropi", "İzinler"});
  for (auto& c : I.sections) s += "<tr><td class=mono>" + html(c.name) + "</td>" + adr(I.base + c.rva) + std::format("<td>{}</td><td>{}</td><td>{:.2f}</td><td>{}{}{}</td></tr>\n", sizeText(c.vsize), sizeText(c.rawSize), c.entropy, c.read() ? "okunur" : "", c.write() ? ", yazılır" : "", c.exec() ? ", çalıştırılır" : "");
  end();
  if (!I.imports.empty()) {
    s += "<h2 id=api>İçe aktarılan API'ler</h2>";
    table({"DLL", "Fonksiyonlar"});
    std::map<std::string, std::string> per;
    for (auto& m : I.imports) per[m.dll] += (per[m.dll].empty() ? "" : ", ") + demangle(m.name);
    for (auto& [d, v] : per) s += "<tr><td class=mono>" + html(d) + "</td><td class=mono>" + html(v) + "</td></tr>\n";
    end();
  }
  if (!I.exports.empty()) {
    s += "<h2 id=disa>Dışa aktarılan fonksiyonlar</h2>";
    table({"Adres", "Ad", "Sıra", "Görevi"});
    for (size_t i = 0; i < I.exports.size() && i < 3000; i++) {
      auto& e = I.exports[i];
      const int k = P.functionIndex(e.va);
      s += "<tr>" + adr(e.va) + "<td class=mono>" + html(e.name.empty() ? "(adsız)" : e.name) + "</td><td>" + std::to_string(e.ordinal) + "</td><td>" + (e.forwarder.empty() ? k < 0 ? "" : html(map->info[(size_t)k].role) : "yönlendirme: " + html(e.forwarder)) + "</td></tr>\n";
    }
    end();
  }
  if (!I.resources.empty()) {
    s += "<h2 id=kaynaklar>Kaynaklar</h2>";
    std::unordered_map<i32, std::string> users;
    for (auto& u : resourceUses) {
      std::string& t = users[u.index];
      const std::string n = P.functionName(P.funcs[u.func]);
      if (t.find(n) == t.npos && t.size() < 300) t += (t.empty() ? "" : ", ") + n;
    }
    table({"Tür", "Ad", "Boyut", "Entropi", "Kullanan"});
    for (size_t i = 0; i < I.resources.size() && i < 1000; i++) s += "<tr><td>" + html(I.resources[i].type) + "</td><td>" + html(I.resources[i].name) + std::format("</td><td>{}</td><td>{:.2f}</td><td class=mono>{}</td></tr>\n", sizeText(I.resources[i].size), I.resources[i].entropy, html(users[(i32)i]));
    end();
  }
  s += std::string("</main><script>") + kScript + "</script></body></html>\n";
  return s;
}

// ---------------------------------------------------------------- kod ve döküm

// Aynı dosyada toplanan her fonksiyonun yerel S1, S2... yapılarını kendi adresiyle ayırır
static std::string scopeAnonStructs(const std::string& code, u64 va) {
  std::set<std::string> anon;
  for (size_t pos = code.find("struct S"); pos != std::string::npos; pos = code.find("struct S", pos + 8)) {
    if (pos && (std::isalnum((u8)code[pos - 1]) || code[pos - 1] == '_')) continue;
    size_t j = pos + 8;
    while (j < code.size() && std::isdigit((u8)code[j])) j++;
    if (j > pos + 8 && j + 1 < code.size() && code[j] == ' ' && code[j + 1] == '{') anon.insert(code.substr(pos + 7, j - (pos + 7)));
  }
  if (anon.empty()) return code;
  const std::string suf = std::format("_{:X}", va);
  std::string out;
  out.reserve(code.size() + anon.size() * 32);
  auto idch = [](char c) { return std::isalnum((u8)c) || c == '_'; };
  bool inStr = false, inChr = false, inLine = false;
  for (size_t i = 0; i < code.size();) {
    const char c = code[i];
    if (inLine) { out += c; if (c == '\n') inLine = false; i++; continue; }
    if (inStr) { out += c; if (c == '\\' && i + 1 < code.size()) out += code[++i]; else if (c == '"') inStr = false; i++; continue; }
    if (inChr) { out += c; if (c == '\\' && i + 1 < code.size()) out += code[++i]; else if (c == '\'') inChr = false; i++; continue; }
    if (c == '/' && i + 1 < code.size() && code[i + 1] == '/') { inLine = true; out += "//"; i += 2; continue; }
    if (c == '"') { inStr = true; out += c; i++; continue; }
    if (c == '\'') { inChr = true; out += c; i++; continue; }
    if (c == 'S' && (!i || !idch(code[i - 1]))) {
      size_t j = i + 1;
      while (j < code.size() && std::isdigit((u8)code[j])) j++;
      if (j > i + 1 && (j == code.size() || !idch(code[j]))) {
        const std::string tok = code.substr(i, j - i);
        if (anon.count(tok)) { out += tok, out += suf, i = j; continue; }
      }
    }
    out += c;
    i++;
  }
  return out;
}

std::string Session::allCode(bool library, const Program::Progress& progress, const std::atomic<bool>* cancel) const {
  const Program& P = *program;
  std::vector<std::string> part(P.funcs.size());
  std::atomic<size_t> done = 0;
  std::mutex mx;
  parallelFor(P.funcs.size(), [&](size_t i) {
    if (cancel && *cancel) return;
    const Function& f = P.funcs[i];
    if (!f.thunk && (library || (!f.library && map->info[i].kind != FuncKind::Library)) && !(f.ehOwner && f.ehKind != EhBlock::Filter)) {  // istisna blokları sahiplerinin ardından yazılır
      const auto d = codeOnce((u32)i);
      const FuncInfo& r = map->info[i];
      part[i] = std::format("// {:X}  {}\n", f.va, r.role.empty() ? P.functionName(f) : r.role) + (d->ok ? scopeAnonStructs(d->text(), f.va) : "// " + P.functionName(f) + ": " + d->error + "\n") + "\n";
      for (u32 k : P.ehBodies(f.va))
        if (const auto b = codeOnce(k); b->ok) part[i] += scopeAnonStructs(b->text(), P.funcs[k].va) + "\n";
    }
    if (const size_t n = ++done; progress && n % 64 == 0) {
      std::lock_guard g(mx);
      progress((float)n / (float)P.funcs.size(), std::format("C kodu yazılıyor ({} / {})", n, P.funcs.size()));
    }
  });
  std::string s = "// " + img->name + "\n// SHA-256: " + img->sha256 + "\n// Neşter'in ürettiği C kodu. Adlar ve tipler çıkarımdır, özgün kaynakla aynı değildir.\n\n";
  size_t n = s.size();
  for (auto& t : part) n += t.size();
  s.reserve(n);
  for (auto& t : part) s += t, t = {};
  return s;
}

std::string Session::listing() const {
  const Listing l(*program);
  // Parçalar halinde, koşut: satır üretimi bağımsız
  const size_t step = 4096, n = l.size();
  std::vector<std::string> part(n / step + 1);
  const Program& P = *program;
  std::vector<std::unique_ptr<Listing>> own;  // her iş parçacığı kendi önbelleğiyle çalışsın diye
  std::mutex mx;
  std::vector<Listing*> idle;
  parallelFor(part.size(), [&](size_t c) {
    Listing* q = nullptr;
    {
      std::lock_guard g(mx);
      if (!idle.empty()) q = idle.back(), idle.pop_back();
    }
    if (!q) {
      auto fresh = std::make_unique<Listing>(P);
      q = fresh.get();
      std::lock_guard g(mx);
      own.push_back(std::move(fresh));
    }
    std::string& s = part[c];
    for (size_t i = c * step; i < std::min(n, (c + 1) * step); i++) {
      const ListLine r = q->line(i);
      if (r.text.empty()) { s += '\n'; continue; }
      if (r.kind == ListLine::Code) {
        std::string b;
        const u8* p = P.img->at(r.va, r.size);
        for (u32 k = 0; p && k < r.size && k < 8; k++) b += std::format("{:02X}", p[k]);
        if (r.size > 8) b += "+";
        s += std::format("{:X}  {:<18}  {}\n", r.va, b, r.text);
      } else if (r.kind == ListLine::Data) {
        s += std::format("{:X}  {:<18}  {}\n", r.va, "", r.text);
      } else {
        s += r.text + "\n";
      }
    }
    std::lock_guard g(mx);
    idle.push_back(q);
  });
  std::string s = "; " + img->name + "\n; SHA-256: " + img->sha256 + "\n\n";
  size_t total = s.size();
  for (auto& t : part) total += t.size();
  s.reserve(total);
  for (auto& t : part) s += t, t = {};
  return s;
}

std::string Session::assembly() const {
  const Program& P = *program;
  std::vector<std::string> part(P.funcs.size());
  parallelFor(P.funcs.size(), [&](size_t i) {
    const Function& f = P.funcs[i];
    std::string& s = part[i];
    const std::string name = P.functionName(f);
    s = std::format("\n; {} bayt{}\n{} proc\n", f.bytes, map->info[i].role.empty() ? "" : ". " + map->info[i].role, name);
    std::vector<const Block*> bl;
    for (auto& b : f.blocks) bl.push_back(&b);
    std::sort(bl.begin(), bl.end(), [](auto* a, auto* b) { return a->start < b->start; });
    std::vector<AsmToken> t;
    Insn in;
    for (auto* b : bl) {
      if (b->start != f.va && !b->pred.empty()) s += P.label(b->start) + ":\n";
      for (u64 a = b->start; a < b->end && P.decode(a, in); a = in.next()) s += "    " + formatTokens(P, in, t) + "\n";
    }
    s += name + " endp\n";
  });
  std::string s = "; " + img->name + (img->x64 ? "  (x64)\n" : "  (x86)\n");
  for (auto& t : part) s += t, t = {};
  return s;
}

std::string Session::symbolMap() const {
  const Program& P = *program;
  std::map<u64, std::string> m;
  for (auto& f : P.funcs) m[f.va] = P.functionName(f);
  for (auto& x : P.xrefs)
    if (!m.count(x.to))
      if (std::string n = P.symbol(x.to); !n.empty()) m[x.to] = std::move(n);
  for (auto& i : img->imports) m[i.iat] = "__imp_" + demangle(i.name);
  for (auto& e : img->exports)
    if (!e.name.empty()) m.try_emplace(e.va, demangle(e.name));
  std::string s = std::format(" {}\n\n Yükleme adresi {:X}\n\n  Bölüm:Uzaklık       Adres             Ad\n\n", img->name, img->base);
  for (auto& [va, n] : m) {
    size_t k = 0;
    while (k < img->sections.size() && &img->sections[k] != img->sectionAt(va)) k++;
    const bool in = k < img->sections.size();
    s += std::format(" {:04X}:{:08X}       {:016X}  {}\n", in ? k + 1 : 0, in ? va - img->base - img->sections[k].rva : va - img->base, va, n);
  }
  if (img->entryRva) s += std::format("\n Giriş noktası {:X}\n", img->entry());
  return s;
}

std::vector<std::wstring> Session::exportAll(const std::wstring& dir, std::string& err, const Program::Progress& progress, const std::atomic<bool>* cancel) const {
  std::vector<std::wstring> r;
  const Program& P = *program;
  const int rc = SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
  if (rc != ERROR_SUCCESS && rc != ERROR_ALREADY_EXISTS && rc != ERROR_FILE_EXISTS) {
    err = std::format("Klasör oluşturulamadı (Windows hata kodu {}): {}", rc, toUtf8(dir));
    return r;
  }
  auto stopped = [&] { return cancel && *cancel; };
  auto say = [&](float f, const char* t) {
    if (progress) progress(f, t);
  };
  auto put = [&](const wchar_t* name, const std::string& data) {
    if (stopped() || !err.empty()) return;
    if (writeFile(dir + L"\\" + name, data)) r.push_back(name);
    else err = std::format("Yazılamadı (Windows hata kodu {}): {}", GetLastError(), toUtf8(dir + L"\\" + name));
  };
  // Türkçe Windows'ta tablolar noktalı virgülle ayrılır; baştaki işaret dosyanın UTF-8 olduğunu söyler
  const std::string bom = "\xEF\xBB\xBF";
  say(0.0f, "Rapor yazılıyor");
  put(L"rapor.html", reportHtml());
  say(0.1f, "Rapor yazılıyor (JSON)");
  put(L"rapor.json", reportJson());
  say(0.2f, "C kodu yazılıyor");
  if (!stopped()) put(L"kod.c", bom + allCode(false, progress ? Program::Progress([&](float f, const std::string& t) { progress(0.2f + 0.4f * f, t); }) : Program::Progress(), cancel));
  say(0.6f, "Komut dökümü yazılıyor");
  if (!stopped()) put(L"dokum.lst", bom + listing());
  say(0.8f, "Komut dökümü yazılıyor (asm)");
  if (!stopped()) put(L"kod.asm", bom + assembly());
  say(0.9f, "Tablolar yazılıyor");
  put(L"adlar.map", symbolMap());
  {
    std::string s = bom + "Adres;Ad;Tür;Bayt;Önem;Görevi\r\n";
    for (size_t i = 0; i < P.funcs.size(); i++) {
      const FuncInfo& f = map->info[i];
      s += std::format("{:X};{};{};{};{:.0f};{}\r\n", P.funcs[i].va, cell(P.functionName(P.funcs[i])), cell(funcKindName(f.kind)), P.funcs[i].bytes, f.score, cell(f.role));
    }
    put(L"fonksiyonlar.csv", s);
  }
  {
    std::string s = bom + "Adres;Tür;Metin\r\n";
    for (auto& t : P.strings) s += std::format("{:X};{};{}\r\n", t.va, t.wide ? "UTF-16" : "UTF-8", cell(t.text));
    for (auto& h : secrets->strings) s += std::format("{:X};{};{}\r\n", h.at, cell(std::string("gizli: ") + hiddenKindName(h.kind)), cell(h.text));
    put(L"metinler.csv", s);
  }
  {
    std::string s = bom + "Adres;DLL;Ad;Kaç yerden\r\n";
    for (auto& m : img->imports) s += std::format("{:X};{};{};{}\r\n", m.iat, cell(m.dll), cell(demangle(m.name)), P.xrefsTo(m.iat).size());
    put(L"apiler.csv", s);
  }
  if (stopped() && err.empty()) err = "Dışa aktarma durduruldu";
  if (progress) progress(1, "Bitti");
  return r;
}

}  // namespace nester
