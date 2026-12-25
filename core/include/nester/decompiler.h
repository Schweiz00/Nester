// Neşter - fonksiyon imzaları ve C kodu üretimi
#pragma once
#include "nester/api.h"
#include "nester/classes.h"
#include "nester/overrides.h"
#include "nester/program.h"

#include <atomic>
#include <mutex>
#include <optional>

namespace nester {

struct ParamInfo {
  enum Kind : u8 { Gpr, Xmm, Stack };
  Kind kind = Gpr;
  i32 where = 0;  // yazmaç numarası ya da girişteki [sp + where]
  u8 size = 0;    // bayt
  bool isFloat = false;
  bool array = false;            // gösterdiği yerde art arda elemanlar var
  i32 extent = 0;                // işaretçi: gösterdiği yerden erişilen bayt; 0 bilinmiyor, -1 sınırsız
  bool keeps = true;             // çağrı bittikten sonra da adresi kullanabilir
  bool filler = false;           // fonksiyon okumuyor; yalnız çağrı kuralının sırası için duruyor
  u8 no = 0, part = 0, parts = 0;  // Go: kaynaktaki kaçıncı parametrenin (1'den) kaçıncı parçası; parts 0: bölünmemiş
  char dir = 0;                  // o: gösterdiği yer yalnız yazılır, b: okunup yazılır, i: yalnız okunur, 0: bilinmiyor
  i8 lenArg = -1;                // gösterdiği yerin boyu: bu sıradaki parametre * lenMul bayt; -1: lenMul bayt
  bool lenPtr = false;
  u32 lenMul = 0;
  std::string code, type, name;  // API veritabanından, bilinen prototipten ya da refine() sonucundan; yoksa boş
};

// Go'da fonksiyon birden çok değer döndürebilir: ilkinden sonrakiler
struct ResultInfo {
  bool isFloat = false;
  u8 where = 0;  // yazmaç: 0-15, ondalıkta 0-14 (xmm)
  u8 size = 8;
  std::string code, type;
};

struct Signature {
  std::vector<ParamInfo> params;
  std::vector<ResultInfo> more;
  u8 retSize = 0;  // 0: void
  bool retFloat = false;
  bool inXmm = false;  // x86: ondalık sonuç st(0) yerine xmm0'da (yalnız program içindeki, birlikte derlenmiş fonksiyonlarda)
  std::string retCode, retType;
  u32 pops = 0;     // x86: çağrılanın yığından attığı bayt
  char conv = 'x';  // x: x64, g: Go (x64), c: cdecl, s: stdcall, t: thiscall, f: fastcall, u: özel yazmaçlar
  bool varargs = false;
  bool known = false;     // kaynağı veritabanı / bilinen prototip (tahmin değil)
  bool user = false;      // kullanıcının bildirimi: parametre adları olduğu gibi yazılır
  bool exact = false;     // süslü C++ adından okundu: tipler tahmin değil
  bool guessed = false;   // hedef bilinmiyor; argümanlar çağrı yerine bakılarak tahmin edilecek
  bool noreturn = false;
};

struct VCall;
// Programdaki bütün fonksiyonların parametre ve dönüş bilgisini birlikte (çağrı grafiği üzerinden) çıkarır.
class NESTER_API Signatures {
 public:
  Signatures();
  ~Signatures();
  static std::unique_ptr<Signatures> build(const Program& p, const ClassMap* classes = nullptr);
  const Signature& of(u64 func) const;          // bilinmeyen adres için boş imza
  Signature forImport(u32 index) const;         // Image::imports indeksi
  static Signature forApi(const ApiProto& a, bool x64);
  // Kullanıcının bildirimi, fonksiyonun bilinen yazmaç ve yığın yerlerine oturtulmuş
  static Signature fromProto(const ApiProto& a, bool x64, const Signature& now);
  // Kullanıcının imzaları hesaplananların önüne geçer; başka iş parçacıkları okurken de değiştirilebilir
  void setUser(std::unordered_map<u64, Signature> m);
  // refine() öncesinde: kesin imza olarak yazar ki çağıranlara yayılsın. Eskisi inferred() için saklanır.
  void teach(u64 func, const Signature& g);
  const Signature& inferred(u64 func) const;  // kullanıcınınkine bakmadan
  // Bütün fonksiyonları bir kez çözüp öğrenilen parametre / dönüş tiplerini imzalara işler; sanal çağrıların hedefini
  // sınıflardan bulur. Çağrılmasa da olur, çağrılırsa C çıktısı belirgin biçimde iyileşir.
  void refine(const ClassMap* classes);
  // Sınıfın sanal tablosundaki girişin ortak imzası (geçersiz kılan bütün sınıflara bakılır)
  std::optional<Signature> virtualOf(const ClassMap& c, int cls, int table, int slot) const;
  const Signature* virtualAt(u64 callVa) const;  // hedefi bilinen sanal çağrı ya da tablo çağrısı
  // Sabit fonksiyon tablosundaki hedefler (step 0: tek hücre)
  static std::vector<u64> tableTargets(const Program& p, u64 table, u32 step);
  std::span<const u64> targetsAt(u64 callVa) const;  // dolaylı çağrının gidebileceği fonksiyonlar
  bool floatAt(u64 callVa) const { return st0_.count(callVa) != 0; }  // x86: hedefi bilinmeyen çağrının x87 sonucu kullanılıyor
  i32 popsAt(u64 callVa) const {  // x86: imzası bilinmeyen çağrının yığından attığı bayt; bulunamadıysa -1
    auto it = pops_.find(callVa);
    return it == pops_.end() ? -1 : it->second;
  }
  // Fonksiyonun (çağırdıklarıyla birlikte) dokunmadığı geçici yazmaçlar: derleyici bunlarda çağrı boyunca değer tutabilir
  u64 keptBy(u64 func) const {
    auto it = kept_.find(func);
    return it == kept_.end() ? 0 : it->second;
  }

 private:
  friend struct SigBuilder;
  std::unordered_map<u64, Signature> map_, virt_, base_;  // base_: teach() öncesindekiler
  std::unordered_map<u64, std::vector<u64>> targets_;
  std::unordered_map<u64, i32> pops_;
  std::unordered_set<u64> st0_;
  std::unordered_map<u64, u64> kept_;
  std::vector<std::vector<VCall>> vcalls_;  // fonksiyon sırası -> hedefinin yolu bilinen dolaylı çağrılar
  std::vector<std::unordered_map<u64, i32>> imports_;  // fonksiyon sırası -> yazmaçtan yapılan içe aktarma çağrıları
  std::unordered_map<u64, i32> sure_;                  // sınıf tablosundan kesin bilinen atılan baytlar
  std::vector<u64> settle();  // x86: çağrılanların attığı baytları şimdiki imzalarla yeniden çözer; sonucu değişen çağrılar
  const Program* P = nullptr;
  std::atomic<const std::unordered_map<u64, Signature>*> user_ = nullptr;
  std::vector<std::unique_ptr<const std::unordered_map<u64, Signature>>> userKept_;  // okuyan kalmış olabilir: silinmez
  std::mutex userLock_;
};

enum class Tok : u8 { Text, Keyword, Type, Number, String, Comment, Func, Global, Var, Label, Field, Live };  // Live: çalışırken görülen değer

struct CodeToken {
  u32 pos = 0, len = 0;
  Tok kind = Tok::Text;
  u64 ref = 0;   // Func / Global: adres
  int var = -1;  // Var: fonksiyon içi değişken numarası; Number: değerin boyu (ref: değeri)
  u64 at = 0;    // çağrının adı: çağrı komutunun adresi
};

struct CodeLine {
  std::string text;
  std::vector<CodeToken> tokens;
  u64 va = 0;  // satırı üreten ilk komut (yoksa 0)
  u8 run = 0;  // dosya çalıştırıldıysa: 1 bu satır yürüdü, 2 yürümedi, 0 bilinmiyor
};

struct FieldUse {
  i64 offset = 0;
  u8 size = 0;
  bool write = false, isFloat = false;
};

// Kodda görülen bir çağrı, argümanlarıyla
struct CallUse {
  struct Arg {
    std::string text;     // C metni
    u64 value = 0;        // sabit ya da adres
    bool known = false;   // value geçerli
  };
  u64 at = 0;             // çağrı komutu
  u64 func = 0;           // programdaki hedef
  i32 import = -1;        // ya da içe aktarma
  std::string name;
  std::vector<Arg> args;
  bool tail = false;
};

struct NESTER_API Decompiled {
  bool ok = false;
  bool second = false;  // kod ikinci motordan (engine.h)
  std::string error;
  std::vector<CodeLine> lines;
  Signature sig;
  unsigned long crash = 0;              // iç hata kodu (sıfır: yok)
  std::string broken;                   // iç denetimin bulduğu ilk tutarsızlık
  int gotos = 0, asmLines = 0;          // kalite göstergeleri
  std::vector<std::string> warnings;    // emin olunamayan yerler
  std::vector<FieldUse> thisFields;     // ilk parametre üzerinden erişilen alanlar
  std::vector<CallUse> calls;           // adres sırasıyla
  struct VarInfo {
    int id = -1;            // CodeToken::var
    std::string key;        // düzenlemeler arasında değişmeyen adı (Overrides::locals)
    std::string name, type;
    int param = -1;         // kaçıncı parametre
  };
  std::vector<VarInfo> vars;
  std::vector<std::pair<std::string, std::string>> structs;  // bu fonksiyonda çıkarılan yapılar: adı, C bildirimi (boşluklarıyla)
  std::vector<std::pair<u64, std::string>> builtStrings;  // yığında parça parça kurulan metinler: komut adresi, metin
  std::string text() const;
};

struct DecompileOptions {
  bool compilable = false;  // adları ve tipleri doğrudan derlenebilir C'ye çevirir (doğrulama testi için)
  bool plain = false;       // yalnız okunurluk için yapılan sadeleştirmeleri atlar
  bool check = false;       // iç denetim: her adımdan sonra ara dil doğrulanır (Decompiled::broken)
  int ir = 0;               // C yerine ara dil dökümü: 1 ham, 2 SSA, 3 sadeleştirilmiş
};

NESTER_API Decompiled decompile(const Program& p, const Signatures& s, const ClassMap* c, const Function& f, const DecompileOptions& o = {});

}  // namespace nester
