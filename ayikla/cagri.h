// Duran programın bir fonksiyonunu istenen değerlerle çağırma. Programın kendi iş parçacığı ödünç alınır: hâli saklanır, küçük bir köprü
// değerleri yazmaçlara ve yığına koyup fonksiyonu çağırır; dönünce sonuç okunur, iş parçacığı kaldığı yere geri konur. Çağrı sürerken
// öteki iş parçacıkları bekler. Sonuç K olayıyla bildirilir:
//   K dondu MS TID yazmaçlar xmm'ler st0|- hata değer      değer: "sayı;tür;gösterdiği" (nokta::look)
//   K istisna MS TID kod adres a b                         fonksiyonun yakalamadığı istisna
//   K birakildi MS TID adres 1|0                           vazgeçildi; 1: iş parçacığı bir bekleyişte, dönüşü ona bağlı
//   K bitti MS TID                                         iş parçacığı fonksiyonun içinde sona erdi
#pragma once
#include <string>
#include <vector>

#include "nokta.h"

namespace cagri {
using nokta::Addr;
using nokta::u32;
using nokta::u64;
using nokta::u8;

struct Request {
  Addr fn = 0;
  u64 gpr[16] = {};       // x86 sırası: ax cx dx bx sp bp si di r8..r15
  u8 xmm[16][16] = {};
  u32 gprs = 0, xmms = 0;  // hangileri verildi
  std::vector<Addr> stack;  // dönüş adresinin hemen üstündeki sözcükten başlayarak
  char look = 'v';          // dönüş değerinin türü
  bool fresh = false;       // programın iş parçacığı yerine yeni bir tane
};

bool memory(size_t size, Addr& at, std::string& err);  // değerler için programın içinde sıfırlanmış yer
bool start(const Request& r, std::string& err);         // her şeyi hazırlar; programı çağıran sürdürür
bool drop(std::string& err);                            // duran programda bitmemiş çağrıdan vazgeçer
void release();                                         // öteki iş parçacıkları da çalışsın
bool fault();                                           // durmanın nedeni çağrıyı bitiren istisnaysa çağrıyı kapatır
bool inBridge(Addr a);                                  // köprü sayfalarından birinde
std::vector<std::pair<Addr, size_t>> areas();            // programda ayırdığımız yerler: adresi, boyu
void onEvent(const DEBUG_EVENT& e);
void threadGone(DWORD tid);
void processGone();

void ended();  // ana.cpp'nin verdiği: durma nedeni çağrının bitmesi
}  // namespace cagri
