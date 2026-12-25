// Sinif bilgisi (RTTI) denemesi: calisirken bellekte duran nesneler, tek ve coklu kalitim
#include <windows.h>
#include <stdio.h>
struct Hayvan { int yas = 3; virtual ~Hayvan() {} virtual const char* ses() { return "?"; } };
struct Yuzen { int derinlik = 7; virtual ~Yuzen() {} virtual int dal() { return derinlik; } };
struct Kedi : Hayvan { const char* ses() override { return "miyav"; } };
struct Fok : Hayvan, Yuzen { const char* ses() override { return "hav"; } int dal() override { return 90; } };
Hayvan* g_kedi = nullptr;
Fok* g_fok = nullptr;
__declspec(noinline) void konus(Hayvan* h) { printf("%s %d\n", h->ses(), h->yas); }
__declspec(noinline) void dalis(Yuzen* y) { printf("%d m\n", y->dal()); }
int main() {
  g_kedi = new Kedi, g_fok = new Fok;
  konus(g_kedi), konus(g_fok), dalis(g_fok);
  return 0;
}
