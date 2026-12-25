/* Yerleşimi derleyiciyle karşılaştırılan bildirimler. Windows tipleri <windows.h>'tan, bizde data\ altından gelir. */
typedef unsigned char BAYT;
struct Bos1 { char a; };
struct Karisik { char a; short b; char c; int d; char e; double f; char g; };
struct Isaretci { char a; void* p; char b; const wchar_t* w; char c; };
struct Dizi { char ad[13]; short k[3]; int m[2][3]; char son; };
struct Icice { char a; struct Karisik k; char b; struct { int x, y; } konum; char c; };
struct Adsiz { int tur; union { int i; float f; char* s; struct { short alt, ust; }; }; char son; };
union Birlesim { char c; int i; double d; char dizi[11]; };
struct BirlesimTutan { char a; union Birlesim b; char c; };
enum Renk { KIRMIZI, YESIL = 5, MAVI, KOYU = KIRMIZI + 0x10 };
typedef enum { KAPALI = 1 << 0, ACIK = 1 << 1, KILITLI = 1 << 2, TUMU = KAPALI | ACIK | KILITLI } Bayraklar;
struct EnumTutan { char a; enum Renk r; Bayraklar b; char c; };
struct Bitler { unsigned a : 3; unsigned b : 7; unsigned c : 25; unsigned char d : 2; unsigned char e : 7; unsigned short f : 9; int g; };
struct Bitler2 { char a; int b : 4; int : 0; int c : 4; long long d : 40; char e; };
#pragma pack(push, 1)
struct Sikisik { char a; int b; short c; double d; void* e; };
#pragma pack(push, 2)
struct Iki { char a; int b; double c; char d; };
#pragma pack(pop)
struct Sikisik2 { char a; struct Karisik k; int b; };
#pragma pack(pop)
struct Dogal { char a; struct Sikisik s; int b; };
typedef struct Dugum { struct Dugum* sonraki; struct Dugum *onceki; int deger; } Dugum, *PDugum;
typedef struct { PDugum bas; size_t adet; int (*karsilastir)(const void*, const void*); } Liste;
typedef int(__stdcall* GERI)(HWND pencere, UINT ileti, WPARAM w, LPARAM l);
struct Windowslu { HANDLE h; DWORD d; RECT r; POINT p[2]; FILETIME t; LPCWSTR ad; BYTE b; GUID g; GERI geri; SYSTEMTIME st; LARGE_INTEGER li; BYTE son; };
#define BOY (4 * 2 + 1)
#define KOPYA struct Karisik
struct Sabitli { char a[BOY]; char b[sizeof(struct Karisik)]; char c[(ACIK | 0x10) - 1]; KOPYA d; };
#ifdef _WIN64
struct Kosullu { long long a; char b; };
#else
struct Kosullu { short a; char b; };
#endif
struct Hizali { char a; __int64 b; unsigned __int64 c; char d; unsigned long e; long f; long long g; unsigned short h; signed char i; };
struct Vektorlu { char a; float f[4]; char b; double d; bool e; wchar_t w; };
struct IsaretciDizisi { char* adlar[5]; char** hepsi; int (*tablo[3])(int); char son; };
