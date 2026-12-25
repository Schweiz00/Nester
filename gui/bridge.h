// Neşter arayüzü - yapay zekâ köprüsü: nester-cli mcp buraya bağlanır, komutları sırayla açık dosyada çalışır
#pragma once
#include "app.h"
#include "nester/script.h"

namespace app {

void bridgeStart();        // pencere açılırken
void bridgeStop();         // kapanırken: süren komutu keser, iş parçacıklarını bitirir
void pumpBridge();         // her karede; sohbet sayfası kapalıyken izin kartını köşede gösterir
bool bridgeRunning();      // bir çalıştırma komutu sürüyor: programın bitişini o kapatır
bool bridgeBusy();
std::string bridgeNow();   // şu an çalışan komut ya da beklediği şey; boşsa iş yok

// Kullanıcıdan beklenen izin
struct BridgeAsk {
  u64 no = 0;
  Session::Need need = Session::Need::None;
  std::string command, who, name, sha;  // name, sha: hangi dosya
};
std::optional<BridgeAsk> bridgeAsk();
void bridgeAnswer(u64 no, bool yes, bool always = false);  // always: bu dosya için bir daha sorulmaz
void askCard(const BridgeAsk& a);                          // izin kartı; bulunduğu yerin enini kaplar

// Dışarıdan bağlanan yapay zekâ programları (Neşter'in kendi sohbeti dışındakiler) ve son yaptırdıkları
struct BridgeRow {
  u64 no = 0;
  std::string who, command, text;
  bool done = false, ok = false;
};
std::vector<BridgeRow> bridgeRows();
std::vector<std::string> bridgeClients();
void bridgeCancel();       // süren ve bekleyen işleri keser

// Kullanıcının betiği: aynı kuyrukta çalışır, programı çalıştırmadan ve dosyaya yazmadan önce yine sorulur
struct ScriptRun {
  std::mutex m;
  std::string out;         // şimdiye dek yazılanlar
  std::atomic<bool> done = false;
  ScriptResult result;     // done olunca okunur
};
std::shared_ptr<ScriptRun> bridgeScript(const std::string& text);
void bridgeCancel(const std::shared_ptr<ScriptRun>& r);
void bridgeRevoke(const std::string& sha);  // "hep izin ver" geri alınır

// Sohbet sayfası (assistant.cpp)
void pumpAssistant();      // her karede: yapay zekâ programından gelenleri işler
bool assistantBusy();
void assistantSend(const std::string& text);
void askAssistant(u64 va);     // sayfayı açar, o yerle ilgili soruyu yazı kutusuna koyar
std::string assistantBadge();  // menüde adının yanına
void assistantStop();

}  // namespace app
