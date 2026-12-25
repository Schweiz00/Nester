#include "nester/pe.h"

#include <ctime>
#include <windows.h>

#include <bcrypt.h>
#include <compressapi.h>
#include <dbghelp.h>

#include <mutex>

#include "gcc.h"
#include "limit.h"

namespace nester {
namespace {

constexpr size_t kMaxImage = 1ull << 30;  // 1 GB: bozuk başlıkla bellek tüketmeyi önler

std::string hashHex(LPCWSTR alg, std::span<const u8> data) {
  BCRYPT_ALG_HANDLE a = nullptr;
  if (BCryptOpenAlgorithmProvider(&a, alg, nullptr, 0) != 0) return {};
  DWORD len = 0, got = 0;
  BCryptGetProperty(a, BCRYPT_HASH_LENGTH, (PUCHAR)&len, sizeof len, &got, 0);
  std::vector<u8> out(len);
  std::string r;
  BCRYPT_HASH_HANDLE h = nullptr;
  if (BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0) == 0) {
    size_t pos = 0;
    while (pos < data.size()) {
      ULONG n = (ULONG)std::min<size_t>(data.size() - pos, 1u << 26);
      BCryptHashData(h, (PUCHAR)data.data() + pos, n, 0);
      pos += n;
    }
    if (BCryptFinishHash(h, out.data(), len, 0) == 0)
      for (u8 b : out) r += std::format("{:02x}", b);
    BCryptDestroyHash(h);
  }
  BCryptCloseAlgorithmProvider(a, 0);
  return r;
}

std::string lower(std::string s) {
  for (char& c : s) c = (char)tolower((unsigned char)c);
  return s;
}

bool printableName(const std::string& s) {
  if (s.empty() || s.size() > 4096) return false;
  for (unsigned char c : s)
    if (c < 0x21 || c > 0x7E) return false;
  return true;
}

// MFC fonksiyonları yalnız sıra numarasıyla dışa verilir. Adları data\\mfc.dat dosyasından (Ghidra'nın tabloları; tools/mfc_uret.py)
std::string mfcName(const std::string& dll, u16 ord, bool x64) {
  static const std::string all = [] {
    std::vector<u8> d;
    std::string err, out;
    u32 n = 0;
    if (!readFile(moduleDir() + L"\\data\\mfc.dat", d, err) || d.size() < 8 || std::memcmp(d.data(), "NSTR", 4)) return out;
    std::memcpy(&n, d.data() + 4, 4);
    DECOMPRESSOR_HANDLE h = nullptr;
    if (n > 64u << 20 || !CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &h)) return out;
    out.resize(n);
    SIZE_T got = 0;
    if (!Decompress(h, d.data() + 8, d.size() - 8, out.data(), out.size(), &got)) got = 0;
    CloseDecompressor(h);
    out.resize(got);
    return out;
  }();
  size_t a = all.find(std::format("#{} {}\n", dll, x64 ? 64 : 32));
  if (a == all.npos) return {};
  const size_t end = std::min(all.find("\n#", a), all.size());
  a = all.find(std::format("\n{} ", ord), a);
  if (a >= end) return {};
  a = all.find(' ', a) + 1;
  return all.substr(a, all.find('\n', a) - a);
}

// Sıra numarasıyla alınan wsock32 / ws2_32 / oleaut32 fonksiyonlarının adını bu bilgisayardaki
// sistem DLL'inden öğrenir. Yalnız dosya okunur, hiçbir şey yüklenmez.
std::string ordinalName(const std::string& dll, u16 ord, bool x64) {
  static std::mutex m;
  static std::map<std::string, std::map<u32, std::string>> cache;
  const std::string d = lower(dll);
  if (d.starts_with("mfc")) return mfcName(d, ord, x64);
  if (d != "wsock32.dll" && d != "ws2_32.dll" && d != "oleaut32.dll") return {};
  const std::string key = d + (x64 ? ":64" : ":32");
  {
    std::lock_guard lk(m);
    if (auto it = cache.find(key); it != cache.end()) {
      auto n = it->second.find(ord);
      return n == it->second.end() ? std::string() : n->second;
    }
  }
  thread_local std::set<std::string> loading;
  if (!loading.insert(key).second) return {};
  std::map<u32, std::string> names;
  wchar_t sys[MAX_PATH] = {};
  if (!x64 && !GetSystemWow64DirectoryW(sys, MAX_PATH)) GetSystemDirectoryW(sys, MAX_PATH);
  if (!sys[0]) GetSystemDirectoryW(sys, MAX_PATH);
  std::string err;
  auto img = Image::load(std::wstring(sys) + L"\\" + toWide(d), err);
  if (!img) {
    wchar_t sys32[MAX_PATH] = {};
    if (GetSystemDirectoryW(sys32, MAX_PATH)) img = Image::load(std::wstring(sys32) + L"\\" + toWide(d), err);
  }
  loading.erase(key);
  if (img)
    for (auto& e : img->exports)
      if (!e.name.empty()) names[e.ordinal] = e.name;
  std::lock_guard lk(m);
  auto it = cache.emplace(key, std::move(names)).first;
  auto n = it->second.find(ord);
  return n == it->second.end() ? std::string() : n->second;
}

}  // namespace

// ---------------------------------------------------------------- yükleme

std::shared_ptr<Image> Image::load(const std::wstring& path, std::string& err, const RawCode* as) {
  std::vector<u8> f;
  if (!readFile(path, f, err)) return nullptr;
  size_t k = path.find_last_of(L"\\/");
  auto img = parse(std::move(f), toUtf8(k == std::wstring::npos ? path : path.substr(k + 1)), err, as);
  if (img) img->path = path;
  return img;
}

std::shared_ptr<Image> Image::parse(std::vector<u8> data, std::string nm, std::string& err, const RawCode* as) {
  auto img = std::make_shared<Image>();
  img->name = std::move(nm);
  img->file = std::move(data);
  img->kind = sniff(img->file);
  if (!img->parseOther(as, err)) return nullptr;
  if (img->kind == Pe) img->parseDirectories();
  img->computeHashes();
  return img;
}

std::shared_ptr<Image> Image::fromMemory(std::vector<u8> m, u64 at, std::string nm, std::string& err) {
  auto img = std::make_shared<Image>();
  img->name = std::move(nm);
  img->live = true;
  img->mem = std::move(m);
  img->base = at;
  if (!img->parseHeaders(err)) return nullptr;
  img->base = at;
  img->parseDirectories();
  img->computeHashes();
  return img;
}

bool Image::parseHeaders(std::string& err) {
  const std::vector<u8>& f = live ? mem : file;
  auto get = [&](size_t off, auto& v) {
    if (off > f.size() || f.size() - off < sizeof(v)) return false;
    std::memcpy(&v, f.data() + off, sizeof(v));
    return true;
  };
  IMAGE_DOS_HEADER dos{};
  if (!get(0, dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
    err = "Bu bir Windows programı değil (MZ imzası yok)";
    return false;
  }
  DWORD sig = 0;
  size_t nt = (size_t)(u32)dos.e_lfanew;
  IMAGE_FILE_HEADER fh{};
  if (!get(nt, sig) || sig != IMAGE_NT_SIGNATURE || !get(nt + 4, fh)) {
    err = "PE imzası bulunamadı (eski DOS programı ya da bozuk dosya)";
    return false;
  }
  machine = fh.Machine;
  if (machine != IMAGE_FILE_MACHINE_AMD64 && machine != IMAGE_FILE_MACHINE_I386) {
    err = std::format("Desteklenmeyen işlemci türü 0x{:X} (yalnızca x86 ve x64)", machine);
    return false;
  }
  timestamp = fh.TimeDateStamp;
  characteristics = fh.Characteristics;
  dll = (fh.Characteristics & IMAGE_FILE_DLL) != 0;
  size_t opt = nt + 4 + sizeof(fh);
  u16 magic = 0;
  get(opt, magic);
  u64 imageBase = 0;
  u32 sizeOfImage = 0, nDirs = 0;
  size_t dirOff = 0;
  auto common = [&](const auto& o) {
    imageBase = o.ImageBase;
    sizeOfImage = o.SizeOfImage;
    nDirs = o.NumberOfRvaAndSizes;
    entryRva = o.AddressOfEntryPoint;
    sizeOfHeaders = o.SizeOfHeaders;
    subsystem = o.Subsystem;
    dllChars = o.DllCharacteristics;
    checksum = o.CheckSum;
    linkMajor = o.MajorLinkerVersion;
    linkMinor = o.MinorLinkerVersion;
    sectionAlign = o.SectionAlignment;
    fileAlign = o.FileAlignment;
  };
  if (magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC) {
    IMAGE_OPTIONAL_HEADER64 o{};
    size_t avail = std::min(sizeof(o), f.size() > opt ? f.size() - opt : 0);
    std::memcpy(&o, f.data() + opt, avail);
    x64 = true;
    common(o);
    dirOff = opt + offsetof(IMAGE_OPTIONAL_HEADER64, DataDirectory);
  } else if (magic == IMAGE_NT_OPTIONAL_HDR32_MAGIC) {
    IMAGE_OPTIONAL_HEADER32 o{};
    size_t avail = std::min(sizeof(o), f.size() > opt ? f.size() - opt : 0);
    std::memcpy(&o, f.data() + opt, avail);
    x64 = false;
    common(o);
    dirOff = opt + offsetof(IMAGE_OPTIONAL_HEADER32, DataDirectory);
  } else {
    err = "Geçersiz PE başlığı (Optional Header tanınmadı)";
    return false;
  }
  if (x64 != (machine == IMAGE_FILE_MACHINE_AMD64)) warn("Başlıktaki işlemci türü ile PE biçimi uyuşmuyor");
  driver = subsystem == IMAGE_SUBSYSTEM_NATIVE;
  if (!live) base = imageBase;
  for (u32 i = 0; i < std::min(nDirs, 16u); i++) {
    get(dirOff + i * 8, dirs_[i][0]);
    get(dirOff + i * 8 + 4, dirs_[i][1]);
  }

  // Bölümler
  size_t so = opt + fh.SizeOfOptionalHeader;
  u64 top = 0;
  for (int i = 0; i < fh.NumberOfSections; i++) {
    IMAGE_SECTION_HEADER h{};
    if (!get(so + (size_t)i * sizeof(h), h)) {
      warn("Bölüm tablosu dosyanın dışına taşıyor");
      break;
    }
    Section s;
    for (char c : std::string_view((const char*)h.Name, strnlen((const char*)h.Name, 8)))
      s.name += (unsigned char)c >= 0x20 && (unsigned char)c < 0x7F ? c : '.';
    s.rva = h.VirtualAddress;
    s.vsize = h.Misc.VirtualSize ? h.Misc.VirtualSize : h.SizeOfRawData;
    s.rawOff = fileAlign >= 0x200 ? h.PointerToRawData & ~0x1FFu : h.PointerToRawData;  // Windows 512'ye yuvarlar
    s.rawSize = h.SizeOfRawData;
    s.flags = h.Characteristics;
    top = std::max<u64>(top, (u64)s.rva + s.vsize);
    sections.push_back(std::move(s));
  }
  if (live) {
    for (auto& s : sections)
      if (s.rva < mem.size()) s.entropy = entropyOf({mem.data() + s.rva, std::min<size_t>(s.vsize, mem.size() - s.rva)});
    return true;
  }

  u64 want = std::max<u64>(top, sizeOfImage);
  if (want > kMaxImage) {
    warn(std::format("SizeOfImage ({:#x}) gerçekçi değil, bölümlere göre hesaplandı", sizeOfImage));
    want = top;
  }
  if (want > kMaxImage || want == 0) {
    err = "Görüntü boyutu geçersiz ya da 1 GB sınırını aşıyor";
    return false;
  }
  mem.assign((size_t)want, 0);
  size_t hdr = std::min<size_t>({(size_t)sizeOfHeaders, file.size(), mem.size()});
  if (sectionAlign && sectionAlign < 0x1000) hdr = std::min(file.size(), mem.size());  // düşük hizalama: dosya aynen eşlenir
  std::memcpy(mem.data(), file.data(), hdr);
  size_t rawEnd = hdr;
  for (auto& s : sections) {
    const size_t ro = s.rawOff;
    if (ro >= file.size() || !s.rawSize) continue;
    size_t n = std::min<size_t>(s.rawSize, file.size() - ro);
    if (n < s.rawSize) warn(std::format("{} bölümü dosyada eksik (kesilmiş dosya olabilir)", s.name));
    s.entropy = entropyOf({file.data() + ro, n});
    rawEnd = std::max(rawEnd, ro + n);
    if (s.rva >= mem.size()) continue;
    size_t lim = (size_t)((s.vsize + 0xFFFull) & ~0xFFFull);
    std::memcpy(mem.data() + s.rva, file.data() + ro, std::min({n, mem.size() - s.rva, lim}));
  }
  // Sertifika, bölümlerden sonra gelir ama "fazladan veri" değildir.
  size_t certOff = dirs_[IMAGE_DIRECTORY_ENTRY_SECURITY][0], certSize = dirs_[IMAGE_DIRECTORY_ENTRY_SECURITY][1];
  hasSignature = certOff && certSize && certOff < file.size();
  if (rawEnd < file.size()) {
    size_t e = file.size();
    if (hasSignature && certOff >= rawEnd) e = certOff;
    if (e > rawEnd + 8) overlayOffset = rawEnd, overlaySize = e - rawEnd;
  }
  if (entryRva && !isCode(base + entryRva)) warn("Giriş noktası çalıştırılabilir bir bölümde değil");
  for (auto& s : sections)
    if (s.exec() && s.write()) warn(std::format("{} bölümü hem yazılabilir hem çalıştırılabilir", s.name));
  return true;
}

void Image::parseDirectories() {
  auto dir = [&](int i, auto fn) {
    if (dirs_[i][0] && dirs_[i][1] && dirs_[i][0] < mem.size()) fn(dirs_[i][0], dirs_[i][1]);
  };
  dir(IMAGE_DIRECTORY_ENTRY_EXPORT, [&](u32 r, u32 s) { parseExports(r, s); });
  dir(IMAGE_DIRECTORY_ENTRY_IMPORT, [&](u32 r, u32 s) { parseImports(r, s); });
  dir(IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT, [&](u32 r, u32 s) { parseDelayImports(r, s); });
  dir(IMAGE_DIRECTORY_ENTRY_RESOURCE, [&](u32 r, u32 s) { parseResources(r, s); });
  dir(IMAGE_DIRECTORY_ENTRY_BASERELOC, [&](u32 r, u32 s) { parseRelocs(r, s); });
  dir(IMAGE_DIRECTORY_ENTRY_TLS, [&](u32 r, u32) { parseTls(r); });
  dir(IMAGE_DIRECTORY_ENTRY_LOAD_CONFIG, [&](u32 r, u32 s) { parseLoadConfig(r, s); });
  dir(IMAGE_DIRECTORY_ENTRY_DEBUG, [&](u32 r, u32 s) { parseDebug(r, s); });
  if (x64) dir(IMAGE_DIRECTORY_ENTRY_EXCEPTION, [&](u32 r, u32 s) { parseUnwind(r, s); });
  managed = dirs_[IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR][0] != 0;
  parseRich();
  if (rich.empty() && !managed) {
    if (!x64)  // 32 bit MinGW: fonksiyonların sınırları .eh_frame'de yazar
      for (auto& f : gcc::frames(*this)) unwind.push_back({(u32)(f.begin - base), (u32)(f.end - base), (u32)(f.begin - base)});
    gcc::joinColdParts(*this);
  }
}

// ---------------------------------------------------------------- okuma yardımcıları

bool Image::readPtr(u64 va, u64& v) const {
  if (x64) return read(va, v);
  u32 t = 0;
  if (!read(va, t)) return false;
  v = t;
  return true;
}

u64 Image::skipZeros(u64 va, u64 end) const {
  if (!contains(va) || end <= va) return va;
  const u8 *p = mem.data() + (va - base), *q = p, *e = p + std::min<u64>(end - va, available(va));
  for (u64 v; e - q >= 8 && (std::memcpy(&v, q, 8), !v);) q += 8;
  while (q < e && !*q) q++;
  return va + (u64)(q - p);
}

std::string Image::readCString(u64 va, size_t max) const {
  size_t n = std::min(available(va), max);
  if (!n) return {};
  const char* p = (const char*)mem.data() + (va - base);
  return std::string(p, strnlen(p, n));
}

const Section* Image::sectionAt(u64 va) const {
  if (!contains(va)) return nullptr;
  u64 r = va - base;
  for (auto& s : sections)
    if (r >= s.rva && r < (u64)s.rva + s.vsize) return &s;
  return nullptr;
}

bool Image::isRelocated(u64 va) const {
  return va >= base && va - base <= 0xFFFFFFFFull && std::binary_search(relocs.begin(), relocs.end(), (u32)(va - base));
}

const UnwindEntry* Image::unwindAt(u64 va) const {
  if (va < base || va - base > 0xFFFFFFFFull) return nullptr;
  u32 r = (u32)(va - base);
  auto it = std::upper_bound(unwind.begin(), unwind.end(), r, [](u32 v, const UnwindEntry& e) { return v < e.begin; });
  if (it == unwind.begin()) return nullptr;
  --it;
  return r < it->end ? &*it : nullptr;
}

const Image::Piece* Image::pieceAt(u64 va) const {
  if (va < base || va - base > 0xFFFFFFFFull) return nullptr;
  const u32 r = (u32)(va - base);
  auto it = std::upper_bound(pieces.begin(), pieces.end(), r, [](u32 v, const Piece& p) { return v < p.rva; });
  return it != pieces.begin() && r - std::prev(it)->rva < std::prev(it)->size ? &*std::prev(it) : nullptr;
}

std::optional<size_t> Image::fileOffset(u64 va) const {
  if (file.empty() || !contains(va)) return std::nullopt;
  const u64 r = va - base;
  if (kind == Object || kind == Library) {
    const Piece* p = pieceAt(va);
    return p ? std::optional<size_t>(p->rawOff + (r - p->rva)) : std::nullopt;
  }
  // parseHeaders'taki yerleştirme sırasının tersi: başlığın üstüne bölümler, öncekinin üstüne sonraki yazılır
  for (size_t i = sections.size(); i--;) {
    const Section& s = sections[i];
    if (r < s.rva || r - s.rva >= std::min<u64>(s.rawSize, (s.vsize + 0xFFFull) & ~0xFFFull)) continue;
    if (const u64 o = s.rawOff + (r - s.rva); o < file.size()) return (size_t)o;
  }
  const u64 head = sectionAlign && sectionAlign < 0x1000 ? file.size() : std::min<u64>(sizeOfHeaders, file.size());
  return r < head ? std::optional<size_t>((size_t)r) : std::nullopt;
}

// ---------------------------------------------------------------- dizinler

// Bozuk dosyada bütün kitaplıklar aynı uzun listeyi, bütün kayıtlar aynı uzun adı gösterebilir
constexpr size_t kMostImports = 100000;
static ReadLimit nameLimit(const Image& I) { return ReadLimit(I, 2, 1u << 20); }

void Image::parseImports(u32 rva, u32) {
  std::unordered_set<u64> seen;
  ReadLimit room = nameLimit(*this);
  for (u32 i = 0; i < 4096; i++) {
    IMAGE_IMPORT_DESCRIPTOR d{};
    if (!read(base + rva + (u64)i * sizeof(d), d)) break;
    if (!d.Name || (!d.FirstThunk && !d.OriginalFirstThunk)) break;
    std::string lib = readCString(base + d.Name, 256);
    if (!printableName(lib)) {
      warn("İçe aktarma tablosunda geçersiz DLL adı");
      break;
    }
    // Bellekten alınan görüntüde IAT gerçek adreslerle doludur; adlar yalnız INT'ten okunabilir.
    u32 names = d.OriginalFirstThunk ? d.OriginalFirstThunk : d.FirstThunk;
    if (live && !d.OriginalFirstThunk) {
      warn(lib + " için ad tablosu yok, içe aktarmalar adlandırılamadı");
      continue;
    }
    int ps = ptrSize();
    for (u32 k = 0; k < 65536; k++) {
      u64 v = 0;
      if (!readPtr(base + names + (u64)k * ps, v) || !v) break;
      if (imports.size() >= kMostImports) return warn("İçe aktarma tablosu olağandışı büyük, kalanı okunmadı");
      Import m;
      m.dll = lib;
      m.iat = base + d.FirstThunk + (u64)k * ps;
      if (!seen.insert(m.iat).second) break;
      if (v >> (ps * 8 - 1)) {
        m.byOrdinal = true;
        m.ordinal = (u16)v;
        m.name = ordinalName(lib, m.ordinal, x64);
        if (m.name.empty()) m.name = std::format("#{}", m.ordinal);
      } else {
        m.name = readCString(base + (u32)v + 2, 1024);
        if (!printableName(m.name)) break;
      }
      if (!room.take(lib.size() + m.name.size())) return warn("İçe aktarma tablosu olağandışı büyük, kalanı okunmadı");
      imports.push_back(std::move(m));
    }
  }
}

void Image::parseDelayImports(u32 rva, u32) {
  ReadLimit room = nameLimit(*this);
  for (u32 i = 0; i < 1024; i++) {
    u32 d[8]{};
    if (!read(base + rva + (u64)i * 32, d)) break;
    if (!d[1]) break;
    // Eski biçimde alanlar RVA değil doğrudan VA'dır.
    u32 sub = (d[0] & 1) ? 0 : (u32)base;
    std::string lib = readCString(base + (d[1] - sub), 256);
    if (!printableName(lib)) break;
    int ps = ptrSize();
    for (u32 k = 0; k < 65536; k++) {
      u64 v = 0;
      if (!readPtr(base + (d[4] - sub) + (u64)k * ps, v) || !v) break;
      if (imports.size() >= kMostImports) return warn("İçe aktarma tablosu olağandışı büyük, kalanı okunmadı");
      Import m;
      m.dll = lib;
      m.delay = true;
      m.iat = base + (d[3] - sub) + (u64)k * ps;
      if (v >> (ps * 8 - 1)) {
        m.byOrdinal = true;
        m.ordinal = (u16)v;
        m.name = ordinalName(lib, m.ordinal, x64);
        if (m.name.empty()) m.name = std::format("#{}", m.ordinal);
      } else {
        m.name = readCString(base + (u32)((u32)v - sub) + 2, 1024);
        if (!printableName(m.name)) break;
      }
      if (!room.take(lib.size() + m.name.size())) return warn("İçe aktarma tablosu olağandışı büyük, kalanı okunmadı");
      imports.push_back(std::move(m));
    }
  }
}

void Image::parseExports(u32 rva, u32 size) {
  IMAGE_EXPORT_DIRECTORY d{};
  if (!read(base + rva, d)) return;
  u32 nf = std::min<u32>(d.NumberOfFunctions, 65536), nn = std::min<u32>(d.NumberOfNames, 65536);
  std::vector<Export> all(nf);
  ReadLimit room = nameLimit(*this);
  for (u32 i = 0; i < nf; i++) {
    u32 f = 0;
    if (!read(base + d.AddressOfFunctions + (u64)i * 4, f)) break;
    all[i].ordinal = d.Base + i;
    if (!f) continue;
    all[i].va = base + f;
    if (f >= rva && f - rva < size)
      if (std::string to = readCString(base + f, 512); room.take(to.size())) all[i].forwarder = std::move(to);
  }
  std::vector<Export> extra;
  for (u32 i = 0; i < nn; i++) {
    u32 n = 0;
    u16 o = 0;
    if (!read(base + d.AddressOfNames + (u64)i * 4, n) || !read(base + d.AddressOfNameOrdinals + (u64)i * 2, o)) break;
    if (o >= nf || !all[o].va) continue;
    std::string s = readCString(base + n, 4096);
    if (!room.take(s.size() + all[o].forwarder.size())) {
      warn("Dışa aktarma tablosu olağandışı büyük, kalanı okunmadı");
      break;
    }
    if (!printableName(s)) continue;
    if (all[o].name.empty()) all[o].name = std::move(s);
    else extra.push_back({std::move(s), all[o].forwarder, all[o].ordinal, all[o].va});  // aynı adrese ikinci ad
  }
  for (auto& e : all)
    if (e.va) exports.push_back(std::move(e));
  exports.insert(exports.end(), extra.begin(), extra.end());
}

void Image::parseRelocs(u32 rva, u32 size) {
  u64 p = base + rva, e = p + std::min<u64>(size, mem.size());
  while (p + 8 <= e) {
    u32 page = 0, len = 0;
    if (!read(p, page) || !read(p + 4, len) || len < 8 || len > 0x10000) break;
    for (u32 i = 8; i + 2 <= len; i += 2) {
      u16 v = 0;
      if (!read(p + i, v)) break;
      int t = v >> 12;
      if (t == IMAGE_REL_BASED_HIGHLOW || t == IMAGE_REL_BASED_DIR64) relocs.push_back(page + (v & 0xFFF));
    }
    p += len;
  }
  std::sort(relocs.begin(), relocs.end());
}

void Image::parseTls(u32 rva) {
  u64 cb = 0;
  if (!readPtr(base + rva + 3 * ptrSize(), cb) || !cb) return;
  for (int i = 0; i < 64; i++) {
    u64 f = 0;
    if (!readPtr(cb + (u64)i * ptrSize(), f) || !f) break;
    if (!isCode(f)) break;
    tlsCallbacks.push_back(f);
  }
}

void Image::parseLoadConfig(u32 rva, u32 size) {
  u32 sz = 0;
  if (!read(base + rva, sz)) return;
  sz = std::max(sz, size);
  auto ptr = [&](u32 off32, u32 off64) {
    u64 v = 0;
    u32 off = x64 ? off64 : off32;
    if (off + (u32)ptrSize() <= sz) readPtr(base + rva + off, v);
    return v;
  };
  securityCookie = ptr(0x3C, 0x58);
  guardCheckPtr = ptr(0x48, 0x70);
  guardDispatchPtr = ptr(0x4C, 0x78);
  u64 table = ptr(0x50, 0x80), count = ptr(0x54, 0x88);
  u32 flags = 0;
  u32 fo = x64 ? 0x90 : 0x58;
  if (fo + 4 <= sz) read(base + rva + fo, flags);
  if (table && count && count < 4000000) {
    u32 stride = 4 + ((flags >> 28) & 0xF);
    guardFunctions.reserve((size_t)count);
    for (u64 i = 0; i < count; i++) {
      u32 r = 0;
      if (!read(table + i * stride, r)) break;
      if (r < mem.size()) guardFunctions.push_back(r);
    }
  }
}

void Image::parseDebug(u32 rva, u32 size) {
  for (u32 i = 0; i < std::min(size / 28u, 64u); i++) {
    IMAGE_DEBUG_DIRECTORY d{};
    if (!read(base + rva + (u64)i * sizeof(d), d)) break;
    if (d.Type == 16) reproducible = true;  // IMAGE_DEBUG_TYPE_REPRO
    if (d.Type != IMAGE_DEBUG_TYPE_CODEVIEW || !d.AddressOfRawData) continue;
    struct {
      u32 sig;
      GUID g;
      u32 age;
    } cv{};
    if (!read(base + d.AddressOfRawData, cv) || cv.sig != 'SDSR') continue;
    pdbPath = readCString(base + d.AddressOfRawData + 24, 1024);
    pdbGuid = std::format("{:08X}{:04X}{:04X}", cv.g.Data1, cv.g.Data2, cv.g.Data3);
    for (u8 b : cv.g.Data4) pdbGuid += std::format("{:02X}", b);
    pdbGuid += std::format("{:X}", cv.age);
  }
}

void Image::parseUnwind(u32 rva, u32 size) {
  u32 n = std::min<u32>(size / 12, 4000000);
  unwind.reserve(n);
  for (u32 i = 0; i < n; i++) {
    u32 e[3]{};
    if (!read(base + rva + (u64)i * 12, e)) break;
    if (!e[0] || e[1] <= e[0] || e[1] > mem.size()) continue;
    UnwindEntry u{e[0], e[1], e[0], 0, 0, 0};
    u32 info = e[2];
    // Zincirleme kayıtları asıl fonksiyona kadar izle.
    for (int depth = 0; depth < 32; depth++) {
      if (info & 1) {  // başka bir RUNTIME_FUNCTION'a işaret ediyor
        u32 p[3]{};
        if (!read(base + (info & ~1u), p)) break;
        u.root = p[0];
        info = p[2];
        continue;
      }
      u8 h[4]{};
      if (!read(base + info, h) || ((h[0] & 7) != 1 && (h[0] & 7) != 2)) break;
      if (!u.info) u.info = info;
      int fl = h[0] >> 3;
      u32 tail = info + 4 + ((h[2] + 1u) & ~1u) * 2;
      if (fl & 4) {
        u32 p[3]{};
        if (!read(base + tail, p)) break;
        u.root = p[0];
        info = p[2];
        continue;
      }
      if (fl & 3) {
        read(base + tail, u.handler);
        u.handlerData = tail + 4;
      }
      break;
    }
    unwind.push_back(u);
  }
  std::sort(unwind.begin(), unwind.end(), [](auto& a, auto& b) { return a.begin < b.begin; });
}

static std::string resourceTypeName(u32 id) {
  switch (id) {
    case 1: return "CURSOR";
    case 2: return "BITMAP";
    case 3: return "ICON";
    case 4: return "MENU";
    case 5: return "DIALOG";
    case 6: return "STRING";
    case 9: return "ACCELERATOR";
    case 10: return "RCDATA";
    case 11: return "MESSAGETABLE";
    case 12: return "GROUP_CURSOR";
    case 14: return "GROUP_ICON";
    case 16: return "VERSION";
    case 24: return "MANIFEST";
    default: return std::format("#{}", id);
  }
}

void Image::parseResources(u32 rva, u32) {
  u64 root = base + rva;
  auto label = [&](u32 id, bool type) -> std::string {
    if (!(id & 0x80000000)) return type ? resourceTypeName(id) : std::format("{}", id);
    u16 n = 0;
    u64 p = root + (id & 0x7FFFFFFF);
    if (!read(p, n) || n > 1024) return "?";
    std::wstring w(n, 0);
    const u8* s = at(p + 2, (size_t)n * 2);
    if (!s) return "?";
    std::memcpy(w.data(), s, (size_t)n * 2);
    return toUtf8(w);
  };
  size_t budget = 20000;  // döngüsel ya da şişirilmiş ağaçlara karşı
  u64 seen = 0;           // üst üste binen dev kaynakların her birinde bütün dosya yeniden taranmasın
  std::function<void(u32, int, std::string, std::string)> walk = [&](u32 off, int depth, std::string type, std::string nm) {
    IMAGE_RESOURCE_DIRECTORY d{};
    if (depth > 2 || !read(root + off, d)) return;
    u32 n = (u32)d.NumberOfNamedEntries + d.NumberOfIdEntries;
    for (u32 i = 0; i < n && budget; i++) {
      budget--;  // başta: iç içe çağrı sıfırladıktan sonra azaltmak sayacı taşırırdı
      u32 e[2]{};
      if (!read(root + off + sizeof(d) + (u64)i * 8, e)) return;
      std::string t = type, m = nm;
      if (depth == 0) t = label(e[0], true);
      if (depth == 1) m = label(e[0], false);
      if (e[1] & 0x80000000) {
        walk(e[1] & 0x7FFFFFFF, depth + 1, t, m);
      } else {
        u32 de[4]{};
        if (!read(root + e[1], de)) continue;
        Resource r{t, m, depth == 2 ? e[0] : 0, de[0], de[1], 0};
        if (const u8* p = at(base + r.rva, r.size)) {
          if ((seen += r.size) <= mem.size() * 2ull) r.entropy = entropyOf({p, r.size});
          if (t == "VERSION" && version.empty()) parseVersion(r.rva, r.size);
          if (t == "MANIFEST" && manifest.empty()) manifest.assign((const char*)p, std::min<u32>(r.size, 65536));
        }
        resources.push_back(std::move(r));
      }
    }
  };
  walk(0, 0, "", "");
}

void Image::parseVersion(u32 rva, u32 size) {
  // VS_VERSIONINFO: iç içe {uzunluk, değer uzunluğu, tür, UTF-16 anahtar, değer, çocuklar}
  const u8* d = at(base + rva, size);
  if (!d) return;
  auto rd16 = [&](size_t o) -> u16 { return o + 2 <= size ? (u16)(d[o] | d[o + 1] << 8) : 0; };
  std::function<void(size_t, size_t, int)> block = [&](size_t o, size_t end, int depth) {
    while (o + 6 < end && depth < 6) {
      size_t len = rd16(o), vlen = rd16(o + 2), type = rd16(o + 4);
      if (len < 6 || o + len > end) return;
      std::wstring key;
      size_t p = o + 6;
      while (p + 2 <= o + len && rd16(p)) key += (wchar_t)rd16(p), p += 2;
      p = (p + 2 + 3) & ~(size_t)3;
      if (depth == 3 && type == 1) {
        std::wstring val;
        for (size_t k = 0; k < vlen && p + k * 2 + 2 <= o + len && rd16(p + k * 2); k++) val += (wchar_t)rd16(p + k * 2);
        if (!val.empty()) version.emplace_back(toUtf8(key), toUtf8(val));
      } else {
        size_t c = p + (type == 1 ? vlen * 2 : vlen);
        block((c + 3) & ~(size_t)3, o + len, depth + 1);
      }
      o = (o + len + 3) & ~(size_t)3;
    }
  };
  block(0, size, 0);
}

void Image::parseRich() {
  const std::vector<u8>& f = live ? mem : file;
  if (f.size() < 0x80) return;
  u32 lfanew = 0;
  std::memcpy(&lfanew, f.data() + 0x3C, 4);
  size_t lim = std::min<size_t>(lfanew, f.size());
  for (size_t o = 0x80; o + 8 <= lim; o += 4) {
    if (std::memcmp(f.data() + o, "Rich", 4) != 0) continue;
    u32 key = 0;
    std::memcpy(&key, f.data() + o + 4, 4);
    std::vector<RichItem> r;
    for (size_t p = o; p >= 0x80 + 8; p -= 8) {
      u32 a = 0, b = 0;
      std::memcpy(&a, f.data() + p - 8, 4);
      std::memcpy(&b, f.data() + p - 4, 4);
      a ^= key, b ^= key;
      if (a == 0x536E6144) break;  // "DanS"
      if (a || b) r.push_back({(u16)(a >> 16), (u16)a, b});
    }
    std::reverse(r.begin(), r.end());
    rich = std::move(r);
    return;
  }
}

void Image::computeHashes() {
  std::span<const u8> d = live ? std::span<const u8>(mem) : std::span<const u8>(file);
  md5 = hashHex(BCRYPT_MD5_ALGORITHM, d);
  sha1 = hashHex(BCRYPT_SHA1_ALGORITHM, d);
  sha256 = hashHex(BCRYPT_SHA256_ALGORITHM, d);
  // imphash: "dll.fonksiyon" listesinin MD5'i (pefile ile aynı kural)
  std::string s;
  for (auto& i : imports) {
    if (i.delay) continue;
    std::string dn = lower(i.dll);
    for (const char* ext : {".dll", ".ocx", ".sys"})
      if (dn.ends_with(ext)) dn.resize(dn.size() - 4);
    std::string fn = i.name[0] == '#' ? std::format("ord{}", i.ordinal) : lower(i.name);
    if (!s.empty()) s += ',';
    s += dn + "." + fn;
  }
  if (!s.empty()) imphash = hashHex(BCRYPT_MD5_ALGORITHM, {(const u8*)s.data(), s.size()});
}

// ---------------------------------------------------------------- açıklamalar

std::string Image::buildDate() const {
  if (!timestamp) return "yazılmamış";
  const std::time_t v = (std::time_t)timestamp;
  std::tm t{};
  if (reproducible || gmtime_s(&t, &v) || v > std::time(nullptr) + 86400 || t.tm_year < 92) return "bilinmiyor (tarih yerine derleme özeti yazılmış)";
  return std::format("{:04}-{:02}-{:02} {:02}:{:02} UTC", t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min);
}

std::string Image::subsystemName() const {
  if (kind == Library) return std::format("{} nesne", members.size());
  if (kind != Pe) return kind == Raw ? "başlığı yok" : "bağlanmamış";
  switch (subsystem) {
    case IMAGE_SUBSYSTEM_NATIVE: return "Sürücü / yerel";
    case IMAGE_SUBSYSTEM_WINDOWS_GUI: return "Pencereli (GUI)";
    case IMAGE_SUBSYSTEM_WINDOWS_CUI: return "Konsol";
    case IMAGE_SUBSYSTEM_EFI_APPLICATION:
    case IMAGE_SUBSYSTEM_EFI_BOOT_SERVICE_DRIVER:
    case IMAGE_SUBSYSTEM_EFI_RUNTIME_DRIVER: return "EFI";
    default: return std::format("Bilinmiyor ({})", subsystem);
  }
}

std::string Image::compilerGuess() const {
  if (managed) return ".NET (C# / VB)";
  if (kind == Raw) return "Bilinmiyor";
  if (!madeBy.empty()) return madeBy;
  if (kind != Pe && !rich.empty()) {  // nesne dosyalarında derleyicinin sürümü yazar
    const auto r = std::max_element(rich.begin(), rich.end(), [](auto& a, auto& b) { return std::pair(a.tool() != "ASM", a.count) < std::pair(b.tool() != "ASM", b.count); });
    const std::string t = r->tool(), v = r->studio();
    return "Microsoft " + (t.empty() ? "derleyicisi" : t == "ASM" ? "Assembly" : t) + (v.empty() ? "" : ", " + v);
  }
  auto has = [&](std::string_view n) {
    return std::any_of(sections.begin(), sections.end(), [&](auto& s) { return s.name == n; });
  };
  const std::string_view all((const char*)mem.data(), mem.size());
  // İmzalar yalnız derleyicinin koyduğu yerde aranır; metin olarak geçmesi yetmez.
  auto sectionStarts = [&](std::string_view sig) {
    for (auto& s : sections)
      if (s.rva < all.size() && all.substr(s.rva, sig.size()) == sig) return true;
    return false;
  };
  if (sectionStarts("\xff Go build ID: \"") || sectionStarts("\xff Go buildinf:")) return "Go";
  for (size_t k = 0; (k = all.find("/rustc/", k)) != all.npos; k++) {
    size_t n = 0;
    while (n < 40 && k + 7 + n < all.size() && isxdigit((unsigned char)all[k + 7 + n])) n++;
    if (n == 40) return "Rust";
  }
  if (overlaySize && file.size() > 4096) {
    std::string_view tail((const char*)file.data() + file.size() - 4096, 4096);
    if (tail.find("MEI\014\013\012\013\016") != tail.npos) return "Python (PyInstaller ile paketlenmiş)";
  }
  if (rich.empty() && (has("CODE") || has(".itext")) && (all.find("Borland") != all.npos || all.find("Embarcadero") != all.npos)) return "Delphi / C++Builder";
  auto uses = [&](std::string_view n) { return std::any_of(imports.begin(), imports.end(), [&](auto& m) { return m.dll.size() >= n.size() && _strnicmp(m.dll.c_str(), n.data(), n.size()) == 0; }); };
  if (rich.empty() && (uses("libstdc++") || uses("libgcc_s_") || uses("libwinpthread") || uses("libc++") || all.find("GCC: (") != all.npos || (linkMajor == 2 && has(".idata") && (has(".bss") || has(".CRT"))))) return "GCC / MinGW";
  if (!rich.empty() || linkMajor >= 6) {
    std::string v = std::format("Microsoft Visual C++ (linker {}.{:02})", linkMajor, linkMinor);
    if (linkMajor == 14) v += linkMinor >= 50 ? ", Visual Studio 2026" : linkMinor >= 30 ? ", Visual Studio 2022" : linkMinor >= 20 ? ", Visual Studio 2019" : linkMinor >= 10 ? ", Visual Studio 2017" : ", Visual Studio 2015";
    return v;
  }
  return "Bilinmiyor";
}

// Rich kaydındaki ürün numaraları (Ghidra'nın ms_pe_rich_products.xml tablosundan). 0x104'ten sonrası bütün yeni
// sürümlerde ortaktır; Visual Studio sürümü derleme numarasından anlaşılır.
std::string RichItem::tool() const {
  struct T { u16 id; const char* tool; };
  static const T t[] = {{0x02, "IMP"}, {0x04, "LNK"}, {0x06, "RES"}, {0x0A, "C"}, {0x0B, "C++"}, {0x0F, "ASM"}, {0x15, "C"}, {0x16, "C++"}, {0x19, "IMP"}, {0x1C, "C"}, {0x1D, "C++"}, {0x3D, "LNK"}, {0x3F, "EXP"}, {0x40, "ASM"}, {0x45, "RES"},
                        {0x5A, "LNK"}, {0x5C, "EXP"}, {0x5D, "IMP"}, {0x5E, "RES"}, {0x5F, "C"}, {0x60, "C++"}, {0x6D, "C"}, {0x6E, "C++"}, {0x78, "LNK"}, {0x7A, "EXP"}, {0x7B, "IMP"}, {0x7C, "RES"}, {0x7D, "ASM"}, {0x83, "C"},
                        {0x84, "C++"}, {0x91, "LNK"}, {0x92, "EXP"}, {0x93, "IMP"}, {0x94, "RES"}, {0x95, "ASM"}, {0x9A, "RES"}, {0x9B, "EXP"}, {0x9C, "IMP"}, {0x9D, "LNK"}, {0x9E, "ASM"}, {0xAA, "C"}, {0xAB, "C++"}, {0xC9, "RES"},
                        {0xCA, "EXP"}, {0xCB, "IMP"}, {0xCC, "LNK"}, {0xCD, "ASM"}, {0xCE, "C"}, {0xCF, "C++"}, {0xDB, "RES"}, {0xDC, "EXP"}, {0xDD, "IMP"}, {0xDE, "LNK"}, {0xDF, "ASM"}, {0xE0, "C"}, {0xE1, "C++"}, {0xFF, "RES"},
                        {0x100, "EXP"}, {0x101, "IMP"}, {0x102, "LNK"}, {0x103, "ASM"}, {0x104, "C"}, {0x105, "C++"}, {0x106, "CVTCIL C"}, {0x107, "CVTCIL C++"}, {0x108, "LTCG C"}, {0x109, "LTCG C++"}, {0x10A, "LTCG MSIL"}, {0x10B, "POGO I C"},
                        {0x10C, "POGO I C++"}, {0x10D, "POGO C"}, {0x10E, "POGO C++"}};
  for (auto& x : t)
    if (x.id == product) return x.tool;
  return "";
}
std::string RichItem::studio() const {
  if (product < 2) return "";
  if (product <= 0x16) return product == 2 ? "Visual C++ 5.0" : "Visual C++ 6.0";
  if (product <= 0x45) return "Visual Studio 2002";
  if (product <= 0x60) return "Visual Studio 2003";
  if (product <= 0x7D) return "Visual Studio 2005";
  if (product <= 0x99) return build >= 30729 ? "Visual Studio 2008 SP1" : "Visual Studio 2008";
  if (product <= 0xC8) return build >= 40219 ? "Visual Studio 2010 SP1" : "Visual Studio 2010";
  if (product <= 0xDA) return "Visual Studio 2012";
  if (product <= 0xFE) return "Visual Studio 2013";
  return build < 25000 ? "Visual Studio 2015" : build < 27500 ? "Visual Studio 2017" : build < 30400 ? "Visual Studio 2019" : build < 35700 ? "Visual Studio 2022" : "Visual Studio 2026";
}

std::string Image::objectSummary() const {
  std::map<std::string, u32> n;
  for (auto& r : rich) {
    const std::string t = r.tool();
    if (t.ends_with("C++")) n["C++"] += r.count;
    else if (t.ends_with("C")) n["C"] += r.count;
    else if (t == "ASM") n["Assembly"] += r.count;
  }
  std::string s;
  for (const char* k : {"C++", "C", "Assembly"})
    if (n.count(k)) s += (s.empty() ? "" : ", ") + std::to_string(n[k]) + " " + k;
  return s;
}

// ---------------------------------------------------------------- isim çözme

// DbgHelp'in çözücüsü tek iş parçacıklıdır ve iç içe adlarda özyineler: en kötü kalıp harf başına 330 bayt yığın ister. Taşmayı
// kendi yutar ama yığının koruma sayfası gider, sonraki taşma programı çökertir. Eldeki yığına sığmayacak ad bu yüzden geniş
// yığınlı ayrı bir iş parçacığında çözülür. MSVC'nin kendisi 4096 harften uzun ad yazmaz, yerine özetini koyar
static std::string undname(const std::string& s, DWORD flags) {
  static std::mutex one;
  struct Job {
    const char* name;
    DWORD flags, n;
    char out[8192];
  } j;
  auto solve = [](void* p) -> DWORD {
    Job& j = *(Job*)p;
    j.n = UnDecorateSymbolName(j.name, j.out, sizeof j.out, j.flags);
    return 0;
  };
  if (s.size() > 4096) return "";
  std::lock_guard lk(one);
  j.name = s.c_str(), j.flags = flags, j.n = 0;
  ULONG_PTR low = 0, high = 0;
  GetCurrentThreadStackLimits(&low, &high);
  if (s.size() * 400 + (64 << 10) < (ULONG_PTR)&low - low) solve(&j);
  else if (const HANDLE t = CreateThread(nullptr, 8 << 20, solve, &j, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr)) WaitForSingleObject(t, INFINITE), CloseHandle(t);
  return j.n && j.out[0] != '?' ? std::string(j.out, j.n) : "";
}

// DbgHelp baştaki alt çizgiyi atar: "RNvCs1_3orn4main", "ZN4core3fmt5write17h0123456789abcdefE"
static std::string rustName(const std::string& s) {
  if (s.size() < 8 || !((s[0] == 'R' && strchr("NICMXYB", s[1])) || s.starts_with("ZN")) || s.find_first_of("0123456789") == s.npos) return "";
  return demangleItanium("_" + s.substr(0, s.find(".llvm.")));
}

std::string undecorate(const std::string& s) { return undname(s, UNDNAME_COMPLETE); }

std::string demangle(const std::string& s, bool nameOnly) {
  if (const std::string r = rustName(s); !r.empty()) return r;
  if (s.starts_with("_Z") || s.starts_with("__Z") || s.starts_with("_R")) {
    const size_t k = s.rfind('@');  // stdcall eki
    std::string params, r = demangleItanium(k != s.npos && k && s.find_first_not_of("0123456789", k + 1) == s.npos ? s.substr(0, k) : s, &params);
    if (!r.empty()) return nameOnly ? r : r + params;
  }
  // __vectorcall: ad@@16
  if (const size_t k = s.rfind("@@"); k != s.npos && k && k + 2 < s.size() && s[0] != '?' && s.find_first_not_of("0123456789", k + 2) == s.npos) return s.substr(0, k);
  // 32 bit C adları: _ad@12 (stdcall), @ad@8 (fastcall)
  if (s.size() > 3 && (s[0] == '_' || s[0] == '@') && std::isdigit((u8)s.back()))
    if (const size_t k = s.rfind('@'); k > 1 && k != s.npos && s.find_first_not_of("0123456789", k + 1) == s.npos) return s.substr(1, k - 1);
  if (s.empty() || s[0] != '?') return s;
  const std::string n = undname(s, nameOnly ? UNDNAME_NAME_ONLY : UNDNAME_COMPLETE);
  return n.empty() ? s : prettyName(n);
}

// "a<b<c>,d>" içindeki şablon parametrelerini özyineli ayırıp varsayılanları atar. closed: '<' ise ve kapanıyorsa 1
static std::string shorten(std::string_view s, const char* closed, int depth) {
  if (depth > 100) return std::string(s);  // binlerce kat iç içe yazılmış ad yığını taşırmasın
  std::string out;
  size_t looked = 0;
  bool own = false;  // out içinde "std::" geçti
  for (size_t i = 0; i < s.size();) {
    if (!closed[i] || (i && s[i - 1] == '<') || (i >= 8 && s.substr(i - 8, 8) == "operator")) { out += s[i++]; continue; }
    int d = 0;
    size_t j = i, from = i + 1;
    std::vector<std::string> v;
    auto take = [&] {
      std::string_view x = s.substr(from, j - from);
      while (!x.empty() && x.back() == ' ') x.remove_suffix(1);
      while (!x.empty() && x.front() == ' ') x.remove_prefix(1);
      v.push_back(shorten(x, closed + (x.data() - s.data()), depth + 1)), from = j + 1;
    };
    for (;; j++) {
      const char c = s[j];
      if (c == '<' || c == '(') d++;
      else if (c == ')' || (c == '>' && s[j - 1] != '-')) {
        if (--d == 0) break;
      } else if (c == ',' && d == 1) take();
    }
    take();
    auto dflt = [&] {
      for (const char* p : {"std::allocator<", "std::default_delete<", "std::less<", "std::hash<", "std::equal_to<", "std::char_traits<"})
        if (v.back().rfind(p, 0) == 0) return true;
      return false;
    };
    if (v.size() > 1 && dflt()) {
      if (!own) own = out.find("std::", looked > 4 ? looked - 4 : 0) != out.npos, looked = out.size();
      while (own && v.size() > 1 && dflt()) v.pop_back();
    }
    // std::basic_string<char> -> std::string, <wchar_t> -> std::wstring
    const bool narrow = v.size() == 1 && v[0] == "char";
    const size_t q = narrow || (v.size() == 1 && v[0] == "wchar_t") ? out.find_last_of(" ,<(:") : out.npos;
    if (q != out.npos && q >= 4 && !out.compare(q - 4, 5, "std::") && !out.compare(q + 1, 6, "basic_")) {
      out.replace(q + 1, 6, narrow ? "" : "w");
    } else {
      out += '<';
      for (size_t k = 0; k < v.size(); k++) out += (k ? "," : "") + v[k];
      out += '>';
    }
    i = j + 1;
  }
  return out;
}
std::string shortStd(const std::string& s) {
  if (s.find("std::") == s.npos || s.find('<') == s.npos) return s;
  std::string closed(s.size(), 0);
  std::vector<size_t> open;
  for (size_t i = 0; i < s.size(); i++) {
    if (s[i] == '<' || s[i] == '(') open.push_back(i);
    else if (!open.empty() && (s[i] == ')' || (s[i] == '>' && s[i - 1] != '-'))) closed[open.back()] = s[open.back()] == '<', open.pop_back();
  }
  return shorten(s, closed.data(), 0);
}
std::string prettyName(const std::string& s) {
  if (const std::string r = rustName(s); !r.empty()) return r;
  return shortStd(s);
}

std::string demangleType(const std::string& s) {
  // ".?AVFoo@@" : tür tanımlayıcı. "??_7Foo@@6B@" (vftable) biçimine sokup adı ayıklıyoruz.
  if (s.size() < 5 || s.rfind(".?A", 0) != 0) return s;
  std::string body = s.substr(4);
  // MSVC 6 anonim ad alanı: "@?%yol\dosya.cpp123456@" -> "@?A0x123456@"
  for (size_t pos = body.find("@?%"); pos != std::string::npos; pos = body.find("@?%", pos + 1)) {
    const size_t end = body.find('@', pos + 3);
    if (end == std::string::npos) break;
    size_t dig = end;
    while (dig > pos + 3 && std::isdigit((u8)body[dig - 1])) dig--;
    const std::string id = dig < end ? body.substr(dig, end - dig) : "0";
    body.replace(pos, end - pos + 1, "@?A0x" + id + "@");
  }
  std::string d = demangle("??_7" + body + "6B@");
  size_t k = d.rfind("::`vftable'");
  if (k == std::string::npos) return s;
  d.resize(k);
  if (d.rfind("const ", 0) == 0) d = d.substr(6);
  return d;
}

}  // namespace nester
