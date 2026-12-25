// Neşter arayüzü - hata ayıklayıcı sayfasının iç parçaları (debug.cpp ile debugwin.cpp arasında)
#pragma once
#include "debug.h"

namespace app {

// debug.cpp
void act(const char* key, std::function<bool(Debugger&, std::string&)> f);  // motora iş verir; olmazsa nedeni ekranda çıkar
ImU32 meaningColor(DebugMeaning::Kind k);
void liveCode(u64 at, u64 file = 0);  // çalışan programdaki adresin kodu; file: dosyadaki karşılığı (0: kendisi bulur)
void liveMemory(u64 at);
void moved();                         // program yürüyecek: durunca yerine gidilsin
void watchPlace(u64 at, int size, bool reads);  // oraya yazan (reads: okuyan da) komutlar İzlenenler'de listelenir

// debugwin.cpp: x64dbg'nin ayrı pencerelerinde duranlar
void resultsTab(ImVec2 z);            // arama sonuçları
void recordTab(ImVec2 z);             // iz kaydı
void scriptTab(ImVec2 z);             // x64dbg betikleri
void loadScript(const std::wstring& path);
void thingsTab(ImVec2 z);             // tutamaçlar, pencereler, bağlantılar
void modulesTab(ImVec2 z);            // modüller ve adları
void sieveTab(ImVec2 z);              // bellek denetimi (sieve.cpp)
void valuesTab(ImVec2 z);             // izlenen ifadeler ve izlenen bellek yerleri
void eventsButton();                  // "hangi olaylarda dursun" menüsünü açan düğme
void pumpWindows();                   // her karede: sorular, gösterilmek istenen yer, biten kayıt

// Kayıtta seçili adım: yazmaçlar bölümü o anki değerleri gösterir
bool recordStep();
void recordRegisters(ImVec2 z);
bool recordOpen();                    // program kapandıktan sonra da gezilen kayıt
void recordShow(bool on);
size_t recordSize();                  // kayıttaki komut sayısı; kayıt yoksa 0

// Seçenekleri açılır menüde duran düğme; seçilen değişirse true
bool choice(const char* id, int& at, std::initializer_list<const char*> items, const char* tip = nullptr);

}  // namespace app
