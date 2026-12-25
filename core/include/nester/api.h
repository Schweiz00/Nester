// Neşter - Windows ve CRT API veritabanı (data/api.txt)
#pragma once
#include "nester/common.h"

namespace nester {

// Tip kodu: v, i4, u2, c1 (char), w2 (wchar_t), b4 (BOOL), f8, h (tutamaç), z16 (yapı), p... (işaretçi).
// in / un: işaretçi boyunda tamsayı.
struct ApiParam {
  std::string code, type, name;
  char dir = 0;             // o: yalnız yazılır, b: okunup yazılır, i: yalnız okunur (boyu bilinenlerde)
  i8 lenArg = -1;           // gösterdiği yerin boyu bu parametrede (lenMul ile çarpılır)
  bool lenPtr = false;      // boy o parametrenin gösterdiği yerde
  u32 lenMul = 0;           // lenArg < 0 ise sabit boy
  // Çağrıda kapladığı bayt
  int size(bool x64) const { return sizeOfCode(code, x64); }
  NESTER_API static int sizeOfCode(const std::string& code, bool x64);
};

// "__m128", "__m128d", "__m128i": değeri bir xmm yazmacını dolduran tip
inline bool isVector(const std::string& code, const std::string& type) { return code == "z16" && type.starts_with("__m128"); }

struct ApiProto {
  std::string name;
  char conv = 's';  // s stdcall, c cdecl, v değişken argüman
  ApiParam ret;
  std::vector<ApiParam> params;
  bool isVoid() const { return ret.code == "v"; }
};

// Bilinmiyorsa nullptr. Süslü (C++) adlar ve _o_ / __imp_ önekleri de tanınır.
NESTER_API const ApiProto* findApi(const std::string& name);
// Süslü C++ adının taşıdığı imza ("?topla@Hesap@@QEAAHHN@Z"); tam çıkarılamıyorsa nullptr
// Bilinen GUID'in adı ("IID_IUnknown"), bilinmiyorsa boş. at: bellekteki 16 bayt
NESTER_API const std::string& guidName(const u8* at);

NESTER_API const ApiProto* protoOfName(const std::string& decorated, bool x64);
// Veritabanındaki bütün adlar, sıralı
NESTER_API std::vector<std::string> apiNames();
// Geri çağrılan fonksiyon tipleri: "WNDPROC", "LPTHREAD_START_ROUTINE" ... (data/callbacks.txt)
NESTER_API const ApiProto* findCallback(const std::string& type);

// Windows yapıları (data/structs.txt). Uzaklık ve boylar: [0] x64, [1] x86.
struct ApiField {
  std::string code, type, name;  // iç yapıların alanları "u.s.x" biçiminde
  bool array = false;
  i32 off[2]{};
  u32 size[2]{};
};
struct ApiStruct {
  std::string name;
  u32 size[2]{};
  std::vector<ApiField> f;
  bool open = false;  // sonunda tek elemanlı dizi var: gerçekte daha uzun olabilir
};
// "STARTUPINFOW", "LPSTARTUPINFOW", "const sockaddr*" ... Bilinmiyorsa nullptr.
// "YAPI@bag": yapının içindeki bağ alanını gösteren işaretçi; uzaklıklar o alana göredir (öndekiler negatif, boy 0).
NESTER_API const ApiStruct* findStruct(const std::string& type);
// Aynı yapının boyu "size" olan biçimi: STARTUPINFOW, 112 -> STARTUPINFOEXW. Yoksa yapının kendisi.
NESTER_API const ApiStruct* findStructSized(const std::string& type, i64 size, bool x64);
// İşaretçi tipinin gösterdiği yapının adı: "LPCRITICAL_SECTION" -> "CRITICAL_SECTION"
NESTER_API std::string structName(const std::string& type);

// API'nin ne işe yaradığı: fonksiyon görevlerini ve yetenek raporunu çıkarmak için.
struct ApiTag {
  const char* id;     // "dosya", "ag", ...
  const char* title;  // okunur başlık
};
NESTER_API const ApiTag* apiTag(const std::string& name);
// Çağrı bittikten sonra da bu parametredeki adresi kullanır mı? (iş parçacığı bağlamı, OVERLAPPED ...)
NESTER_API bool apiKeeps(const std::string& name, int param);

// "CreateFileW", 1, 0x40000000 -> "GENERIC_WRITE". param -1: dönüş değeri. Bilinmiyorsa boş.
// Yapı alanları için api = "STARTUPINFOW.dwFlags", param = 0.
NESTER_API std::string constantName(const std::string& api, int param, u64 v);
// HRESULT ya da NTSTATUS hata kodunun adı ("E_NOINTERFACE", "HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)"); yoksa boş
NESTER_API std::string resultName(u32 v);
NESTER_API char constantKind(const std::string& api, int param);  // 'e' tek değer, 'f' / 'm' bayrak, 0 yok
inline constexpr int kEnumParam = -9;  // api yerine kullanıcının enum'unun adı

}  // namespace nester
