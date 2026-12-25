# core/src/constants.cpp içindeki sabit değerlerini Windows SDK başlıklarıyla karşılaştırır.
# Kullanım (VS ortamında): python tests/sabit_kontrol.py <geçici klasör>
import re, subprocess, sys, pathlib
kok = pathlib.Path(__file__).resolve().parent.parent
kaynak = (kok / 'core/src/constants.cpp').read_text(encoding='utf-8')
ciftler = sorted(set(re.findall(r'\{(0x[0-9A-Fa-f]+|\d+), "([A-Za-z_]\w*)"\}', kaynak)), key=lambda x: x[1])
# Aynı ad iki genişlikte farklı değer alabilir (CONTEXT_FULL): birinin tutması yeter
grup = {}
for d, a in ciftler: grup.setdefault(a, []).append(int(d, 0))
hepsi = [(v, a) for a, v in grup.items()]
def esit(a, v): return ' || '.join(f'(unsigned long)({a}) == {x}ul' for x in v)
gecici = pathlib.Path(sys.argv[1]); gecici.mkdir(parents=True, exist_ok=True)
# Başlıklarda bulunmayan (belgesiz) numaralar
belgesiz = {'ProcessImageFileName', 'ProcessDebugObjectHandle', 'ProcessDebugFlags', 'ThreadBasicInformation', 'ThreadQuerySetWin32StartAddress', 'ThreadHideFromDebugger',
            'SystemModuleInformation', 'SystemHandleInformation', 'SystemKernelDebuggerInformation', 'SystemExtendedHandleInformation', 'SystemFirmwareTableInformation'}
cpp = gecici / 'sabit.cpp'
with open(cpp, 'w', encoding='utf-8') as f:
    f.write('#define WIN32_LEAN_AND_MEAN\n#define _WIN32_WINNT 0x0A00\n#include <winsock2.h>\n#include <ws2tcpip.h>\n#define WIN32_NO_STATUS\n#include <windows.h>\n#undef WIN32_NO_STATUS\n#include <ntstatus.h>\n#include <winhttp.h>\n#include <shellapi.h>\n#include <tlhelp32.h>\n#include <wincrypt.h>\n#include <shlobj.h>\n#include <objbase.h>\n#include <winternl.h>\n#include <winioctl.h>\n#include <cstdio>\n')
    f.write('#pragma warning(disable: 4245 4838 4309)\n')
    for d, a in hepsi:
        if a in belgesiz or a.startswith(('INTERNET_', 'IDC_', 'IDI_')): continue
        f.write(f'static_assert({esit(a, d)}, "{a}");\n')
r = subprocess.run(['cl', '/nologo', '/std:c++20', '/c', '/Zs', str(cpp)], capture_output=True)
c = r.stdout.decode('cp857', 'replace')
hata = [l for l in c.splitlines() if 'error' in l]
# wininet.h, winhttp.h ile aynı dosyada olmaz
cpp2 = gecici / 'sabit2.cpp'
with open(cpp2, 'w', encoding='utf-8') as f:
    f.write('#define WIN32_NO_STATUS\n#include <windows.h>\n#undef WIN32_NO_STATUS\n#include <ntstatus.h>\n#include <wininet.h>\n')
    for d, a in hepsi:
        if a.startswith('INTERNET_'): f.write(f'static_assert({esit(a, d)}, "{a}");\n')
r2 = subprocess.run(['cl', '/nologo', '/std:c++20', '/c', '/Zs', str(cpp2)], capture_output=True)
hata += [l for l in r2.stdout.decode('cp857', 'replace').splitlines() if 'error' in l]
# İşaretçi olarak tanımlananlar (IDC_, IDI_) derleme anında karşılaştırılamaz: çalıştırılır
cpp3 = gecici / 'sabit3.cpp'
with open(cpp3, 'w', encoding='utf-8') as f:
    f.write('#define WIN32_NO_STATUS\n#include <windows.h>\n#undef WIN32_NO_STATUS\n#include <ntstatus.h>\n#include <cstdio>\nint main() {\n')
    for d, a in hepsi:
        if a.startswith(('IDC_', 'IDI_')): f.write(f'  if ((ULONG_PTR){a} != {d[0]}) puts("error {a}");\n')
    f.write('}\n')
r3 = subprocess.run(['cl', '/nologo', '/std:c++20', str(cpp3), f'/Fe{gecici / "sabit3.exe"}', f'/Fo{gecici / "sabit3.obj"}'], capture_output=True)
hata += [l for l in r3.stdout.decode('cp857', 'replace').splitlines() if 'error' in l]
if r3.returncode == 0: hata += subprocess.run([str(gecici / 'sabit3.exe')], capture_output=True, text=True).stdout.splitlines()
print(f'{len(hepsi)} sabit, {len(belgesiz)} belgesiz (başlıkta yok), {len(hata)} hata')
for h in hata[:30]: print(re.sub(r'^.*sabit2?\.cpp', '', h))
