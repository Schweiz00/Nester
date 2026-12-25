__declspec(dllimport) int dip(int x);
__declspec(dllexport) int yan(int x) { return dip(x) + 5; }
