#include "nester/knowledge.h"

#include <windows.h>

#include <shlobj.h>

#include "nester/diff.h"
#include "nester/session.h"

namespace nester {

// ---------------------------------------------------------------- bilinen fonksiyonlar

namespace {
std::string unescape(std::string_view t) {
  std::string r;
  for (size_t i = 0; i < t.size(); i++) {
    if (t[i] != '\\' || i + 1 >= t.size()) { r += t[i]; continue; }
    const char c = t[++i];
    if (c == 'n') r += '\n';
    else if (c == 't') r += '\t';
    else if (c == 'r') r += '\r';
    else if (c == 'u' && i + 4 < t.size()) r += (char)strtoul(std::string(t.substr(i + 1, 4)).c_str(), nullptr, 16), i += 4;
    else r += c;
  }
  return r;
}
}  // namespace

std::wstring userFolder() {
  static const std::wstring dir = [] {
    wchar_t env[MAX_PATH] = {};
    if (const DWORD n = GetEnvironmentVariableW(L"NESTER_KLASOR", env, MAX_PATH); n && n < MAX_PATH) return std::wstring(env);
    PWSTR p = nullptr;
    std::wstring d;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &p))) d = p;
    CoTaskMemFree(p);
    return d + L"\\Neşter";
  }();
  return dir;
}
std::wstring KnownFunctions::path() { return userFolder() + L"\\bilinen.txt"; }
// Satır: ÖZET KOMUT \t ad \t bildirim \t yorum \t dosya (JSON kaçışlı)
bool KnownFunctions::load(const std::wstring& file) {
  std::vector<u8> d;
  std::string err;
  if (!readFile(file, d, err)) return false;
  const std::string_view s((const char*)d.data(), d.size());
  for (size_t i = 0; i < s.size();) {
    const size_t j = std::min(s.find('\n', i), s.size());
    std::string_view ln = s.substr(i, j - i);
    i = j + 1;
    std::vector<std::string> f;
    for (size_t k = 0; k <= ln.size();) {
      const size_t t = std::min(ln.find('\t', k), ln.size());
      f.push_back(unescape(ln.substr(k, t - k)));
      k = t + 1;
    }
    char* e = nullptr;
    const u64 h = strtoull(f[0].c_str(), &e, 16);
    if (f.size() < 5 || !h || *e != ' ' || f[1].empty()) continue;
    all_[h] = {f[1], f[2], f[3], f[4], (u32)atoi(e + 1)};
  }
  return true;
}
bool KnownFunctions::save(const std::wstring& file) const {
  std::string s;
  for (auto& [h, e] : all_) s += std::format("{:016X} {}\t{}\t{}\t{}\t{}\n", h, e.insns, jsonEscape(e.name), jsonEscape(e.proto), jsonEscape(e.comment), jsonEscape(e.file));
  SHCreateDirectoryExW(nullptr, file.substr(0, file.rfind(L'\\')).c_str(), nullptr);
  return writeFile(file, s);
}
bool KnownFunctions::learn(const Program& p) {
  bool ch = false;
  const auto o = p.overrides();
  for (auto& f : p.funcs) {
    if (f.thunk || f.library || f.blocks.empty() || !p.isUserNamed(f.va)) continue;
    size_t n = 0;
    const u64 h = functionHash(p, f, &n);
    if (n < kLeast) continue;
    const auto it = all_.find(h);
    Entry e{p.symbol(f.va), "", p.comment(f.va), p.img->name, (u32)n};
    if (auto q = o->protos.find(f.va); q != o->protos.end()) e.proto = q->second;
    if (it != all_.end()) {
      if (it->second.name == e.name && it->second.proto == e.proto && it->second.comment == e.comment) continue;
      e.file = it->second.file;
    }
    all_[h] = std::move(e), ch = true;
  }
  return ch;
}
bool KnownFunctions::forget(u64 h, const std::string& name) {
  const auto it = all_.find(h);
  if (it == all_.end() || it->second.name != name) return false;
  return all_.erase(it), true;
}
const KnownFunctions::Entry* KnownFunctions::find(u64 h) const {
  auto it = all_.find(h);
  return it == all_.end() ? nullptr : &it->second;
}

// ---------------------------------------------------------------- eski sürümden aktarma

namespace {
struct Insns {
  std::vector<u64> at, code;
};
// b'deki komut -> a'daki karşılığı. Kod aynıysa sıra sıraya; değilse çevresiyle birlikte tek yerde geçen komutlar
std::unordered_map<u64, u64> mapInsns(const Insns& a, const Insns& b) {
  std::unordered_map<u64, u64> r;
  if (a.code == b.code) {
    for (size_t i = 0; i < b.at.size(); i++) r[b.at[i]] = a.at[i];
    return r;
  }
  auto key = [](const Insns& x, size_t i) {
    u64 h = 7;
    for (size_t k = i ? i - 1 : 0; k <= i + 1 && k < x.code.size(); k++) h = (h ^ x.code[k]) * 0xFF51AFD7ED558CCDull, h ^= h >> 29;
    return h + (i == 0) + 2 * (i + 1 == x.code.size());
  };
  std::unordered_map<u64, std::pair<size_t, int>> ia;
  for (size_t i = 0; i < a.code.size(); i++) ia[key(a, i)].first = i, ia[key(a, i)].second++;
  std::unordered_map<u64, int> nb;
  for (size_t i = 0; i < b.code.size(); i++) nb[key(b, i)]++;
  for (size_t i = 0; i < b.code.size(); i++) {
    const u64 k = key(b, i);
    if (auto it = ia.find(k); nb[k] == 1 && it != ia.end() && it->second.second == 1) r[b.at[i]] = a.at[it->second.first];
  }
  return r;
}
}  // namespace

TransferResult Session::transfer(const Session& old, const ProgramDiff& d) {
  TransferResult t;
  const Program &A = *program, &B = *old.program;
  const auto from = B.overrides();
  auto to = std::make_shared<Overrides>(*A.overrides());
  Edit batch;
  batch.kind = Edit::Batch;
  auto name = [&](u64 va, const std::string& n, size_t& count) {
    if (n.empty() || A.isUserNamed(va) || A.symbol(va) == n) return;
    batch.parts.push_back({Edit::Name, va, "", n, {}, {}, nullptr, nullptr, false, {}}), count++;
  };
  // Tipler: burada olmayanlar
  if (from->types && !from->types->empty()) {
    auto u = to->types ? std::make_shared<UserTypes>(*to->types) : std::make_shared<UserTypes>(img->x64);
    std::string e;
    for (auto& x : from->types->list())
      if (!u->find(x.name) && u->add(x.text, e)) t.types++;
    to->types = std::move(u);
  }
  std::map<u64, std::map<u64, int>> dataVotes;  // eskideki veri adresi -> yenideki adaylar
  auto wanted = [&](u64 va) { return !B.img->isCode(va) && (B.isUserNamed(va) || from->globals.count(va)); };
  for (size_t a = 0; a < d.toB.size() && a < A.funcs.size(); a++) {
    if (d.toB[a] < 0) continue;
    const Function &fa = A.funcs[a], &fb = B.funcs[(size_t)d.toB[a]];
    if (B.isUserNamed(fb.va)) name(fa.va, B.symbol(fb.va), t.functions);
    if (auto it = from->protos.find(fb.va); it != from->protos.end() && !to->protos.count(fa.va)) to->protos[fa.va] = it->second, t.protos++;
    Insns ia, ib;
    functionCode(A, fa, ia.at, ia.code), functionCode(B, fb, ib.at, ib.code);
    const auto pairs = mapInsns(ia, ib);
    auto there = [&](u64 va) {
      if (va == fb.va) return fa.va;
      auto it = pairs.find(va);
      return it == pairs.end() ? u64{0} : it->second;
    };
    for (auto& b : fb.blocks)
      for (auto& r : B.remarks(b.start, b.end)) {
        const u64 at = r.user ? there(r.va) : 0;
        if (!at || !A.comment(at).empty()) continue;
        batch.parts.push_back({Edit::Comment, at, "", r.text, {}, {}, nullptr, nullptr, false, {}}), t.comments++;
      }
    for (auto it = from->locals.lower_bound({fb.va, ""}); it != from->locals.end() && it->first.first == fb.va; ++it) {
      std::string k = it->first.second;
      if (const size_t dot = k.find('.'); dot != k.npos) {
        const u64 at = there(B.img->base + strtoull(k.c_str(), nullptr, 16));
        if (!at) continue;
        k = std::format("{:X}", at - img->base) + k.substr(dot);
      } else if (k[0] == 's' && ia.code != ib.code) {
        continue;  // yığın düzeni değişmiş olabilir
      }
      if (to->locals.emplace(std::pair(fa.va, k), it->second).second) t.locals++;
    }
    for (auto it = from->numbers.lower_bound({fb.va, 0}); it != from->numbers.end() && it->first.first < fb.end(); ++it)
      if (const u64 at = there(it->first.first)) to->numbers.emplace(std::pair(at, it->first.second), it->second);
    // Veri adları: aynı komutun iki sürümde gösterdiği yer aynıdır
    for (auto& [y, x] : pairs) {
      x86::Insn p, q;
      if (!B.decode(y, p) || !A.decode(x, q) || p.nops != q.nops) continue;
      for (int k = 0; k < p.nops; k++) {
        const bool mem = p.op[k].absMem() && q.op[k].absMem();
        if (!mem && !(p.op[k].isImm() && q.op[k].isImm())) continue;
        const u64 v = (u64)p.op[k].imm, w = (u64)q.op[k].imm;
        if (img->contains(w) && B.img->contains(v) && wanted(v)) dataVotes[v][w]++;
      }
    }
  }
  for (auto& [v, c] : dataVotes) {
    const auto best = std::max_element(c.begin(), c.end(), [](auto& x, auto& y) { return x.second < y.second; });
    int all = 0;
    for (auto& [w, n] : c) all += n;
    if (best->second * 4 < all * 3) continue;  // dörtte üçü aynı yeri göstermeli
    if (B.isUserNamed(v)) name(best->first, B.symbol(v), t.data);
    if (auto it = from->globals.find(v); it != from->globals.end() && to->globals.emplace(best->first, it->second).second) t.data++;
  }
  if (!t.total()) return t;
  to->resolve(img->x64, knownClasses());
  Edit e;
  e.kind = Edit::Type, e.typesWas = A.overrides(), e.typesNow = to;
  batch.parts.push_back(std::move(e));
  apply(batch, true);
  undo_.push_back(std::move(batch)), redo_.clear();
  return t;
}

}  // namespace nester
