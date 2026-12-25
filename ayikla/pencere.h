// x64dbg'nin ayrı pencerelerinde duranlar: arama sonuçları, betik, semboller, tutamaçlar, SEH zinciri, iz kaydı.
// Motor bunları pencereye yolladığını sanır; burada tutulur, Neşter sorunca verilir.
//   Q no satır yüzde başlık   arama sonucu değişti        Y satır çalışıyor    betik ilerledi
//   N no tür metin            motor bir şey soruyor       I yol                iz kaydı başladı
#pragma once
#include <string>
#include <vector>

#include "bridge/bridgemain.h"

namespace pencere {

// Pencereye yollanan ileti buradakilerden biriyse true; yanıtı r'ye yazılır
bool message(GUIMSG type, void* a, void* b, void*& r);
// Neşter'in isteği buradakilerden biriyse true; başarısı ok'a, yanıtı ya da nedeni out'a
bool command(const std::vector<std::string>& f, std::string& out, bool& ok);
void setReader();  // istekleri okuyan iş parçacığı bu: soru sorup yanıtını bekleyemez
bool tracing();

}  // namespace pencere
