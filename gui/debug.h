// Neşter arayüzü - hata ayıklayıcı sayfalarının öteki sayfalarla paylaştıkları
#pragma once
#include "app.h"
#include "nester/debugger.h"

namespace app {

extern Worker debugWork;            // motorla konuşan işler; sırayla

void pumpDebug();                   // her karede: program durduysa görüntüsünü ister, bittiyse kaydeder
bool debugKeys();                   // F2 F4 F5 F7 F8 F9 F12; true: tuş kullanıldı
void debugMenu(u64 va);             // sağ tık menüsündeki bölüm
void debugStart(bool automatic);    // sorar ve başlatır
bool debugAlive();
bool debugPaused();
bool debugBusy();
std::string debugNote();            // durum çubuğu için
u64 pausedAt();                     // durduğu yer dosyanın içindeyse dosyadaki adresi, değilse 0
bool debugMemory(u64 va);           // dosya adresini çalışan programın belleğinde gösterir; çalışmıyorsa false
bool debugTab(const std::string& name);  // alttaki sekmelerden birini açar (senaryolar için)
void debugForAssistant(const Doc& d, bool follow = true);  // yapay zekâ programı başlatacak: sayfa sıfırlanır, seçenekler verilir
void debugForCall(const Doc& d);    // çağırma penceresi başlatacak: başlatma kartına yazılan argümanlar da verilir
void debugEnd();                    // programı kapatır, topladıklarını kaydeder
void allowRun(std::function<void()> then);  // program bu bilgisayarda çalışacak: dosya başına bir kez sorar, izin verilirse sürdürür
std::string whyNotRun();            // bu dosya neden çalıştırılamaz; çalıştırılabilirse boş
std::string runPlace();             // program öteki bilgisayarda çalışacaksa onun adresi
void debugFollow();                 // yapay zekâ yürütecek: kod ya da hata ayıklayıcı sayfası açıksa durduğu yere gider
void leaveDebug(bool wait = false); // dosya kapanıyor: programı kapatır (bağlanılmışsa bırakır), topladıklarını kaydeder

void toggleStop(u64 va);            // kod adresi ya da içe aktarılan API'nin yeri
void toggleStopHere();              // imlecin satırında (F2)
void askStop(u64 va);               // koşul ve günlük yazısıyla
void setStop(u64 va, const std::optional<Overrides::Stop>& s);
bool hasStop(u64 va, bool* on = nullptr);

void drawDebugCode(ImVec2 z, bool c, bool keys);  // code.cpp: hata ayıklayıcının kendi Assembly / C görünümü; keys: harf kısayolları onda

// Eklentiler (plugins.cpp)
std::vector<std::wstring> pluginsToLoad(bool x64);

}  // namespace app
