#include <stdio.h>
#include <string.h>
#include <windows.h>
__declspec(dllimport) int yan(int x);
__declspec(noinline) int topla(int a, int b) { return a * 2 + b; }
int main(int n, char** v) {
  volatile int son = 0;
  setvbuf(stdout, 0, _IONBF, 0);
  printf("yan %d\n", yan(4));
  printf("topla %d\n", topla(n, 41));
  if (n > 1 && !strcmp(v[1], "bekle"))
    for (int i = 0; i < 600; i++) Sleep(100), son += topla(i, 1);
  return 7;
}
