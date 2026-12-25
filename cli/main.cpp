// Neşter - komut satırı
#include <windows.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <memory>
#include <mutex>

#include "nester/classes.h"
#include "nester/decompiler.h"
#include "nester/toolchain.h"
#include "nester/diff.h"
#include "nester/emu.h"
#include "nester/engine.h"
#include "nester/map.h"
#include "nester/program.h"
#include "nester/script.h"
#include "nester/secrets.h"
#include "nester/session.h"
#include "nester/unpack.h"

using namespace nester;

// NESTER_SURE tanımlıysa analizin aşamaları başladıkları anla birlikte hata çıkışına yazılır
static Program::Progress stages() {
  if (!_wgetenv(L"NESTER_SURE")) return {};
  struct Clock {
    std::mutex m;
    std::string last;
    std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();
  };
  return [c = std::make_shared<Clock>()](float, const std::string& t) {
    const std::string n = t.substr(0, t.find_first_of("0123456789:"));
    std::lock_guard l(c->m);
    if (n == c->last) return;
    c->last = n;
    fprintf(stderr, "%8.2f sn  %s\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - c->t0).count(), n.c_str());
  };
}

int mcpMain(int argc, wchar_t** argv);  // mcp.cpp

int wmain(int argc, wchar_t** argv) {
  if (argc > 1 && !wcscmp(argv[1], L"mcp")) return mcpMain(argc, argv);
  SetConsoleOutputCP(CP_UTF8);
  if (argc < 2) {
    printf("Kullanim: nester-cli <dosya> [komut]\n          nester-cli -64|-32[@ADRES] <ham kod> [komut]\n          nester-cli mcp [dosya]   (yapay zeka baglantisi)\n");
    return 1;
  }
  // Ham kod: nester-cli -64 DOSYA ..., nester-cli -32@401000 DOSYA ...
  std::optional<Image::RawCode> as;
  if (!wcsncmp(argv[1], L"-64", 3) || !wcsncmp(argv[1], L"-32", 3)) {
    as = Image::RawCode{argv[1][1] == L'6'};
    if (argv[1][3] == L'@') as->at = wcstoull(argv[1] + 4, nullptr, 16);
    argc--, argv++;
    if (argc < 2) return printf("HATA: dosya yazilmamis\n"), 1;
  }
  const Image::RawCode* raw = as ? &*as : nullptr;
  auto t0 = std::chrono::steady_clock::now();
  auto ms = [&] { return (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count(); };
  std::string err;
  auto img = Session::image(argv[1], err, raw);
  if (!img) {
    printf("HATA: %s\n", err.c_str());
    return 1;
  }
  printf("%s | %s | %s | %s\n", img->name.c_str(), img->x64 ? "x64" : "x86", img->subsystemName().c_str(), img->compilerGuess().c_str());
  printf("bolum %zu, import %zu, export %zu, reloc %zu, pdata %zu, kaynak %zu, tls %zu, rich %zu, uyari %zu  [%lld ms]\n", img->sections.size(), img->imports.size(),
         img->exports.size(), img->relocs.size(), img->unwind.size(), img->resources.size(), img->tlsCallbacks.size(), img->rich.size(), img->warnings.size(), ms());
  printf("imphash %s\n", img->imphash.c_str());
  if (argc > 2 && !wcscmp(argv[2], L"kurallar")) {  // yalnız Detect It Easy kuralları; analiz yapılmaz
    const RuleRun r = runRules(*img);
    if (!r.err.empty()) return printf("HATA: %s\n", r.err.c_str()), 1;
    printf("%s%zu kural, %zu hata, %.2f sn\n", rulesText(r).c_str(), r.rules, r.errors.size(), r.seconds);
    for (auto& e : r.errors) printf("  ! %s\n", e.c_str());
    return 0;
  }
  // Yamalı kopya: yama ÇIKTI ADRES KOMUT [ADRES KOMUT ...]
  // KOMUT: "mov eax, 1; ret" ya da :nop :ters :atla :atlama :don :don=1
  if (argc > 5 && !wcscmp(argv[2], L"yama")) {
    auto p = Program::analyze(img);
    Patches list;
    for (int k = 4; k + 1 < argc; k += 2) {
      u64 va = 0;
      const std::string at = toUtf8(argv[k]), what = toUtf8(argv[k + 1]);
      if (!p->find(at, va)) return printf("HATA: adres bulunamadi: %s\n", at.c_str()), 1;
      const PatchPlan r = planText(*p, va, what);
      if (!r.ok() || !addPatch(*img, list, r.va, r.bytes, err)) return printf("HATA: %llX: %s\n", va, r.err.empty() ? err.c_str() : r.err.c_str()), 1;
      printf("%llX  %s  ->", va, editableText(*p, va).c_str());
      for (u8 b : r.bytes) printf(" %02X", b);
      printf("\n");
      for (auto& n : r.notes) printf("    %s\n", n.c_str());
    }
    size_t closed = 0;
    const auto out = patchedFile(*img, list, &closed);
    if (!patchedImage(*img, list, err)) return printf("HATA: %s\n", err.c_str()), 1;
    if (!writeFile(argv[3], {(const char*)out.data(), out.size()})) return printf("HATA: yazilamadi\n"), 1;
    printf("yazildi: %zu yama, kapatilan adres kaydi %zu\n", list.size(), closed);
    return 0;
  }
  if (argc > 2 && !wcscmp(argv[2], L"ac")) {  // paketi aç: ac [çıktı]
    const Unpacked u = unpack(*img);
    static const char* states[] = {"paketli degil", "acildi", "kismen acildi", "acilamadi"};
    printf("%s: giris %llX, %llu komut, %llu API, %.2f sn\n", states[(int)u.state], u.oep, u.insns, u.apis, u.seconds);
    if (!u.why.empty()) printf("neden: %s\n", u.why.c_str());
    for (auto& n : u.notes) printf("  %s\n", n.c_str());
    if (!u.img) return u.state == Unpacked::State::Plain ? 0 : 1;
    std::wstring out = argc > 3 ? std::wstring(argv[3]) : std::wstring(argv[1]);
    if (argc <= 3) {
      const size_t dot = out.find_last_of(L'.'), slash = out.find_last_of(L"\\/");
      out.insert(dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash) ? dot : out.size(), L"_acik");
    }
    if (!writeFile(out, {(const char*)u.img->file.data(), u.img->file.size()})) return printf("HATA: yazilamadi\n"), 1;
    printf("yazildi: %s (%zu bayt)\n", toUtf8(out).c_str(), u.img->file.size());
    return 0;
  }
  // Betik: komutlar (bkz. yardim), aralarında değişken, koşul ve döngü (yardim betik); notlara yazmaz.
  // betik DOSYA [DEĞER...] ya da betik - (standart giriş)
  if (argc > 3 && !wcscmp(argv[2], L"betik")) {
    std::vector<u8> d;
    std::string text;
    if (!wcscmp(argv[3], L"-")) {
      char buf[4096];
      while (const size_t n = fread(buf, 1, sizeof buf, stdin)) text.append(buf, n);
    } else if (readFile(argv[3], d, err)) {
      text.assign((const char*)d.data(), d.size());
    } else {
      return printf("HATA: %s\n", err.c_str()), 1;
    }
    auto s = Session::open(std::wstring(argv[1]), err, stages(), nullptr, raw);  // dosya açılışı: paketliyse önce açılır
    if (!s) return printf("HATA: %s\n", err.c_str()), 1;
    ScriptHost h;
    h.echo = !isScript(text);  // alt alta komutlarda hangi çıktı hangisinin, belli olsun
    for (int i = 4; i < argc; i++) h.args.push_back(toUtf8(argv[i]));
    // Yama ya da düzeltmeden sonra yeni hâli incelenir, adlar ve çalışan program devralınır
    auto fresh = [&](std::string& e) {
      if (!s->stale()) return true;
      if (auto n = s->renewed(e)) return s = std::move(n), true;
      return s->rejectPatches(), e = "yama uygulanamadı: " + e, false;
    };
    h.session = [&](std::string& e) { return fresh(e), std::shared_ptr<Session>(std::shared_ptr<void>(), s.get()); };
    h.print = [](const std::string& t) { fwrite(t.data(), 1, t.size(), stdout); };
    h.file = [](const std::wstring&, bool, std::string&) { return true; };
    h.command = [&](const std::string& ln, std::string& out, bool&) {
      const bool wait = Session::worksStale(ln);  // arka arkaya düzeltmeler tek seferde işlenir
      std::string e;
      if (!wait && !fresh(e)) return out = e, false;
      const bool ok = s->command(ln, out);
      return (wait || fresh(e)) && ok || (out += e, false);
    };
    const ScriptResult r = runScript(text, h);
    if (!r.error.empty()) return printf("HATA: %s\n", r.error.c_str()), 1;
    return r.code.value_or(r.bad ? 1 : 0);
  }
  // karsilastir DOSYA2 [hepsi | FONKSİYON [asm]]
  if (argc > 3 && !wcscmp(argv[2], L"karsilastir")) {
    auto other = Session::image(argv[3], err, raw);
    if (!other) return printf("HATA: %s\n", err.c_str()), 1;
    const bool every = argc > 4 && !wcscmp(argv[4], L"hepsi");
    if (argc < 5 || every) {
      auto a = Program::analyze(img), b = Program::analyze(other);
      const auto t1 = ms();
      const ProgramDiff d = compare(*a, *b);
      printf("ayni %zu, degisen %zu, yalniz birincide %zu, yalniz ikincide %zu; metin -%zu +%zu, api -%zu +%zu  [%lld ms]\n", d.equal, d.changed, d.onlyA, d.onlyB, d.stringsA.size(), d.stringsB.size(), d.importsA.size(), d.importsB.size(), ms() - t1);
      for (auto& f : d.funcs)
        if (every && f.a >= 0 && f.b >= 0) printf("= %llX %llX %.3f %s\n", a->funcs[(size_t)f.a].va, b->funcs[(size_t)f.b].va, f.same, matchHowName(f.how));
        else if (!every && f.same < 1) printf("  %3.0f%%  %-40s %-40s %s\n", std::floor(f.same * 100), f.a < 0 ? "-" : a->functionName(a->funcs[(size_t)f.a]).c_str(), f.b < 0 ? "-" : b->functionName(b->funcs[(size_t)f.b]).c_str(), matchHowName(f.how));
      return 0;
    }
    auto a = Session::open(img, err), b = Session::open(other, err);
    if (!a || !b) return printf("HATA: %s\n", err.c_str()), 1;
    const ProgramDiff d = compare(*a->program, *b->program);
    u64 va = 0;
    if (!a->program->find(toUtf8(argv[4]), va) || a->program->functionContaining(va) < 0) return printf("fonksiyon yok\n"), 1;
    const int f = a->program->functionContaining(va);
    const CodeDiff c = diffCode(d, *a, *b, f, d.toB[(size_t)f], argc > 5);
    for (auto& r : c.rows) {
      if (r.a >= 0 && r.b >= 0 && !r.changed) printf("   %s\n", c.a[(size_t)r.a].text.c_str());
      if (r.a >= 0 && (r.changed || r.b < 0)) printf(" - %s\n", c.a[(size_t)r.a].text.c_str());
      if (r.b >= 0 && (r.changed || r.a < 0)) printf(" + %s\n", c.b[(size_t)r.b].text.c_str());
    }
    return 0;
  }
  // Tam analiz gerektiren komutlar: rapor | disari KLASÖR | ara METİN [kod] | bulgular
  if (argc > 2 && (!wcscmp(argv[2], L"rapor") || !wcscmp(argv[2], L"disari") || !wcscmp(argv[2], L"ara") || !wcscmp(argv[2], L"bulgular"))) {
    const std::wstring cmd = argv[2];
    auto s = Session::open(img, err, stages());
    if (!s) return printf("HATA: %s\n", err.c_str()), 1;
    printf("analiz %.2f sn, dikkat %d, %zu bulgu\n", s->seconds, s->attention, s->findings.size());
    if (cmd == L"rapor") {
      const std::wstring out = argc > 3 ? argv[3] : L"rapor.html";
      const bool json = out.size() > 5 && out.substr(out.size() - 5) == L".json";
      if (!writeFile(out, json ? s->reportJson() : s->reportHtml())) return printf("HATA: yazilamadi\n"), 1;
      printf("yazildi: %s\n", toUtf8(out).c_str());
      return 0;
    }
    if (cmd == L"disari") {
      if (argc < 4) return printf("klasor gerekli\n"), 1;
      const auto t1 = ms();
      for (auto& f : s->exportAll(argv[3], err)) printf("  %s\n", toUtf8(f).c_str());
      if (!err.empty()) return printf("HATA: %s\n", err.c_str()), 1;
      printf("disa aktarma %lld ms\n", ms() - t1);
      return 0;
    }
    if (cmd == L"ara") {
      if (argc < 4) return printf("aranacak metin gerekli\n"), 1;
      SearchOptions o;
      o.code = argc > 4 && !wcscmp(argv[4], L"kod");
      const auto hits = s->search(toUtf8(argv[3]), o);
      for (size_t i = 0; i < hits.size() && i < 60; i++) printf("  %llX %s: %s\n", hits[i].va, searchKindName(hits[i].kind), hits[i].text.substr(0, 160).c_str());
      printf("%zu sonuc\n", hits.size());
      return 0;
    }
    for (auto& f : s->findings) {
      printf("[%s] %s: %s\n", findingLevelName(f.level), f.group.c_str(), f.title.c_str());
      if (!f.detail.empty()) printf("      %s\n", f.detail.c_str());
    }
    for (auto& c : s->crypto) printf("  sifreleme %llX %s: %s%s, %zu fonksiyon\n", c.va, c.name.c_str(), c.weak ? "belki " : "", c.what.c_str(), c.funcs.size());
    for (auto& t : s->tricks) printf("  numara %llX %s%s: %s (%s)\n", t.at, t.weak ? "belki " : "", trickKindName(t.kind), t.title.c_str(), t.detail.c_str());
    return 0;
  }
  if (argc > 3 && (!wcscmp(argv[2], L"c") || !wcscmp(argv[2], L"ir") || !wcscmp(argv[2], L"derle")) && packed(*img)) {  // dosya açılışındaki gibi: paketliyse önce açılır
    const Unpacked u = unpack(*img);
    printf("paket: giris %llX, %.2f sn%s%s\n", u.oep, u.seconds, u.why.empty() ? "" : ", ", u.why.c_str());
    if (u.img) img = u.img;
  }
  auto p = Program::analyze(img);
  if (const BuildInfo& b = *p->build; !b.compiler.empty()) {
    printf("derleyici %s", b.compiler.c_str());
    for (auto& [k, v] : b.facts) printf(", %s %s", k.c_str(), v.c_str());
    if (!b.packages.empty()) printf(", paket %zu", b.packages.size());
    printf("\n");
  }
  size_t sw = 0, bad = 0, unres = 0, thunk = 0, nr = 0;
  u64 bytes = 0;
  for (auto& f : p->funcs) sw += f.switches.size(), bad += f.badCode, unres += f.unresolvedJump, thunk += f.thunk, nr += f.noreturn, bytes += f.bytes;
  printf("fonksiyon %zu (thunk %zu, donmeyen %zu, bozuk %zu), switch %zu, cozulemeyen jmp %zu, xref %zu, string %zu, kod %llu bayt, pdb %d  [%lld ms]\n", p->funcs.size(), thunk, nr, bad,
         sw, unres, p->xrefs.size(), p->strings.size(), bytes, (int)p->hasPdb, ms());
  if (argc > 3 && !wcscmp(argv[2], L"fonk")) {
    u64 want = 0;
    p->find(toUtf8(argv[3]), want);
    int k = p->functionContaining(want);
    if (k < 0) return printf("fonksiyon yok\n"), 1;
    auto& f = p->funcs[(size_t)k];
    auto bl = f.blocks;
    std::sort(bl.begin(), bl.end(), [](auto& a, auto& b) { return a.start < b.start; });
    printf("%s  %llX\n", p->functionName(f).c_str(), f.va);
    x86::Insn in;
    for (auto& b : bl) {
      printf("%llX:\n", b.start);
      for (u64 a = b.start; a < b.end; a = in.next()) p->decode(a, in), printf("  %llX  %s\n", a, x86::format(in, p->formatOptions()).c_str());
    }
    return 0;
  }
  if (argc > 3 && !wcscmp(argv[2], L"kim")) {  // adres -> fonksiyon
    for (int i = 3; i < argc; i++) {
      const u64 a = wcstoull(argv[i], nullptr, 16);
      const int k = p->functionContaining(a);
      printf("%llX %s\n", a, k < 0 ? "?" : p->functionName(p->funcs[(size_t)k]).c_str());
    }
    return 0;
  }
  if (argc > 3 && (!wcscmp(argv[2], L"c") || !wcscmp(argv[2], L"ir"))) {
    auto cm = ClassMap::build(*p);
    auto sg = Signatures::build(*p, cm.get());
    sg->refine(cm.get());
    printf("imza [%lld ms]\n", ms());
    DecompileOptions o;
    if (argv[2][0] == L'i') o.ir = argc > 4 ? _wtoi(argv[4]) : 3;
    std::string want = toUtf8(argv[3]);
    u64 at = 0;
    p->find(want, at);
    for (auto& f : p->funcs) {
      if (f.va != at && p->functionName(f) != want) continue;
      auto d = decompile(*p, *sg, cm.get(), f, o);
      printf("%s", d.ok ? d.text().c_str() : d.error.c_str());
      for (auto& w : d.warnings) printf("// %s\n", w.c_str());
      if (!o.ir)
        for (u32 k : p->ehBodies(f.va)) printf("\n%s", decompile(*p, *sg, cm.get(), p->funcs[k], o).text().c_str());
    }
    return 0;
  }
  // İkinci motor: motor AD|ADRES -> C kodu; motor hepsi [süre ms] -> bütün fonksiyonlar, bizimkiyle karşılaştırmalı ölçüm
  if (argc > 3 && !wcscmp(argv[2], L"motor")) {
    auto cm = ClassMap::build(*p);
    auto sg = Signatures::build(*p, cm.get());
    sg->refine(cm.get());
    auto eng = openEngine(*p, *sg, cm.get(), err);
    if (!eng) return printf("HATA: %s\n", err.c_str()), 1;
    printf("imza [%lld ms]\n", ms());
    if (wcscmp(argv[3], L"hepsi")) {
      u64 va = 0;
      p->find(toUtf8(argv[3]), va);
      const int k = p->functionContaining(va);
      if (k < 0) return printf("fonksiyon yok\n"), 1;
      const auto t1 = ms();
      const auto d = eng->decompile(p->funcs[(size_t)k]);
      printf("%s", d.ok ? d.text().c_str() : (d.error + "\n").c_str());
      printf("[%lld ms]\n", ms() - t1);
      return d.ok ? 0 : 1;
    }
    EngineOptions o;
    if (argc > 4) o.limitMs = _wtoi(argv[4]);
    std::vector<std::string> text(argc > 5 ? p->funcs.size() : 0);  // motor hepsi SÜRE DOSYA: bütün C çıktısı dosyaya
    struct One { bool ran = false, ok = false; int gotos = 0, lines = 0, ownGotos = 0, ownLines = 0, ms = 0; bool own = false; std::string err; };
    std::vector<One> r(p->funcs.size());
    const auto t1 = ms();
    const bool trace = GetEnvironmentVariableW(L"NESTER_SIRALI", nullptr, 0) != 0;  // hata ararken: teker teker, adresini yazarak
    auto each = [&](const std::function<void(size_t)>& fn) {
      if (!trace) return parallelFor(r.size(), fn);
      for (size_t i = 0; i < r.size(); i++) fprintf(stderr, "%llX\n", p->funcs[i].va), fflush(stderr), fn(i);
    };
    each([&](size_t i) {
      if (p->funcs[i].thunk || p->funcs[i].blocks.empty()) return;
      const auto a = ms();
      const auto d = eng->decompile(p->funcs[i], o);
      r[i].ran = true, r[i].ok = d.ok, r[i].gotos = d.gotos, r[i].lines = (int)d.lines.size(), r[i].err = d.error, r[i].ms = (int)(ms() - a);
      if (!text.empty() && d.ok) text[i] = d.text();
    });
    if (!text.empty()) {
      std::string all;
      for (size_t i = 0; i < text.size(); i++)
        if (!text[i].empty()) all += std::format("// {:X} {}\n", p->funcs[i].va, p->functionName(p->funcs[i])) + text[i] + "\n";
      if (!writeFile(argv[5], all)) printf("dosya yazilamadi\n");
    }
    const auto t2 = ms();
    parallelFor(r.size(), [&](size_t i) {
      if (!r[i].ran) return;
      const auto d = decompile(*p, *sg, cm.get(), p->funcs[i]);
      r[i].own = d.ok, r[i].ownGotos = d.gotos, r[i].ownLines = (int)d.lines.size();
    });
    size_t n = 0, ok = 0, own = 0, g = 0, og = 0, l = 0, ol = 0, saved = 0;
    std::map<std::string, size_t> why;
    for (size_t i = 0; i < r.size(); i++) {
      if (!r[i].ran) continue;
      n++, ok += r[i].ok, own += r[i].own, saved += r[i].ok && !r[i].own;
      if (r[i].ok && r[i].own) g += r[i].gotos, og += r[i].ownGotos, l += r[i].lines, ol += r[i].ownLines;
      if (!r[i].ok && why[r[i].err]++ < 2) printf("  %llX %s: %s\n", p->funcs[i].va, p->functionName(p->funcs[i]).c_str(), r[i].err.c_str());
    }
    std::vector<size_t> slow(r.size());
    for (size_t i = 0; i < slow.size(); i++) slow[i] = i;
    std::sort(slow.begin(), slow.end(), [&](size_t a, size_t b) { return r[a].ms > r[b].ms; });
    for (size_t i = 0; i < slow.size() && i < 3; i++) printf("  en uzun: %llX %d ms\n", p->funcs[slow[i]].va, r[slow[i]].ms);
    printf("fonksiyon %zu | motor: %zu, goto %zu, satir %zu, %lld ms | bizim: %zu, goto %zu, satir %zu, %lld ms | yalniz motor cozdu %zu\n", n, ok, g, l, t2 - t1, own, og, ol, ms() - t2, saved);
    return 0;
  }
  if (argc > 2 && !wcscmp(argv[2], L"gizli")) {  // şifreli metinler, API özetleri, gömülü dosyalar
    auto cm = ClassMap::build(*p);
    auto sg = Signatures::build(*p, cm.get());
    sg->refine(cm.get());
    auto m = FunctionMap::build(*p, *sg, cm.get());
    const long long t1 = ms();
    auto s = Secrets::build(*p, *sg, *m);
    auto fn = [&](u64 a) { const int k = a ? p->functionContaining(a) : -1; return k < 0 ? std::string("-") : p->functionName(p->funcs[(size_t)k]); };
    printf("gizli metin %zu, cozucu %zu, ozet %zu, gomulu %zu, komut %llu  [%lld ms]\n", s->strings.size(), s->decoders.size(), s->hashes.size(), s->files.size(), s->insns, ms() - t1);
    for (auto& d : s->decoders) printf("  cozucu %s: %u yerden %u cozuldu, ornek \"%s\"\n", fn(d.func).c_str(), d.sites, d.solved, cEscape(d.sample).c_str());
    for (auto& h : s->strings) printf("  %llX %s [%s%s%s%s] %s\"%s\"\n", h.at, fn(h.func).c_str(), h.weak ? "belki, " : "", hiddenKindName(h.kind), h.decoder ? (" " + fn(h.decoder)).c_str() : "", h.key.empty() ? "" : (" " + h.key).c_str(), h.wide ? "L" : "", cEscape(h.text).c_str());
    for (auto& h : s->hashes) printf("  %llX %s: %08X = %s (%s)\n", h.at, fn(h.func).c_str(), h.value, h.name.c_str(), h.algorithm.c_str());
    for (auto& f : s->files) printf("  gomulu dosya %zX (%llX) %zu bayt %s\n", f.offset, f.va, f.data.size(), f.key.c_str());
    return 0;
  }
  // harita: bütün görevler | gorev AD|ADRES | yol NEREDEN NEREYE | cizge AD dosya.svg | akis AD dosya.svg
  if (argc > 2 && (!wcscmp(argv[2], L"harita") || !wcscmp(argv[2], L"gorev") || !wcscmp(argv[2], L"yol") || !wcscmp(argv[2], L"cizge") || !wcscmp(argv[2], L"akis"))) {
    auto find = [&](const wchar_t* w) -> int {
      const std::string want = toUtf8(w);
      for (size_t i = 0; i < p->funcs.size(); i++)
        if (p->functionName(p->funcs[i]) == want || std::format("{:X}", p->funcs[i].va) == want) return (int)i;
      return -1;
    };
    const std::wstring cmd = argv[2];
    if (cmd == L"akis" && argc > 4) {
      const int k = find(argv[3]);
      if (k < 0) return printf("fonksiyon yok\n"), 1;
      const auto t1 = std::chrono::steady_clock::now();
      const std::string svg = flowSvg(*p, p->funcs[(size_t)k]);
      printf("%zu blok, %lld us\n", p->funcs[(size_t)k].blocks.size(), (long long)std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t1).count());
      return writeFile(argv[4], svg) ? 0 : 1;
    }
    auto cm = ClassMap::build(*p);
    auto sg = Signatures::build(*p, cm.get());
    sg->refine(cm.get());
    printf("imza [%lld ms]\n", ms());
    auto m = FunctionMap::build(*p, *sg, cm.get());
    printf("harita: %zu kenar, %zu baslangic [%lld ms]\n", m->edges.size(), m->roots.size(), ms());
    auto name = [&](u32 f) { return p->functionName(p->funcs[f]); };
    auto route = [&](const std::vector<u32>& v) {
      if (v.empty()) return;
      printf("  %s\n", name(m->edges[v[0]].from).c_str());
      for (u32 k : v) {
        auto& e = m->edges[k];
        printf("    -> %s   [%llX, %s%s]\n", name(e.to).c_str(), e.at, edgeKindName(e.kind), e.via.empty() ? "" : (" " + e.via).c_str());
      }
    };
    if (cmd == L"harita") {
      std::map<std::string, size_t> kinds;
      size_t un = 0;
      for (auto& i : m->info) kinds[funcKindName(i.kind)]++, un += i.depth < 0;
      for (auto& [k, n] : kinds) printf("  %s: %zu\n", k.c_str(), n);
      printf("  ulasilamayan: %zu\n", un);
      for (size_t i = 0; i < m->roots.size() && i < 20; i++) printf("  baslangic: %s (%s)\n", name(m->roots[i].func).c_str(), m->roots[i].why.c_str());
      const size_t top = argc > 3 ? (size_t)_wtoi(argv[3]) : 60;
      size_t n = 0;
      for (u32 f : m->ranking()) {
        if (n++ >= top) break;
        auto& r = m->info[f];
        printf("%6.1f %llX %s [%s, uzaklik %d] %s%s\n", r.score, p->funcs[f].va, name(f).c_str(), funcKindName(r.kind), r.depth, r.guess ? "(tahmin) " : "", r.role.c_str());
      }
      return 0;
    }
    if (argc < 4) return 1;
    const int a = find(argv[3]);
    if (cmd == L"cizge" && argc > 4 && a >= 0) return writeFile(argv[4], callGraphSvg(*p, *m, (u32)a)) ? 0 : 1;
    if (cmd == L"yol" && argc > 4) {
      const int b = find(argv[4]);
      if (a >= 0 && b >= 0) return route(m->path((u32)a, (u32)b)), 0;
      if (a < 0) return printf("fonksiyon yok\n"), 1;
      for (auto& [f, at] : m->usersOf(toUtf8(argv[4]))) {  // API'ye giden yollar
        const auto v = m->path((u32)a, f);
        if (v.empty() && (int)f != a) continue;
        route(v);
        if (v.empty()) printf("  %s\n", name(f).c_str());
        printf("       => %s [%llX]\n", toUtf8(argv[4]).c_str(), at);
      }
      return 0;
    }
    if (a < 0) return printf("fonksiyon yok\n"), 1;
    auto& r = m->info[(size_t)a];
    printf("%s\n%s\nTur: %s, uzaklik %d, dongu %u, dal %u, puan %.1f\nGorev: %s%s\n", name((u32)a).c_str(), r.proto.c_str(), funcKindName(r.kind), r.depth, r.loops, r.branches, r.score, r.guess ? "(tahmin) " : "", r.role.c_str());
    for (auto* t : r.tags) printf("  konu: %s\n", t->title);
    for (auto* t : r.deepTags) printf("  alt konu: %s\n", t->title);
    for (auto& s : r.steps) printf("  %llX %d %s  <%s>\n", s.at, s.weight, s.text.c_str(), s.api.c_str());
    for (u32 s : r.strings) printf("  metin: %s\n", p->strings[s].text.c_str());
    printf("Cagirdiklari:\n");
    for (auto& e : m->out((u32)a)) printf("  %llX %s x%u -> %s %s\n", e.at, edgeKindName(e.kind), e.count, name(e.to).c_str(), e.via.c_str());
    printf("Cagiranlar:\n");
    for (u32 k : m->in((u32)a)) printf("  %llX %s x%u <- %s %s\n", m->edges[k].at, edgeKindName(m->edges[k].kind), m->edges[k].count, name(m->edges[k].from).c_str(), m->edges[k].via.c_str());
    printf("Yol:\n");
    route(m->pathTo((u32)a));
    return 0;
  }
  if (argc > 2 && !wcscmp(argv[2], L"imza")) {
    auto cm = ClassMap::build(*p);
    auto sg = Signatures::build(*p, cm.get());
    sg->refine(cm.get());
    for (auto& f : p->funcs) {
      std::string n = p->functionName(f);
      if (argc > 3 && n.find(toUtf8(argv[3])) == n.npos) continue;
      auto& g = sg->of(f.va);
      std::string t = std::format("{:X} {}{} {}(", f.va, g.retFloat ? "f" : "i", g.retSize, n);
      for (auto& q : g.params) t += std::format("{}{}:{}{} ", q.kind == ParamInfo::Gpr ? "r" : q.kind == ParamInfo::Xmm ? "x" : "s", q.where, q.size, q.isFloat ? "f" : "");
      printf("%s) %c pops %u%s%s\n", t.c_str(), g.conv, g.pops, g.noreturn ? " noreturn" : "", g.known ? " bilinen" : "");
    }
    return 0;
  }
  if (argc > 2 && !wcscmp(argv[2], L"hepsi")) {
    auto cm = ClassMap::build(*p);
    auto sg = Signatures::build(*p, cm.get());
    sg->refine(cm.get());
    long long t = ms();
    printf("imza [%lld ms]\n", t);
    DecompileOptions o;
    o.check = argc > 3 && !wcscmp(argv[3], L"denetle");
    std::atomic<size_t> ok = 0, bad2 = 0, gotos = 0, warn = 0, lines = 0, asmn = 0, broken = 0;
    std::vector<std::pair<long long, u64>> slow(p->funcs.size());
    // Uzun süren fonksiyonlar bitmeden bildirilir
    std::vector<std::atomic<long long>> began(p->funcs.size());
    std::atomic<bool> stop = false;
    std::thread watch([&] {
      std::vector<u8> told(began.size(), 0);
      while (!stop) {
        std::this_thread::sleep_for(std::chrono::milliseconds(200));
        for (size_t i = 0; i < began.size(); i++)
          if (const long long b = began[i]; b > 0 && !told[i] && ms() - b > 5000) told[i] = 1, printf("  UZUN %llX\n", p->funcs[i].va), fflush(stdout);
      }
    });
    parallelFor(p->funcs.size(), [&](size_t i) {
      auto s0 = std::chrono::steady_clock::now();
      began[i] = std::max(1ll, ms());
      struct Done {
        std::atomic<long long>& b;
        ~Done() { b = -1; }
      } done{began[i]};
      auto d = decompile(*p, *sg, cm.get(), p->funcs[i], o);
      if (!d.broken.empty() && broken++ < 25) printf("  BOZUK %llX %s\n", p->funcs[i].va, d.broken.c_str());
      slow[i] = {std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - s0).count(), p->funcs[i].va};
      d.ok ? ok++ : bad2++;
      if (d.crash) printf("  COKME %llX %08lX %s\n", p->funcs[i].va, d.crash, p->functionName(p->funcs[i]).c_str());
      gotos += d.gotos, warn += !d.warnings.empty(), lines += d.lines.size(), asmn += d.asmLines;
    });
    stop = true;
    watch.join();
    if (o.check) printf("ara dili bozulan %zu\n", broken.load());
    std::sort(slow.rbegin(), slow.rend());
    printf("cevrilen %zu, olmayan %zu, satir %zu, goto %zu, asm %zu, uyarili %zu  [%lld ms]\n", ok.load(), bad2.load(), lines.load(), gotos.load(), asmn.load(), warn.load(), ms() - t);
    for (size_t i = 0; i < 5 && i < slow.size(); i++) printf("  en yavas %llX %lld us\n", slow[i].second, slow[i].first);
    return 0;
  }
  if (argc > 3 && !wcscmp(argv[2], L"derle")) {  // doğrulama: her fonksiyon ayrı bir C dosyası
    auto cm = ClassMap::build(*p);
    auto sg = Signatures::build(*p, cm.get());
    sg->refine(cm.get());
    DecompileOptions o;
    o.compilable = true;
    bool all = false;
    std::string only;  // yalniz=ad,ad
    for (int i = 4; i < argc; i++) {
      o.plain |= !wcscmp(argv[i], L"sade"), all |= !wcscmp(argv[i], L"hepsi");
      if (!wcsncmp(argv[i], L"yalniz=", 7)) only = "," + toUtf8(argv[i] + 7) + ",";
    }
    u64 lo = ~0ull, hi = 0;
    for (auto& e : img->exports)
      if (p->functionIndex(e.va) >= 0) lo = std::min(lo, e.va), hi = std::max(hi, e.va);
    const std::wstring dir = argv[3];
    std::vector<std::string> list(p->funcs.size());
    parallelFor(p->funcs.size(), [&](size_t i) {
      auto& f = p->funcs[i];
      if (!all && (f.va < lo || f.va > hi)) return;
      std::string name;
      for (auto& e : img->exports)
        if (e.va == f.va) name = e.name;
      if (!only.empty() && only.find("," + name + ",") == only.npos) return;
      auto d = decompile(*p, *sg, cm.get(), f, o);
      list[i] = std::format("{:X} {:X} {} {} {}\n", f.va, f.va - img->base, d.ok ? "tamam" : "olmadi", d.asmLines, name.empty() ? "-" : name);
      if (!d.ok) return;
      std::string t = "#include \"calisma.h\"\n" + d.text() + std::format("void* adr_{0:X} = (void*)fn_{0:X};\n", f.va);
      if (FILE* q = _wfopen((dir + std::format(L"\\fn_{:X}.c", f.va)).c_str(), L"wb")) fwrite(t.data(), 1, t.size(), q), fclose(q);
    });
    if (FILE* q = _wfopen((dir + L"\\liste.txt").c_str(), L"wb")) {
      for (auto& l : list) fwrite(l.data(), 1, l.size(), q);
      fclose(q);
    }
    return 0;
  }
  if (argc > 2 && !wcscmp(argv[2], L"sinif")) {
    auto cm = ClassMap::build(*p);
    printf("sinif %zu  [%lld ms]\n", cm->classes.size(), ms());
    for (auto& t : img->tlsCallbacks) printf("tls callback %llX %s\n", t, p->label(t).c_str());
    int n = 0;
    for (auto& c : cm->classes) {
      if (argc > 3 && c.name.find(toUtf8(argv[3])) == c.name.npos) continue;
      if (++n > 60) break;
      printf("%s %s%s", c.isStruct ? "struct" : "class", c.name.c_str(), c.hasRtti ? "" : " (rtti yok)");
      for (auto& b : c.bases) printf(" : %s%s+%X", b.isVirtual ? "virtual " : "", b.name.c_str(), b.offset);
      printf("\n");
      for (auto& t : c.vtables) {
        printf("   vtable %llX +%X\n", t.va, t.offset);
        for (u64 m : t.methods) printf("      %llX %s\n", m, p->label(m).c_str());
      }
      for (u64 f : c.ctors) printf("   kurucu %llX\n", f);
      for (u64 f : c.dtors) printf("   yikici %llX\n", f);
    }
    return 0;
  }
  if (argc > 3 && !wcscmp(argv[2], L"emu")) {  // fonksiyonu emülatörde çalıştırır: emu ADRES [argüman...]
    Emulator e(*img);
    std::vector<u64> args;
    for (int i = 4; i < argc; i++) {
      if (argv[i][0] == L'"' || argv[i][0] == L'\'') {
        const std::string s = toUtf8(argv[i] + 1);
        const u64 a = e.alloc(s.size() + 1);
        e.write(a, s.c_str(), s.size() + 1);
        args.push_back(a);
      } else if (wcschr(argv[i], L'.')) {
        e.xmm[args.size() & 15].lf[0] = _wtof(argv[i]);
        args.push_back(0);
      } else {
        args.push_back(wcstoull(argv[i], nullptr, 0));
      }
    }
    e.clearWritten();
    const Emulator::Stop s = e.call(wcstoull(argv[3], nullptr, 16), args, 10000000);
    printf("%s, ip %llX, %llu komut, hata adresi %llX %s\n", stopName(s), e.ip, e.count, e.fault, e.why.c_str());
    printf("rax %llX  rdx %llX  rcx %llX  xmm0 %.17g  st0 %.17g\n", e.reg[0], e.reg[2], e.reg[1], e.xmm[0].lf[0], e.st[0]);
    for (auto& w : e.written()) {
      printf("yazildi %llX +%zu:", w.va, w.size);
      for (size_t i = 0; i < std::min<size_t>(w.size, 32); i++) printf(" %02X", e.get<u8>(w.va + i));
      printf("\n");
    }
  }
  if (argc > 4 && !wcscmp(argv[2], L"kod")) {
    u64 a = 0;
    if (!p->find(toUtf8(argv[3]), a)) return printf("adres yok\n"), 1;
    x86::Insn in;
    for (int i = 0; i < _wtoi(argv[4]); i++, a = in.next()) p->decode(a, in), printf("  %llX  %s\n", a, x86::format(in, p->formatOptions()).c_str());
    return 0;
  }
  if (argc > 2) {
    for (auto& f : p->funcs)
      if (f.badCode) printf("  bozuk %llX %s\n", f.va, p->functionName(f).c_str());
      else if (f.unresolvedJump) {
        for (auto& b : f.blocks) {
          x86::Insn in, last;
          for (u64 a = b.start; a < b.end && p->decode(a, in); a = in.next()) last = in;
          if (last.flow == x86::Flow::Jump && !last.target() && b.succ.empty() && f.blocks.size() > 3) printf("  jmp %llX %s: %s\n", last.va, p->functionName(f).c_str(), x86::format(last, p->formatOptions()).c_str());
        }
      }
  }
  if (p->mainVa) printf("main: %llX (%s)\n", p->mainVa, p->symbol(p->mainVa).c_str());
  return 0;
}
