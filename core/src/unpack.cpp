#include "nester/unpack.h"

#include <chrono>

#include "rebuild.h"
#include "winemu.h"

namespace nester {
using namespace x86;

bool packed(const Image& img) {
  if (img.kind != Image::Pe || img.live || img.managed || img.driver || !img.entry()) return false;
  if (const Section* s = img.sectionAt(img.entry()); s && s->name.rfind(".vmp", 0) == 0) return true;
  for (const Section& s : img.sections)
    if (s.exec() && !s.rawSize && s.vsize) return true;
  return false;
}

Unpacked unpack(const Image& img, const UnpackProgress& progress, const std::atomic<bool>* cancel) {
  Unpacked r;
  const auto t0 = std::chrono::steady_clock::now();
  Emulator E(img);
  FakeWindows W(E, img);
  W.bind();
  E.fast = !getenv("NESTER_AGIR");
  const bool debug = getenv("NESTER_AC") != nullptr;
  auto sec = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(); };
  if (debug) printf("hazırlık %.2f sn\n", sec());
  size_t shown = 0;
  auto tell = [&] {
    for (; debug && shown < W.calls.size() && shown < 3000; shown++) {
      auto& c = W.calls[shown];
      printf("%12llu  %-14s %-34s %s = %llX%s  <- %llX\n", c.count, c.dll.c_str(), c.name.c_str(), c.text.c_str(), c.result, c.known ? "" : "  (TAKLİT YOK)", c.from);
    }
  };
  const Section* stub = img.sectionAt(img.entry());
  std::map<const Section*, u64> fresh;
  std::vector<u64> args = img.dll ? std::vector<u64>{img.base, 1, 0} : std::vector<u64>{E.teb() + 0x2000};
  // Giriş noktasındaki yığın: Emulator::call'ın kurduğu düzen
  const u64 p = (u64)E.ptr(), top = (E.reg[RSP] - 0x40) & ~0xFull;
  const u64 entrySp = img.x64 ? top - 0x20 - 8 : top - args.size() * 4 - 4;
  u64 firstFresh = 0;
  // Asıl giriş noktası, yeni yazılmış ve paketin bölümü dışındaki koda girişlerden kendi giriş koşullarını taşıyandır:
  // DLL'de (hinstDLL, DLL_PROCESS_ATTACH) argümanlarıyla çağrılır, programda yığın girişteki derinliğe döner.
  // Paket, açtığı koda daha önce kendi parçalarını da koyabilir; koşulu tutan bulunmazsa ilk giriş kullanılır.
  E.onFresh = [&](Emulator& e, u64 ip, u64 from) {
    const Section* s = img.contains(ip) ? img.sectionAt(ip) : nullptr;
    if (debug && fresh[s]++ < 3) printf("%12llu  yeni yazılmış koda girildi: %llX (%s) <- %llX\n", e.count, ip, s ? s->name.c_str() : "bellek", from);
    if (!s || s == stub || s->name.rfind(".vmp", 0) == 0) return;
    if (!firstFresh) firstFresh = ip;
    const u64 sp = e.reg[RSP];
    bool entry = false;
    // Paketin kendi parçaları da aynı argümanlarla çağrılabilir, ama onlar paketin derin çerçevesinde yürür; asıl giriş
    // noktasına yığın girişteki derinliğine yakınken (bir çağrı çerçevesi kadar) geçilir.
    const bool shallow = sp <= entrySp + p && entrySp - sp < 0x400;
    if (img.dll && img.x64) entry = shallow && e.reg[RCX] == img.base && (u32)e.reg[RDX] == 1;
    else if (img.dll) entry = shallow && e.get<u32>(sp + 4) == (u32)img.base && e.get<u32>(sp + 8) == 1;
    else entry = sp == entrySp || sp == entrySp + p;
    if (debug && getenv("NESTER_ADAY")) printf("%12llu  aday %llX <- %llX  yığın %+lld  rcx %llX rdx %llX%s\n", e.count, ip, from, (long long)(sp - entrySp), e.reg[RCX], e.reg[RDX], entry ? "  KOŞUL" : "");
    if (entry && !getenv("NESTER_ADAY")) {
      if (debug) printf("%12llu  asıl giriş noktası: %llX\n", e.count, ip);
      r.oep = ip, e.interrupt();
    }
  };
  Emulator::Stop st = Emulator::Stop::None;
  const u64 slice = 5'000'000, most = 3'000'000'000;
  bool first = true;
  while (E.count < most) {
    st = first ? E.call(img.entry(), args, slice) : E.run(slice);
    first = false;
    W.tick(), tell();
    if (progress) progress(std::min(0.95f, (float)E.count / 1e9f), "Paket emülatörde açılıyor");
    if (st != Emulator::Stop::Limit || (cancel && *cancel)) break;
    if (debug && getenv("NESTER_OZET")) {  // hızlı ve ağır yolun aynı durumdan geçtiğini karşılaştırmak için
      u64 h = 14695981039346656037ull;
      for (int i = 0; i < 16; i++) h = (h ^ E.reg[i]) * 1099511628211ull;
      h = (h ^ E.ip) * 1099511628211ull, h = (h ^ E.flags()) * 1099511628211ull;
      printf("özet %llu %llX %016llX\n", E.count, E.ip, h);
    }
    if (debug && E.count % 100'000'000 < slice) printf("%12llu  %.1f sn, ip %llX\n", E.count, sec(), E.ip);
  }
  if (!r.oep && firstFresh && st == Emulator::Stop::Return) {
    r.oep = firstFresh;  // giriş koşulu hiçbir yerde tutmadı: bellek giriş anındaki gibi değil, döküm sonradan alınıyor
    r.notes.push_back("asıl giriş noktası giriş koşuluyla doğrulanamadı; yeni koda ilk giriş kullanıldı");
  }
  r.insns = E.count, r.apis = W.total;
  for (auto& c : W.calls) r.calls.push_back({c.dll, c.name, c.text, c.from, c.known});
  r.messages = W.messages;
  if (r.oep) {
    Rebuilt b = rebuild(E, W, img, r.oep);
    if (debug)
      for (auto& n : b.notes) printf("not: %s\n", n.c_str());
    std::string err;
    if (!b.why.empty()) {
      r.state = Unpacked::State::Failed, r.why = b.why;
    } else if (auto out = Image::parse(std::move(b.file), img.name, err)) {
      out->path = img.path, out->extra = std::move(b.extra), out->apis = std::move(b.apiMap);
      r.img = std::move(out), r.notes.insert(r.notes.end(), b.notes.begin(), b.notes.end());
      r.state = b.unresolved || (!b.slots && !b.stubs) ? Unpacked::State::Partial : Unpacked::State::Done;
      if (!b.slots && !b.stubs) r.notes.push_back("içe aktarma bulunamadı");
    } else {
      r.state = Unpacked::State::Failed, r.why = "açılan dosya okunamadı: " + err;
    }
  } else if (st == Emulator::Stop::Return && E.count < 5'000'000) {
    r.state = Unpacked::State::Plain;  // giriş noktası yeni koda geçmeden döndü: paketli değil
  } else {
    r.state = Unpacked::State::Failed;
    r.why = !W.trouble.empty() ? W.trouble : std::format("asıl giriş noktasına varılamadı ({}, ip {:X})", stopName(st), E.ip);
  }
  r.seconds = sec();
  for (auto& m : W.messages)
    if (debug) printf("PENCERE: %s\n", m.c_str());
  for (size_t i = 1; debug && i < W.files.size(); i++) printf("dosya: %s (%zu bayt)%s\n", toUtf8(W.files[i].path).c_str(), W.files[i].data->size(), W.files[i].made ? " oluşturuldu" : "");
  if (debug) printf("durdu: %s %s ip %llX son %llX hata %llX | %s | %llu komut, %.2f sn\n", stopName(st), E.why.c_str(), E.ip, E.last, E.fault, W.trouble.c_str(), E.count, sec());
  return r;
}

}  // namespace nester
