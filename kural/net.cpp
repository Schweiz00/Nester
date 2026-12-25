#include "net.h"

namespace nester::kural {
namespace {

constexpr size_t kLongest = 1024;     // bir adın okunan en uzun hâli
constexpr u32 kMostRows = 1u << 20;  // bir tablodan okunan en çok satır

struct Reader {
  std::span<const u8> d;
  u64 num(size_t at, int n) const {
    u64 v = 0;
    if (at <= d.size() && (size_t)n <= d.size() - at) std::memcpy(&v, d.data() + at, (size_t)n);
    return v;
  }
  // Sıkıştırılmış sayı; okunan bayt sayısı, geçersizse 0
  int packed(size_t at, u32& v) const {
    if (at >= d.size()) return 0;
    const u8 a = d[at];
    if (!(a & 0x80)) return v = a, 1;
    if (!(a & 0x40) && at + 2 <= d.size()) return v = (a & 0x3Fu) << 8 | d[at + 1], 2;
    if (!(a & 0x20) && at + 4 <= d.size()) return v = (a & 0x1Fu) << 24 | (u32)d[at + 1] << 16 | (u32)d[at + 2] << 8 | d[at + 3], 4;
    return 0;
  }
};

std::string wide(const u8* p, size_t bytes) {
  std::wstring w(bytes / 2, 0);
  std::memcpy(w.data(), p, w.size() * 2);
  return toUtf8(w);
}

// Tablo sütunları: 2, 4 sabit boy; S metin, G guid, B blob; küçük harf tek tablo; büyük harf birleşik sıra
struct Column {
  char kind;     // '2' '4' 'S' 'G' 'B' 't' (tablo) 'c' (birleşik)
  u8 bits = 0;   // birleşikte etiketin bit sayısı
  std::vector<int> tables;
};
Column fixed(char k) { return {k, 0, {}}; }
Column table(int t) { return {'t', 0, {t}}; }
Column coded(int bits, std::vector<int> t) { return {'c', (u8)bits, std::move(t)}; }

const std::vector<std::vector<Column>>& layout() {
  static const std::vector<std::vector<Column>> t = [] {
    const auto two = fixed('2'), four = fixed('4'), S = fixed('S'), G = fixed('G'), B = fixed('B');
    const auto typeDefOrRef = coded(2, {2, 1, 0x1B}), hasConstant = coded(2, {4, 8, 0x17});
    const auto hasAttribute = coded(5, {6, 4, 1, 2, 8, 9, 0xA, 0, 0xE, 0x17, 0x14, 0x11, 0x1A, 0x1B, 0x20, 0x23, 0x26, 0x27, 0x28, 0x2A, 0x2C, 0x2B});
    const auto hasMarshal = coded(1, {4, 8}), hasSecurity = coded(2, {2, 6, 0x20}), memberParent = coded(3, {2, 1, 0x1A, 6, 0x1B});
    const auto hasSemantics = coded(1, {0x14, 0x17}), methodDefOrRef = coded(1, {6, 0xA}), forwarded = coded(1, {4, 6});
    const auto implementation = coded(2, {0x26, 0x23, 0x27}), attributeType = coded(3, {6, 0xA}), scope = coded(2, {0, 0x1A, 0x23, 1}), typeOrMethod = coded(1, {2, 6});
    std::vector<std::vector<Column>> v(0x2D);
    v[0x00] = {two, S, G, G, G};
    v[0x01] = {scope, S, S};
    v[0x02] = {four, S, S, typeDefOrRef, table(4), table(6)};
    v[0x03] = {table(4)};
    v[0x04] = {two, S, B};
    v[0x05] = {table(6)};
    v[0x06] = {four, two, two, S, B, table(8)};
    v[0x07] = {table(8)};
    v[0x08] = {two, two, S};
    v[0x09] = {table(2), typeDefOrRef};
    v[0x0A] = {memberParent, S, B};
    v[0x0B] = {two, hasConstant, B};
    v[0x0C] = {hasAttribute, attributeType, B};
    v[0x0D] = {hasMarshal, B};
    v[0x0E] = {two, hasSecurity, B};
    v[0x0F] = {two, four, table(2)};
    v[0x10] = {four, table(4)};
    v[0x11] = {B};
    v[0x12] = {table(2), table(0x14)};
    v[0x13] = {table(0x14)};
    v[0x14] = {two, S, typeDefOrRef};
    v[0x15] = {table(2), table(0x17)};
    v[0x16] = {table(0x17)};
    v[0x17] = {two, S, B};
    v[0x18] = {two, table(6), hasSemantics};
    v[0x19] = {table(2), methodDefOrRef, methodDefOrRef};
    v[0x1A] = {S};
    v[0x1B] = {B};
    v[0x1C] = {two, forwarded, S, table(0x1A)};
    v[0x1D] = {four, table(4)};
    v[0x1E] = {four, four};
    v[0x1F] = {four};
    v[0x20] = {four, two, two, two, two, four, B, S, S};
    v[0x21] = {four};
    v[0x22] = {four, four, four};
    v[0x23] = {two, two, two, two, four, B, S, S, B};
    v[0x24] = {four, table(0x23)};
    v[0x25] = {four, four, four, table(0x23)};
    v[0x26] = {four, S, B};
    v[0x27] = {four, four, S, S, implementation};
    v[0x28] = {four, four, S, implementation};
    v[0x29] = {table(2), table(2)};
    v[0x2A] = {two, two, typeOrMethod, S};
    v[0x2B] = {methodDefOrRef, B};
    v[0x2C] = {table(0x2A), typeDefOrRef};
    return v;
  }();
  return t;
}

// Ara dil komutunun işlenen boyu; switch için -1
int operandSize(u8 a, bool two) {
  if (two) return a == 0x06 || a == 0x07 || a == 0x15 || a == 0x16 || a == 0x1C ? 4 : a >= 0x09 && a <= 0x0E ? 2 : a == 0x12 || a == 0x19 ? 1 : 0;
  if (a == 0x45) return -1;
  if ((a >= 0x0E && a <= 0x13) || a == 0x1F || (a >= 0x2B && a <= 0x37) || a == 0xDE) return 1;
  if (a == 0x21 || a == 0x23) return 8;
  if (a == 0x20 || a == 0x22 || a == 0x27 || a == 0x28 || a == 0x29 || (a >= 0x38 && a <= 0x44) || (a >= 0x6F && a <= 0x75) || a == 0x79 || (a >= 0x7B && a <= 0x81) || a == 0x8C || a == 0x8D || a == 0x8F ||
      (a >= 0xA3 && a <= 0xA5) || a == 0xC2 || a == 0xC6 || a == 0xD0 || a == 0xDD)
    return 4;
  return 0;
}

}  // namespace

Net readNet(const Image& I) {
  Net N;
  const auto [cliRva, cliSize] = I.directory(14);
  const u8* cli = cliRva && cliSize >= 24 ? I.at(I.base + cliRva, 24) : nullptr;
  if (!cli) return N;
  u32 mdRva = 0, mdSize = 0, entryToken = 0;
  std::memcpy(&mdRva, cli + 8, 4), std::memcpy(&mdSize, cli + 12, 4), std::memcpy(&entryToken, cli + 20, 4);
  const u8* md = mdSize >= 20 ? I.at(I.base + mdRva, mdSize) : nullptr;
  if (!md) return N;
  const Reader M{{md, mdSize}};
  if (M.num(0, 4) != 0x424A5342) return N;  // "BSJB"
  const size_t vlen = (size_t)M.num(12, 4);
  if (vlen > 255 || 20 + vlen > mdSize) return N;
  N.version.assign((const char*)md + 16, strnlen((const char*)md + 16, vlen));
  std::span<const u8> tables, strings, us, blob;
  size_t at = 16 + ((vlen + 3) & ~(size_t)3) + 4;
  for (size_t k = 0, n = (size_t)M.num(at - 2, 2); k < n && k < 32 && at + 8 < mdSize; k++) {
    const u32 off = (u32)M.num(at, 4), size = (u32)M.num(at + 4, 4);
    const std::string name((const char*)md + at + 8, strnlen((const char*)md + at + 8, std::min<size_t>(32, mdSize - at - 8)));
    at += 8 + ((name.size() + 4) & ~(size_t)3);
    if (off > mdSize || size > mdSize - off) continue;
    const std::span<const u8> s(md + off, size);
    const i64 file = (i64)I.fileOffset(I.base + mdRva + off).value_or((size_t)-1);
    if ((name == "#~" || name == "#-") && tables.empty()) tables = s;
    else if (name == "#Strings") strings = s;
    else if (name == "#US") us = s, N.usAt_ = (i64)mdRva + off, N.usSize_ = size;
    else if (name == "#Blob") blob = s, N.blobAt = file, N.blobSize = size;
  }
  auto text = [&](u32 k) -> std::string_view {
    if (k >= strings.size()) return {};
    const char* p = (const char*)strings.data() + k;
    return {p, strnlen(p, std::min(kLongest, strings.size() - k))};
  };
  for (size_t k = 1; k < strings.size();) {
    const size_t n = strnlen((const char*)strings.data() + k, strings.size() - k);
    if (n) N.strings.emplace((const char*)strings.data() + k, n);
    k += n + 1;
  }
  for (size_t k = 1; k < us.size();) {
    u32 n = 0;
    const int h = Reader{us}.packed(k, n);
    if (!h || n > us.size() - k - (size_t)h) break;
    if (n > 1) N.userStrings.insert(wide(us.data() + k + h, n - 1));
    k += (size_t)h + n;
  }
  N.ok = true;
  if (tables.size() < 24) return N;
  const Reader T{tables};
  const u8 heap = tables[6];
  const u64 valid = T.num(8, 8);
  u32 rows[64]{};
  size_t p = 24;
  for (int k = 0; k < 64; k++)
    if (valid >> k & 1) rows[k] = (u32)T.num(p, 4), p += 4;
  if (heap & 0x40) p += 4;  // fazladan sözcük
  auto width = [&](const Column& c) {
    switch (c.kind) {
      case '2': return 2;
      case '4': return 4;
      case 'S': return heap & 1 ? 4 : 2;
      case 'G': return heap & 2 ? 4 : 2;
      case 'B': return heap & 4 ? 4 : 2;
      default: {
        u32 most = 0;
        for (const int t : c.tables) most = std::max(most, rows[t]);
        return most >= (1u << (16 - c.bits)) ? 4 : 2;
      }
    }
  };
  size_t base[64]{}, row[64]{};
  for (size_t k = 0; k < 64; k++) {
    if (!rows[k]) continue;
    if (k >= layout().size()) return N;  // bilinmeyen tablo: sonrası okunamaz
    for (auto& c : layout()[k]) row[k] += (size_t)width(c);
    base[k] = p;
    if ((u64)rows[k] * row[k] > tables.size() - std::min(p, tables.size())) return N;
    p += (size_t)rows[k] * row[k];
  }
  auto cell = [&](int t, u32 r, size_t col) {  // r 1'den başlar
    size_t o = base[t] + (size_t)(r - 1) * row[t];
    for (size_t c = 0; c < col; c++) o += (size_t)width(layout()[(size_t)t][c]);
    return (u32)T.num(o, width(layout()[(size_t)t][col]));
  };
  if (rows[0]) N.module = text(cell(0, 1, 1));
  if (rows[0x20]) N.assembly = text(cell(0x20, 1, 7));
  N.types.resize(1), N.methods.resize(1), N.fields.resize(1);
  for (u32 r = 1; r <= std::min(rows[2], kMostRows); r++) N.types.push_back({text(cell(2, r, 2)), text(cell(2, r, 1)), cell(2, r, 4), cell(2, r, 5)});
  for (u32 r = 1; r <= std::min(rows[4], kMostRows); r++) N.fields.push_back(text(cell(4, r, 1)));
  for (u32 r = 1; r <= std::min(rows[6], kMostRows); r++) {
    Net::Method m;
    m.rva = cell(6, r, 0), m.flags = (u16)cell(6, r, 2), m.name = text(cell(6, r, 3));
    u32 n = 0;
    const u32 sig = cell(6, r, 4);
    if (const int h = Reader{blob}.packed(sig, n); h && n <= blob.size() - sig - (size_t)h && n < 4096) m.signature = blob.subspan(sig + (size_t)h, n);
    if (const u8* b = m.rva ? I.at(I.base + m.rva) : nullptr) {
      u32 head = 0;
      if ((*b & 3) == 2) head = 1, m.size = *b >> 2;
      else if (const u8* f = I.at(I.base + m.rva, 12); f && (*f & 3) == 3) head = (u32)(f[1] >> 4) * 4, std::memcpy(&m.size, f + 4, 4), m.handlers = (*f & 8) != 0;
      if (head && I.at(I.base + m.rva + head, m.size))
        if (const auto o = I.fileOffset(I.base + m.rva + head); o && m.size <= I.file.size() - *o) m.body = true, m.code = (i64)*o;
    }
    N.methods.push_back(std::move(m));
  }
  for (u32 t = 1; t < N.types.size(); t++) {
    const u32 end = t + 1 < N.types.size() ? N.types[t + 1].firstMethod : (u32)N.methods.size();
    for (u32 k = std::max(1u, N.types[t].firstMethod); k < end && k < N.methods.size(); k++) N.methods[k].owner = t;
  }
  if (entryToken >> 24 == 6 && (entryToken & 0xFFFFFF) < N.methods.size()) N.entry = (i64)I.fileOffset(I.base + N.methods[entryToken & 0xFFFFFF].rva).value_or((size_t)-1);
  return N;
}

bool Net::type(std::string_view space, std::string_view name) const {
  // Verilmeyen parça aranmaz: özgün işlev de öyle
  return std::any_of(types.begin() + !types.empty(), types.end(), [&](const Type& t) { return (space.empty() || t.space == space) && (name.empty() || t.name == name); });
}
bool Net::method(std::string_view space, std::string_view type, std::string_view name) const {
  for (size_t k = 1; k < methods.size(); k++)
    if (const Method& m = methods[k]; m.owner && m.name == name && types[m.owner].name == type && types[m.owner].space == space) return true;
  return false;
}
bool Net::field(std::string_view space, std::string_view type, std::string_view name) const {
  for (size_t t = 1; t < types.size(); t++) {
    if (types[t].name != type || types[t].space != space) continue;
    const size_t end = t + 1 < types.size() ? types[t + 1].firstField : fields.size();
    for (size_t k = std::max(1u, types[t].firstField); k < end && k < fields.size(); k++)
      if (fields[k] == name) return true;
  }
  return false;
}

bool Net::calls(const Image& I, u32 caller, u32 callee) const {
  if (!caller || caller >= methods.size() || !callee || callee >= methods.size() || !methods[caller].body) return false;
  const Method& m = methods[caller];
  const u8* p = I.file.data() + m.code;
  if ((u64)m.code + m.size > I.file.size()) return false;
  const Reader R{{p, m.size}};
  for (size_t k = 0; k < m.size;) {
    const bool two = p[k] == 0xFE;
    if (two && ++k >= m.size) return false;
    const u8 a = p[k++];
    const int n = operandSize(a, two);
    if (!two && (a == 0x28 || a == 0x6F || a == 0x73) && (u32)R.num(k, 4) == (0x06000000u | callee)) return true;
    if (two && (a == 0x06 || a == 0x07) && (u32)R.num(k, 4) == (0x06000000u | callee)) return true;
    k += n < 0 ? 4 + (size_t)R.num(k, 4) * 4 : (size_t)n;
  }
  return false;
}

std::optional<std::string> Net::userString(const Image& I, u32 token) const {
  const u32 k = token & 0xFFFFFF;
  if (token >> 24 != 0x70 || k >= usSize_) return std::nullopt;
  const u8* d = I.at(I.base + (u64)usAt_, usSize_);
  if (!d) return std::nullopt;
  u32 n = 0;
  const int h = Reader{{d, usSize_}}.packed(k, n);
  if (!h || n > usSize_ - k - (u32)h) return std::nullopt;
  return n > 1 ? wide(d + k + h, n - 1) : std::string();
}

}  // namespace nester::kural
