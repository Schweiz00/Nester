// Hata ayıklayıcıyı gizleme denemesinin hedefi: bilinen anti-debug denetimlerini yapar, her birinin sonucunu yazar.
// Çıkış kodu, hata ayıklayıcıyı gören denetimlerin bit maskesidir (0: hiçbiri görmedi).
#include <windows.h>
#include <winternl.h>
#include <stdio.h>
#include <intrin.h>

typedef NTSTATUS(NTAPI* QueryProcess)(HANDLE, ULONG, PVOID, ULONG, PULONG);

static unsigned char* peb(void) {
#ifdef _WIN64
  return (unsigned char*)__readgsqword(0x60);
#else
  return (unsigned char*)__readfsdword(0x30);
#endif
}

static int g_mask, g_bit;
static void say(const char* name, int seen) {
  printf("denetim %-22s %s\n", name, seen ? "GORDU" : "gormedi");
  if (seen) g_mask |= 1 << g_bit;
  g_bit++;
}

int main(void) {
  setvbuf(stdout, NULL, _IONBF, 0);
  const QueryProcess nqip = (QueryProcess)GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationProcess");
  unsigned char* p = peb();

  say("IsDebuggerPresent", IsDebuggerPresent());
  say("PEB.BeingDebugged", p[2] != 0);
#ifdef _WIN64
  say("PEB.NtGlobalFlag", (*(ULONG*)(p + 0xBC) & 0x70) != 0);
#else
  say("PEB.NtGlobalFlag", (*(ULONG*)(p + 0x68) & 0x70) != 0);
#endif
  // Hata ayıklayıcıyla başlatılan süreçte yığının ForceFlags alanı boş değildir
#ifdef _WIN64
  say("Heap.ForceFlags", *(ULONG*)(*(unsigned char**)(p + 0x30) + 0x74) != 0);
#else
  say("Heap.ForceFlags", *(ULONG*)(*(unsigned char**)(p + 0x18) + 0x44) != 0);
#endif

  BOOL remote = FALSE;
  CheckRemoteDebuggerPresent(GetCurrentProcess(), &remote);
  say("CheckRemoteDebugger", remote);

  ULONG_PTR port = 0;
  say("ProcessDebugPort", nqip(GetCurrentProcess(), 7, &port, sizeof port, NULL) >= 0 && port != 0);

  HANDLE object = NULL;
  const NTSTATUS st = nqip(GetCurrentProcess(), 0x1E, &object, sizeof object, NULL);
  say("ProcessDebugObject", st >= 0 && object != NULL);

  ULONG flags = 1;
  say("ProcessDebugFlags", nqip(GetCurrentProcess(), 0x1F, &flags, sizeof flags, NULL) >= 0 && flags == 0);

  // Hata ayıklayıcı varken geçersiz tanıtıcıyı kapatmak istisna fırlatır
  int raised = 0;
  __try {
    CloseHandle((HANDLE)(ULONG_PTR)0x1234560);
  } __except (GetExceptionCode() == EXCEPTION_INVALID_HANDLE ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH) {
    raised = 1;
  }
  say("CloseHandle", raised);

  printf("gizleme sonucu %d\n", g_mask);
  return g_mask;
}
