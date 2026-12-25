// Bellek denetimi: programın belleğinde dosyasında olmayan kodu nester-suzgec arar (suzgec/); satırları "Z" olarak iletilir
#pragma once
#include <windows.h>

#include <string>

namespace denetim {

// folder: dökümlerin yazılacağı klasör; automatic: program kapanırken kendiliğinden de denetlensin
void setup(const std::wstring& folder, bool automatic);
void threadStarted(DWORD64 at);
// pid 0: bütün süreçler. flags: s alt süreçleriyle, d bulunan kodu dosyaya da yaz, k program kapanmak üzere (suzgec/satir.h).
// Bitene kadar bekler
bool run(DWORD pid, const std::string& flags, std::string& err);
void atExit(DWORD pid);
void cancel();
// Eklentilerin hedefte ayırdığı bellek (size 0: bırakıldı) ve hedefe yazdığı baytlar (ScyllaHide'ın kancaları ve kanca DLL'i):
// denetim bunları programın işi saymaz. Eklentiler bunları nester-ayikla'nın dışa açtığı NesterPluginArea ve NesterPluginBytes
// işlevleriyle bildirir
void ownArea(DWORD64 at, DWORD64 size);
void ownBytes(DWORD64 at, const BYTE* now, const BYTE* was, size_t n);

}  // namespace denetim
