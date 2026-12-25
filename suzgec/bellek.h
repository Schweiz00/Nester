// Neşter - denetlenen sürecin belleği nasıl okunur: Neşter'in kendi izleri bulgu sayılmaz
#pragma once
#include <windows.h>

#include <string>
#include <vector>

namespace nester::sieve {

struct Own {        // Neşter'in o adrese yazdığı bayt: durma noktası ya da kullanıcının yaması
  uint64_t at = 0;
  uint8_t now = 0, was = 0;
};
struct Area { uint64_t at = 0, size = 0; };

// Yalnız pid numaralı süreç için geçerlidir. ending: program kapanmak üzere, nöbetçi (guard) sayfaları da okunabilir
void setOwn(DWORD pid, std::vector<Own> own, std::vector<Area> hidden, bool ending);

std::wstring widen(const std::string& s, UINT cp = CP_UTF8);
std::string narrow(const std::wstring& w, UINT cp = CP_UTF8);
// Yolun PE-sieve'in dizilerine sığan, bu Windows'un kod sayfasıyla yazılabilen hâli (gerekirse kısa adı); olmazsa boş
std::string shortPath(const std::wstring& w, size_t room = MAX_PATH);

std::wstring loadedName(HANDLE p, HMODULE m);        // sürecin kendi yazdığı ad; bu bilgisayardaki bir dosya değilse boş
std::wstring mappedPath(HANDLE p, const void* at);   // o adrese eşlenmiş dosya; yoksa boş

}  // namespace nester::sieve
