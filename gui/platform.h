// Neşter arayüzü - pencere, girdi ve çizim katmanı (Win32 + Direct3D 11)
#pragma once
#include <functional>
#include <string>
#include <vector>

#include "imgui.h"

namespace plat {

struct Placement {
  int x = 0, y = 0, w = 0, h = 0;  // w 0: ekrana göre seç
  bool maximized = false;
};

// Gerçek pencere. draw: bir karenin içeriği
bool open(const wchar_t* title, const Placement& at, std::function<void()> draw);
// Penceresiz: belleğe çizer (resim üretmek ve arayüzü denemek için)
bool openHidden(int w, int h, float dpi, std::function<void()> draw);
void run();                       // pencere kapanana kadar döner
void frame();                     // tek kare çizer
bool savePng(const std::wstring& path);  // son çizilen kare
void close();
void quit();                      // pencereyi kapatmayı iste
Placement placement();

float dpi();                      // 1.0 = %100
void setTitle(const std::wstring& t);
void setCaption(unsigned rgb, unsigned text, unsigned border, bool dark);  // başlık çubuğunun rengi
void animate(int frames = 2);     // birkaç kare daha çiz (canlandırma sürüyor)
void wake();                      // başka iş parçacığından: yeniden çiz
void every(int ms);               // bu karede çağrıldıysa en geç ms sonra yeniden çiz
bool focused();
void* handle();                   // HWND
float fps();                      // son saniyede çizilen kare

// Pencereye bırakılan ya da ikinci kez başlatıldığında gelen dosyalar
extern std::function<void(const std::wstring&)> onFile;
// Kapatma düğmesi: false dönerse kapanmaz
extern std::function<bool()> onClose;
extern std::function<void()> onDpi;

// Windows pencereleri; vazgeçilirse boş döner
std::wstring pickFile(const wchar_t* title, const std::vector<std::pair<std::wstring, std::wstring>>& types);
std::wstring pickSave(const wchar_t* title, const std::wstring& name, const std::vector<std::pair<std::wstring, std::wstring>>& types);
std::wstring pickFolder(const wchar_t* title);
void showInFolder(const std::wstring& path);
void copyText(const std::string& utf8);

struct Usage {
  double ramMb = 0, cpu = 0;  // cpu: bütün çekirdeklerin yüzdesi
};
Usage usage();  // saniyede bir yenilenir

}  // namespace plat
