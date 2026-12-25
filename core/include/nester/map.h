// Neşter - fonksiyon haritası: kim kimi çağırıyor, hangi yol nereye çıkıyor, her fonksiyon ne yapıyor
#pragma once
#include "nester/decompiler.h"
#include "nester/graph.h"

namespace nester {

enum class EdgeKind : u8 {
  Call,      // doğrudan çağrı
  Tail,      // sonunda oraya atlıyor
  Virtual,   // sanal metot çağrısı
  Table,     // fonksiyon tablosundan çağrı
  Callback,  // başka bir fonksiyona parametre olarak veriyor (CreateThread, RegisterClass, qsort ...)
  Address,   // adresini alıyor, nerede çağrıldığı belli değil
  Slot,      // kurduğu nesnenin sanal tablosunda duruyor
  Handler,   // hata olursa çalışan bloğu (catch, __except ...)
};
NESTER_API const char* edgeKindName(EdgeKind k);

struct MapEdge {
  u32 from = 0, to = 0;  // Program::funcs indeksleri
  EdgeKind kind = EdgeKind::Call;
  u32 count = 1;    // kaç yerden
  u64 at = 0;       // ilk yer
  std::string via;  // Callback: fonksiyonun verildiği ad ("CreateThread")
};

// Fonksiyonun yaptığı bir iş: çağrının Türkçe karşılığı (data/gorevler.txt)
struct Step {
  u64 at = 0;
  std::string text;
  u8 weight = 1;  // 0 ayrıntı, 1 olağan, 2 önemli, 3 dikkat çekici
  std::string api;
  const ApiTag* tag = nullptr;
};
// Bilinmeyen ad için text boş kalır.
NESTER_API Step describeCall(const Program& p, const CallUse& u);

enum class FuncKind : u8 { Normal, Empty, Thunk, Wrapper, Constant, Getter, Setter, Ctor, Dtor, Virtual, Startup, Library };
NESTER_API const char* funcKindName(FuncKind k);

struct FuncInfo {
  FuncKind kind = FuncKind::Normal;
  std::string role;    // tek cümlelik görev
  bool guess = false;  // görev, kodun biçimine bakılarak tahmin edildi
  std::vector<Step> steps;              // adres sırasıyla
  std::vector<const ApiTag*> tags;      // kendi çağırdığı API'lerin konuları, çoktan aza
  std::vector<const ApiTag*> deepTags;  // çağırdığı fonksiyonlar üzerinden ulaştığı öteki konular
  std::vector<u32> strings;             // Program::strings indeksleri
  std::vector<CallUse> calls;           // bütün çağrıları, argümanlarıyla
  std::vector<std::pair<u64, std::string>> builtStrings;
  std::string proto;     // C imzası
  int depth = -1;        // başlangıç noktalarından uzaklık; -1: ulaşılan yol bulunamadı
  i32 via = -1;          // o yolun son kenarı (FunctionMap::edges)
  u32 loops = 0, branches = 0, lines = 0;
  bool xorLoop = false;   // döngüde xor'layıp belleğe yazıyor (kodlar ya da çözer)
  bool hashLoop = false;  // döngüde yazmadan karıştırıyor (özet, sağlama)
  float score = 0;       // önem puanı
};

struct MapRoot {
  u32 func = 0;
  std::string why;  // "main", "dışa aktarılan fonksiyon", "TLS geri çağrısı"
};

class NESTER_API FunctionMap {
 public:
  // Bütün fonksiyonları C'ye çevirip çağrılarını okur. Uzun sürebilir; cancel true olursa nullptr döner.
  static std::unique_ptr<FunctionMap> build(const Program& p, const Signatures& s, const ClassMap* c,
                                            const Program::Progress& progress = {}, const std::atomic<bool>* cancel = nullptr);

  std::vector<FuncInfo> info;   // Program::funcs ile aynı sırada
  std::vector<MapEdge> edges;   // from'a, sonra at'e göre sıralı
  std::vector<MapRoot> roots;   // önem sırasıyla

  std::span<const MapEdge> out(u32 f) const;
  std::span<const u32> in(u32 f) const;  // kenar numaraları
  // En kısa yol: kenar numaraları. Yol yoksa boş.
  std::vector<u32> path(u32 from, u32 to) const;
  std::vector<u32> pathTo(u32 f) const;  // başlangıç noktasından
  // Adında verilen metin geçen API'yi kullanan fonksiyonlar (büyük/küçük harf ayrımı yok)
  std::vector<std::pair<u32, u64>> usersOf(const std::string& api) const;
  // Önem puanına göre
  std::vector<u32> ranking() const;

 private:
  std::vector<u32> outAt_, inAt_, in_;
};

// Bir fonksiyonun çevresi: onu çağıranlar solda, çağırdıkları sağda
struct CallGraph {
  struct Node {
    i32 func = -1;    // Program::funcs
    std::string api;  // func < 0 ise içe aktarılan API
    std::string title, note;
    int dist = 0;     // negatif: çağıran tarafı
    bool more = false;  // sığmadığı için açılmayan komşuları var
  };
  std::vector<Node> nodes;  // Graph::nodes ile aynı sırada; 0 ortadaki
  Graph g;                  // kind: EdgeKind
};
struct CallGraphOptions {
  int up = 2, down = 3;
  bool apis = true;      // API'ler de düğüm olur
  bool library = false;  // derleyici ve kitaplık fonksiyonları gösterilsin mi
  size_t maxNodes = 120;
  // Metnin genişliği ve satır yüksekliği; arayüz kendi yazı tipine göre verir
  std::function<float(const std::string&)> width;
  float lineH = 16;
};
NESTER_API CallGraph callGraph(const Program& p, const FunctionMap& m, u32 center, const CallGraphOptions& o = {});
NESTER_API std::string callGraphSvg(const Program& p, const FunctionMap& m, u32 center, const CallGraphOptions& o = {});

}  // namespace nester
