// Neşter - bellek denetimi: çalışan programların belleğinde, diskteki dosyalarında olmayan kodu bulur.
// Taramayı ayrı bir program yapar (suzgec/, tarayıcıları PE-sieve'den); burada satırları okunur ve anlamları yazılır.
#pragma once
#include <functional>
#include <map>

#include "nester/common.h"

namespace nester {

struct SievePatch {       // modülün dosyasından farklı bir yeri
  u64 rva = 0, size = 0;
  std::string type;       // kanca, adres, int3, dolgu, kod, iat
  std::string func;       // içinde olduğu ya da yerine geçtiği işlev
  u64 to = 0;             // kanca nereye götürüyor
  std::string where;      // oradaki modül (ve işlevi)
  std::string side;       // windows, kendi (programın klasörü), baska; boşsa dosyası olmayan kod
};
struct SieveFinding {
  std::string kind;       // yerine, gizli, kod, acilmis, yama, iat, baslik, parca, esleme, dosyasiz (suzgec/tara.cpp)
  u64 at = 0, size = 0;
  std::string module;     // tam yolu
  std::string dump;       // yazılan dökümün yolu
  std::map<std::string, std::string> more;
  std::vector<SievePatch> patches;
};
struct SieveProcess {
  u32 pid = 0, parent = 0;
  bool x64 = false;
  std::string path, state;  // durum: tamam, izin, yok, sure, coktu, hata
  std::string engine;       // içindeki, çalışırken kod üreten motor (.NET, V8, Java...); yoksa boş
  u64 modules = 0, ms = 0;
  std::vector<SieveFinding> found;
};
// Bulgunun anlamı. level: 3 dosyasında olmayan kod yüklenmiş, 2 şüpheli, 1 büyük olasılıkla olağan, 0 önemsiz
struct SieveNote {
  int level = 0;
  std::string title, text;
};

class NESTER_API SieveScan {
 public:
  std::vector<SieveProcess> list;  // bitenler
  u64 done = 0, total = 0, ms = 0;
  bool over = false;
  std::string broken;                   // yarıda kaldıysa nedeni: vazgecildi, sure, coktu
  bool feed(std::string_view line);     // yardımcının bir satırı (suzgec/satir.h)
  bool empty() const { return list.empty() && !total; }

  static SieveNote note(const SieveProcess& p, const SieveFinding& f);
  static int level(const SieveProcess& p);          // en önemli bulgusu
  static std::string stateText(const SieveProcess& p);  // taranamadıysa nedeni
  std::string text(int least = 1, size_t most = 60) const;  // okunur döküm; least: en az önem
 private:
  std::vector<SieveFinding> open_;      // süreç satırı daha gelmemiş bulgular
};

// Bu bilgisayardaki denetim; arka planda sürer
class NESTER_API Sieve {
 public:
  Sieve();
  ~Sieve();
  Sieve(const Sieve&) = delete;
  // pid 0: bütün süreçler. family: alt süreçleriyle; dump: bulunan kod dosyaya da yazılsın
  bool start(u32 pid, bool family, bool dump, std::string& err);
  void stop();                          // yarıda bırakır; o ana kadar bulunanlar kalır
  bool busy() const;
  bool wait(int ms) const;              // bitene dek bekler; süre dolarsa false
  SieveScan get() const;
  u64 version() const;
  void onChange(std::function<void()> f);  // okuyan iş parçacığından çağrılır

 private:
  struct Impl;
  std::unique_ptr<Impl> i_;
};
NESTER_API std::wstring sieveFolder();   // dökümlerin yazıldığı klasör

}  // namespace nester
