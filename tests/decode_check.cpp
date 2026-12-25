// Disassembler testi: "dumpbin /disasm" çıktısındaki her satırı kendi çözücümüzle karşılaştırır.
// Kullanım: decode_check <x86|x64> <dumpbin çıktısı> [gösterilecek örnek sayısı]
#include <cstdio>
#include <fstream>
#include <iostream>

#include "nester/x86.h"
using namespace nester;

namespace {
struct Tok {
  std::string s;
  u64 v = 0;
  bool num = false;
};

bool isIdent(char c) { return isalnum((unsigned char)c) || c == '_' || c == '?' || c == '@' || c == '$'; }

// İki yazım biçimini ortak bir sözcük dizisine indirger. masm: sayılar "0FFh" biçiminde.
std::vector<Tok> lex(const std::string& t, bool masm, bool branch) {
  std::vector<Tok> r;
  for (size_t i = 0; i < t.size();) {
    char c = t[i];
    if (c == ' ' || c == '\t') { i++; continue; }
    if (!isIdent(c)) { r.push_back({std::string(1, c)}); i++; continue; }
    size_t j = i;
    while (j < t.size() && isIdent(t[j])) j++;
    std::string w = t.substr(i, j - i);
    for (char& ch : w) ch = (char)tolower(ch);
    i = j;
    if (w == "ptr" || w == "offset" || w == "byte" || w == "word" || w == "dword" || w == "qword" || w == "tbyte" || w == "xmmword" ||
        w == "ymmword" || w == "zmmword" || w == "mmword" || w == "fword" || w == "oword" || w == "real4" || w == "real8" || w == "real10" ||
        w == "short" || w == "far" || w == "near" || w == "bcst")
      continue;
    Tok k{w};
    bool longHex = masm && w.size() >= 9 && w.back() == 'h' && w.find_first_not_of("0123456789abcdef") == w.size() - 1;
    if (isdigit((unsigned char)w[0]) || longHex) {
      char* end = nullptr;
      if (masm) {
        bool hex = w.back() == 'h' || branch;
        std::string d = w.back() == 'h' ? w.substr(0, w.size() - 1) : w;
        k.v = strtoull(d.c_str(), &end, hex ? 16 : 10);
        k.num = *end == 0;
      } else {
        k.v = strtoull(w.c_str(), &end, 0);
        k.num = *end == 0;
      }
    }
    r.push_back(k);
  }
  return r;
}

// Aynı değerin 8/16/32/64 bitlik işaretli ya da işaretsiz yazımları eşit sayılır.
bool sameValue(u64 a, u64 b) {
  for (int n : {8, 4, 2, 1}) {
    u64 m = maskOf(n), t = a & m;
    if (t != (b & m)) continue;
    u64 sx = (u64)signExt(t, n);
    if ((a == t || a == sx || a == (sx & 0xFFFFFFFF)) && (b == t || b == sx || b == (sx & 0xFFFFFFFF))) return true;
  }
  return false;
}

const std::unordered_map<std::string, std::string> kSame = {
    {"fwait", "wait"}, {"sal", "shl"}, {"icebp", "int1"}, {"xchg8b", "cmpxchg8b"}, {"fstcw", "fnstcw"}, {"fstsw", "fnstsw"},
    {"movabs", "mov"}, {"pushfd", "pushf"}, {"popfd", "popf"}, {"iretd", "iret"}, {"loopz", "loope"}, {"loopnz", "loopne"},
    {"retn", "ret"}, {"syscall", "syscall"}, {"fcmovnbe", "fcmovnbe"}, {"aamb", "aam"}, {"aadb", "aad"}, {"jmpf", "jmp"}, {"callf", "call"}, {"rdsspq", "rdssp"}, {"rdsspd", "rdssp"}};

std::string canon(const std::string& s) {
  auto it = kSame.find(s);
  return it == kSame.end() ? s : it->second;
}
}  // namespace

int main(int argc, char** argv) {
  if (argc < 3) return 2;
  bool x64 = std::string(argv[1]) == "x64";
  size_t show = argc > 3 ? strtoul(argv[3], nullptr, 10) : 30;
  std::ifstream f(argv[2]);
  std::string ln;
  size_t total = 0, lenBad = 0, txtBad = 0, undec = 0, junk = 0;
  std::map<std::string, std::pair<size_t, std::string>> cat;
  while (std::getline(f, ln)) {
    // "  0000000180001000: 48 83 EC 28        sub         rsp,28h"
    size_t c = ln.find(": ");
    if (c == ln.npos || c > 20 || ln.size() < c + 5 || ln[0] != ' ') continue;
    u64 va = strtoull(ln.c_str(), nullptr, 16);
    std::vector<u8> b;
    size_t i = c + 2;
    while (i + 1 < ln.size() && isxdigit((unsigned char)ln[i]) && isxdigit((unsigned char)ln[i + 1]) && (i + 2 >= ln.size() || ln[i + 2] == ' ')) {
      b.push_back((u8)strtoul(ln.substr(i, 2).c_str(), nullptr, 16));
      i += 3;
    }
    if (b.empty() || i >= ln.size()) continue;
    std::string txt = ln.substr(i);
    size_t a = txt.find_first_not_of(' ');
    if (a == txt.npos) continue;
    txt = txt.substr(a);
    while (!txt.empty() && (txt.back() == ' ' || txt.back() == '\r')) txt.pop_back();
    if (txt.rfind("??", 0) == 0 || txt[0] == '?') { junk++; continue; }
    // Komutun anlamını değiştirmeyen önek adları
    for (const char* pre : {"ht ", "hnt ", "rep ", "repe ", "repne ", "bnd "})
      if (txt.rfind(pre, 0) == 0 && txt.find("movs") == txt.npos && txt.find("stos") == txt.npos && txt.find("scas") == txt.npos && txt.find("cmps") == txt.npos)
        txt = txt.substr(txt.find_first_not_of(' ', strlen(pre)));
    total++;
    x86::Insn in;
    std::vector<u8> pad = b;
    pad.resize(b.size() + 16, 0x90);
    bool ok = x86::decode(pad.data(), pad.size(), va, x64, in);
    std::string mine = x86::format(in);
    std::string mn = txt.substr(0, txt.find(' '));
    auto note = [&](const std::string& kind) {
      auto& e = cat[kind + " " + mn];
      if (!e.first++) {
        std::string hx;
        for (u8 x : b) hx += std::format("{:02X} ", x);
        e.second = std::format("{:X}: {}| {} | {}", va, hx, txt, mine);
      }
    };
    if (!ok) { undec++; note("COZULEMEDI"); continue; }
    if (in.len != b.size()) { lenBad++; note("UZUNLUK"); continue; }
    bool br = in.flow == x86::Flow::Jump || in.flow == x86::Flow::Call || in.flow == x86::Flow::CondJump;
    br = br && in.nops && in.op[0].type == x86::OT::Rel;
    auto A = lex(txt, true, br), B = lex(mine, false, false);
    // Fark sayılmayan yazım ayrıntıları
    auto tidy = [&](std::vector<Tok>& v) {
      std::vector<Tok> r;
      for (size_t k = 0; k < v.size(); k++) {
        if ((v[k].s == "cs" || v[k].s == "ds" || v[k].s == "ss" || v[k].s == "es") && k + 1 < v.size() && v[k + 1].s == ":") { k++; continue; }
        // "-0x10" -> "+0xFFFF...F0"; sıfır sapma "+0" yazılmamış sayılır
        if (v[k].s == "-" && k + 1 < v.size() && v[k + 1].num) { Tok n = v[k + 1]; n.v = 0 - n.v; r.push_back({"+"}); r.push_back(n); k++; continue; }
        if (v[k].s == "+" && k + 1 < v.size() && v[k + 1].num && v[k + 1].v == 0 && k) { k++; continue; }
        r.push_back(v[k]);
      }
      v = r;
      for (auto& t : v) if (!t.num) t.s = canon(t.s);
    };
    tidy(A), tidy(B);
    using namespace x86;
    if (in.mn == I_int3 && A.size() == 2 && A[0].s == "int" && A[1].v == 3) continue;
    // dumpbin örtük al/ax/eax/rax hedefini de yazar: "mul rax,rcx"
    if ((in.mn == I_mul || in.mn == I_div || in.mn == I_idiv || (in.mn == I_imul && in.nops == 1)) && A.size() == B.size() + 2) A.erase(A.begin() + 1, A.begin() + 3);
    if (in.mn == I_xchg && in.nops == 2 && A.size() == B.size()) {
      auto key = [](const std::vector<Tok>& v) {
        std::vector<std::string> k;
        for (auto& t : v) k.push_back(t.num ? std::to_string(t.v) : t.s);
        std::sort(k.begin(), k.end());
        return k;
      };
      if (key(A) == key(B)) continue;
    }
    // Dizi komutlarında yalnız ad ve boyut karşılaştırılır; dumpbin örtük işlenenleri değişik yazar.
    if (in.mn == I_movs || in.mn == I_stos || in.mn == I_lods || in.mn == I_scas || in.mn == I_cmps || in.mn == I_ins || in.mn == I_outs) {
      int sz = 0;
      for (int k = 0; k < in.nops; k++) if (in.op[k].isMem()) sz = in.op[k].size;
      const char* want = sz == 1 ? "byte" : sz == 2 ? "word" : sz == 4 ? "dword" : "qword";
      if (txt.find(mnemonicName(in.mn)) != txt.npos && txt.find(std::string(" ") + want) != txt.npos) continue;
    }
    if (in.mn == I_xlat || in.mn == I_outs || in.mn == I_ins || mine.rfind("monitorx", 0) == 0 || mine.rfind("mwaitx", 0) == 0) continue;
    // cmpltsd x,y == cmpsd x,y,1
    if ((in.mn == I_cmpss || in.mn == I_cmpsd || in.mn == I_cmpps || in.mn == I_cmppd) && !A.empty()) {
      static const char* const pr[] = {"eq", "lt", "le", "unord", "neq", "nlt", "nle", "ord", "eq_uq", "nge", "ngt", "false", "neq_oq", "ge", "gt", "true"};
      std::string base = mnemonicName(in.mn), suf = base.substr(3);
      u64 im = (u64)in.op[in.nops - 1].imm;
      if (im < 16 && A[0].s == (in.vex ? "v" : "") + std::string("cmp") + pr[im] + suf) {
        A[0].s = B[0].s;
        B.resize(B.size() - 2);
      }
    }
    if ((in.mn == I_pmovmskb || in.mn == I_movmskps || in.mn == I_movmskpd || in.mn == I_pextrw) && A.size() == B.size() && A.size() > 1) A[1] = B[1];
    bool same = A.size() == B.size();
    if (same)
      for (size_t k = 0; k < A.size() && same; k++) {
        if (A[k].num && B[k].num) same = sameValue(A[k].v, B[k].v);
        else same = A[k].s == B[k].s;
      }
    if (!same) { txtBad++; note("METIN"); }
  }
  printf("komut %zu | cozulemeyen %zu | uzunluk farki %zu | metin farki %zu | dumpbin de cozemedi %zu\n", total, undec, lenBad, txtBad, junk);
  std::vector<std::pair<std::string, std::pair<size_t, std::string>>> v(cat.begin(), cat.end());
  std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.first > b.second.first; });
  for (size_t k = 0; k < v.size() && k < show; k++) printf("%7zu %-22s %s\n", v[k].second.first, v[k].first.c_str(), v[k].second.second.c_str());
  return 0;
}
