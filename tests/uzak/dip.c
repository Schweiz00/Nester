#ifndef EK
#define EK 1
#endif
__declspec(dllexport) int dip(int x) { return x * 3 + EK; }
