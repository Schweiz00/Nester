#!/usr/bin/env python
"""Windows SDK başlıklarındaki yapıların alanlarını çıkarır: data/structs.txt ve data/callbacks.txt

Alan adları ve tipleri başlıklardan okunur, uzaklıklar derleyiciye (x64 ve x86) ölçtürülür. Bir şey indirmez.
Visual Studio x64 komut isteminde, api_uret.py'den sonra çalıştırın:  python tools/yapi_uret.py
structs.txt:    ad|diğer adlar|x64 boyu|x86 boyu|alan|alan...     alan = x64 uzaklık,x86 uzaklık,x64 boy,x86 boy,kod:TİP ad
callbacks.txt:  ad|diğer adlar|çağrı|dönüş|parametre|...          (WNDPROC, LPTHREAD_START_ROUTINE ... geri çağrılan fonksiyonlar)
"""
import os, re, subprocess, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import api_uret as A
from concurrent.futures import ThreadPoolExecutor

# API bildirimlerinde adı geçmeyen ama programlarda (ve zararlı yazılımlarda) sık kullanılan yapılar
WANT = """SOCKADDR_IN SOCKADDR_IN6 IN_ADDR IN6_ADDR HOSTENT IMAGE_DOS_HEADER IMAGE_FILE_HEADER IMAGE_OPTIONAL_HEADER32 IMAGE_OPTIONAL_HEADER64 IMAGE_NT_HEADERS32 IMAGE_NT_HEADERS64
IMAGE_SECTION_HEADER IMAGE_IMPORT_DESCRIPTOR IMAGE_IMPORT_BY_NAME IMAGE_THUNK_DATA32 IMAGE_THUNK_DATA64 IMAGE_EXPORT_DIRECTORY IMAGE_BASE_RELOCATION IMAGE_TLS_DIRECTORY32 IMAGE_TLS_DIRECTORY64
IMAGE_DATA_DIRECTORY IMAGE_RESOURCE_DIRECTORY IMAGE_RESOURCE_DIRECTORY_ENTRY IMAGE_RESOURCE_DATA_ENTRY IMAGE_DEBUG_DIRECTORY IMAGE_DELAYLOAD_DESCRIPTOR
MEMORY_BASIC_INFORMATION KBDLLHOOKSTRUCT MSLLHOOKSTRUCT MOUSEHOOKSTRUCT CWPSTRUCT STARTUPINFOEXW STARTUPINFOEXA TOKEN_ELEVATION TOKEN_USER TOKEN_GROUPS TOKEN_MANDATORY_LABEL TOKEN_PRIVILEGES
LUID_AND_ATTRIBUTES SID_AND_ATTRIBUTES BITMAPFILEHEADER BITMAPINFOHEADER BITMAPINFO RGBQUAD BITMAP INPUT KEYBDINPUT MOUSEINPUT CREATESTRUCTW CREATESTRUCTA DRAWITEMSTRUCT MEASUREITEMSTRUCT NMHDR MINMAXINFO
WINDOWPOS LIST_ENTRY SLIST_ENTRY EXCEPTION_RECORD CONTEXT EXCEPTION_POINTERS CRITICAL_SECTION UNICODE_STRING ANSI_STRING STRING OBJECT_ATTRIBUTES IO_STATUS_BLOCK NT_TIB FILETIME SYSTEMTIME LARGE_INTEGER
ULARGE_INTEGER GUID RECT POINT POINTL SIZE MSG PAINTSTRUCT WNDCLASSW WNDCLASSA WNDCLASSEXW WNDCLASSEXA SECURITY_ATTRIBUTES SECURITY_DESCRIPTOR ACL ACE_HEADER OSVERSIONINFOEXW OSVERSIONINFOEXA SYSTEM_INFO
PROCESS_MEMORY_COUNTERS PROCESS_MEMORY_COUNTERS_EX SERVICE_TABLE_ENTRYW SERVICE_TABLE_ENTRYA SERVICE_STATUS SERVICE_STATUS_PROCESS FILE_NOTIFY_INFORMATION WIN32_FILE_ATTRIBUTE_DATA CRYPTOAPI_BLOB
RAWINPUT RAWINPUTHEADER RAWINPUTDEVICE GUITHREADINFO DEBUG_EVENT OUTPUT_DEBUG_STRING_INFO MODULEINFO IP_ADAPTER_INFO IP_ADAPTER_ADDRESSES MIB_TCPROW_OWNER_PID MIB_TCPTABLE_OWNER_PID
STORAGE_DEVICE_DESCRIPTOR STORAGE_PROPERTY_QUERY DISK_GEOMETRY DISK_GEOMETRY_EX GET_LENGTH_INFORMATION VARIANT SAFEARRAY SYSTEM_POWER_STATUS MEMORYSTATUSEX DATA_BLOB""".split()

# Başlıklarda eksik ya da hiç bulunmayan işletim sistemi yapıları (derleyici ölçsün diye bildirim olarak)
EK = """
typedef struct _NES_LDR_DATA_TABLE_ENTRY { LIST_ENTRY InLoadOrderLinks; LIST_ENTRY InMemoryOrderLinks; LIST_ENTRY InInitializationOrderLinks; PVOID DllBase; PVOID EntryPoint; ULONG SizeOfImage;
  UNICODE_STRING FullDllName; UNICODE_STRING BaseDllName; ULONG Flags; USHORT ObsoleteLoadCount; USHORT TlsIndex; LIST_ENTRY HashLinks; ULONG TimeDateStamp; } NES_LDR_DATA_TABLE_ENTRY;
typedef struct _NES_PEB_LDR_DATA { ULONG Length; BOOLEAN Initialized; HANDLE SsHandle; LIST_ENTRY InLoadOrderModuleList; LIST_ENTRY InMemoryOrderModuleList; LIST_ENTRY InInitializationOrderModuleList;
  PVOID EntryInProgress; BOOLEAN ShutdownInProgress; HANDLE ShutdownThreadId; } NES_PEB_LDR_DATA;
typedef struct _NES_CURDIR { UNICODE_STRING DosPath; HANDLE Handle; } NES_CURDIR;
typedef struct _NES_RTL_USER_PROCESS_PARAMETERS { ULONG MaximumLength; ULONG Length; ULONG Flags; ULONG DebugFlags; HANDLE ConsoleHandle; ULONG ConsoleFlags; HANDLE StandardInput; HANDLE StandardOutput;
  HANDLE StandardError; NES_CURDIR CurrentDirectory; UNICODE_STRING DllPath; UNICODE_STRING ImagePathName; UNICODE_STRING CommandLine; PVOID Environment; ULONG StartingX; ULONG StartingY; ULONG CountX;
  ULONG CountY; ULONG CountCharsX; ULONG CountCharsY; ULONG FillAttribute; ULONG WindowFlags; ULONG ShowWindowFlags; UNICODE_STRING WindowTitle; UNICODE_STRING DesktopInfo; UNICODE_STRING ShellInfo;
  UNICODE_STRING RuntimeData; } NES_RTL_USER_PROCESS_PARAMETERS;
typedef struct _NES_PEB { BOOLEAN InheritedAddressSpace; BOOLEAN ReadImageFileExecOptions; BOOLEAN BeingDebugged; UCHAR BitField; HANDLE Mutant; PVOID ImageBaseAddress; NES_PEB_LDR_DATA* Ldr;
  NES_RTL_USER_PROCESS_PARAMETERS* ProcessParameters; PVOID SubSystemData; HANDLE ProcessHeap; PRTL_CRITICAL_SECTION FastPebLock; PVOID AtlThunkSListPtr; PVOID IFEOKey; ULONG CrossProcessFlags;
  PVOID KernelCallbackTable; ULONG SystemReserved; ULONG AtlThunkSListPtr32; PVOID ApiSetMap; ULONG TlsExpansionCounter; PVOID TlsBitmap; ULONG TlsBitmapBits[2]; PVOID ReadOnlySharedMemoryBase; PVOID SharedData;
  PVOID* ReadOnlyStaticServerData; PVOID AnsiCodePageData; PVOID OemCodePageData; PVOID UnicodeCaseTableData; ULONG NumberOfProcessors; ULONG NtGlobalFlag; LARGE_INTEGER CriticalSectionTimeout;
  SIZE_T HeapSegmentReserve; SIZE_T HeapSegmentCommit; SIZE_T HeapDeCommitTotalFreeThreshold; SIZE_T HeapDeCommitFreeBlockThreshold; ULONG NumberOfHeaps; ULONG MaximumNumberOfHeaps; PVOID* ProcessHeaps;
  PVOID GdiSharedHandleTable; PVOID ProcessStarterHelper; ULONG GdiDCAttributeList; PRTL_CRITICAL_SECTION LoaderLock; ULONG OSMajorVersion; ULONG OSMinorVersion; USHORT OSBuildNumber; USHORT OSCSDVersion;
  ULONG OSPlatformId; ULONG ImageSubsystem; ULONG ImageSubsystemMajorVersion; ULONG ImageSubsystemMinorVersion; } NES_PEB;
typedef struct _NES_CLIENT_ID { HANDLE UniqueProcess; HANDLE UniqueThread; } NES_CLIENT_ID;
typedef struct _NES_TEB { NT_TIB NtTib; PVOID EnvironmentPointer; NES_CLIENT_ID ClientId; PVOID ActiveRpcHandle; PVOID* ThreadLocalStoragePointer; NES_PEB* ProcessEnvironmentBlock; ULONG LastErrorValue;
  ULONG CountOfOwnedCriticalSections; PVOID CsrClientThread; PVOID Win32ThreadInfo; ULONG User32Reserved[26]; ULONG UserReserved[5]; PVOID WOW32Reserved; ULONG CurrentLocale; } NES_TEB;
typedef struct _NES_PROCESS_BASIC_INFORMATION { NTSTATUS ExitStatus; NES_PEB* PebBaseAddress; ULONG_PTR AffinityMask; LONG BasePriority; ULONG_PTR UniqueProcessId; ULONG_PTR InheritedFromUniqueProcessId;
  } NES_PROCESS_BASIC_INFORMATION;
typedef struct _NES_SYSTEM_PROCESS_INFORMATION { ULONG NextEntryOffset; ULONG NumberOfThreads; LARGE_INTEGER WorkingSetPrivateSize; ULONG HardFaultCount; ULONG NumberOfThreadsHighWatermark; ULONGLONG CycleTime;
  LARGE_INTEGER CreateTime; LARGE_INTEGER UserTime; LARGE_INTEGER KernelTime; UNICODE_STRING ImageName; LONG BasePriority; HANDLE UniqueProcessId; HANDLE InheritedFromUniqueProcessId; ULONG HandleCount;
  ULONG SessionId; } NES_SYSTEM_PROCESS_INFORMATION;
"""

def callbacks(decls):
    """Fonksiyon işaretçisi typedef'leri: ad -> (çağrı, dönüş, parametreler), aynı tipin öbür adları"""
    out, alias = {}, {}
    fix = lambda x: re.sub(r'\s+', ' ', re.sub(r'__declspec\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', ' ', x)).strip()
    for x in decls:
        if not x.startswith('typedef'): continue
        if '(' not in x or '{' in x or len(x) > 3000: continue
        y = fix(x[7:])
        m = re.match(r'^([\w\s\*]+?)\(\s*((?:__\w+\b\s*)*)(\*?)\s*(\w+)\s*\)\s*\((.*)\)$', y)
        if not m:
            m2 = re.match(r'^([\w\s\*]+?)\b(__stdcall|__cdecl)\s+(\w+)\s*\((.*)\)$', y)  # typedef VOID NTAPI IO_APC_ROUTINE(...)
            if not m2: continue
            ret, conv, name, params = m2.group(1), m2.group(2), m2.group(3), m2.group(4)
        else:
            ret, conv, name, params = m.group(1), m.group(2), m.group(4), m.group(5)
        try: f = A.parse_func('%s %s %s(%s)' % (ret, conv, name, params))
        except Exception: f = None
        if f:  # başlıkta adı yazılmamış parametreler tipine göre adlanır
            std = {'HWND': 'hWnd', 'UINT': 'uMsg', 'WPARAM': 'wParam', 'LPARAM': 'lParam', 'HDC': 'hdc', 'HMONITOR': 'hMonitor', 'HINSTANCE': 'hInstance', 'HMODULE': 'hModule', 'LPRECT': 'lpRect',
                   'UINT_PTR': 'idEvent', 'DWORD': 'dwTime', 'PVOID': 'lpParameter', 'LPVOID': 'lpParameter', 'BOOLEAN': 'timerOrWaitFired'}
            ps, seen = [], {p[2] for p in f[3]}
            for c, ty, nm in f[3]:
                w = std.get(ty, '')
                if re.fullmatch(r'a\d+', nm) and w and w not in seen: nm = w; seen.add(w)
                ps.append((c, ty, nm))
            out.setdefault(name, (f[0], f[1], f[2], ps))
    for x in decls:  # typedef PTHREAD_START_ROUTINE LPTHREAD_START_ROUTINE;  typedef IO_APC_ROUTINE *PIO_APC_ROUTINE;
        if not x.startswith('typedef') or len(x) > 300 or '(' in x or '{' in x: continue
        w = re.findall(r'\w+', x)[1:]
        if len(w) < 2: continue
        root = alias.get(w[0], w[0])
        if root in out:
            for n in w[1:]:
                if n != root and n not in out: alias[n] = root
    return out, alias

def members(body):
    """Yapı gövdesini üst düzey üyelere ayırır."""
    out, d, cur = [], 0, ''
    for ch in body:
        if ch == '{': d += 1
        if ch == '}': d -= 1
        if ch == ';' and d == 0: out.append(cur.strip()); cur = ''
        else: cur += ch
    return out

def fields(body, path='', depth=0):
    r = []
    for m in members(body):
        m = re.sub(r'__declspec\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', ' ', A.MARK.sub(' ', m))
        m = re.sub(r'\s+', ' ', m).strip()
        k = re.match(r'(?:volatile |const )*(struct|union)\s*(\w*)\s*\{', m)
        if k:
            if depth > 3: continue
            end = m.rindex('}')
            nm = m[end + 1:].strip()
            if nm and not re.fullmatch(r'\w+', nm): continue  # dizi ya da işaretçi biçimindeki iç yapı
            r += fields(m[k.end():end], path + (nm + '.' if nm else ''), depth + 1)
            continue
        if '{' in m or not m: continue
        fm = re.search(r'\(\s*(?:__\w+\s*)*\*\s*(\w+)\s*\)\s*\(', m)
        if fm: r.append((path + fm.group(1), 'pf', 'void*', '')); continue
        if '(' in m and '[' not in m: continue
        if re.search(r':\s*\d+\s*$', m): continue  # bit alanı
        cst = bool(re.search(r'\bconst\b', m))
        m2 = re.sub(r'\b(const|volatile|__unaligned|__ptr64|__ptr32|__w64)\b', ' ', m)
        first = None
        for i, part in enumerate(A.split_params(m2)):
            part = part.strip()
            if i and first: part = first + ' ' + part
            mm = re.fullmatch(r'(.*?[\s\*])(\w+)\s*((?:\[[^\]]*\]\s*)*)', part)
            if not mm: continue
            ty, nm, arr = mm.group(1).strip(), mm.group(2), mm.group(3).strip()
            if not i: first = ty.rstrip('* ')
            c = A.code(ty)
            ty = re.sub(r'\s*\*', '*', re.sub(r'\b(struct|union|enum) ', '', ty))
            r.append((path + nm, c, ('const ' if cst and '*' in ty else '') + ty, '[]' if arr else ''))
    return r

def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    t, used, d = A.preprocess(A.HEADERS, True)
    decls = A.split_decls(t)
    for x in decls:
        if x.startswith('typedef'): A.add_typedef(x)
    ek = [d for d in A.split_decls(EK) if d]
    for x in ek: A.add_typedef(x)
    want = set(WANT) | set(re.findall(r'\} (NES_\w+)', EK))
    for l in open(os.path.join(root, 'data', 'api.txt'), encoding='utf-8'):
        for m in re.finditer(r'p?z\d*:(?:const )?([\w ]+?)\*? \w+', l): want.add(m.group(1).strip())
    bodies = {}  # etiket -> (tür, gövde, adlar)
    for x in decls + ek:
        td = x.startswith('typedef')
        y = re.sub(r'__declspec\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', ' ', x[7:] if td else x).strip()
        m = re.match(r'(struct|union)\s*(\w*)\s*\{', y)
        if not m: continue
        end = y.rindex('}')
        names = [n.strip() for n in A.clean(y[end + 1:]).split(',')] if td else []
        plain = [n for n in names if re.fullmatch(r'\w+', n)]
        ptrs = [re.sub(r'[\s\*]', '', n) for n in names if n.startswith('*')]
        tag = m.group(2)
        main_name = plain[0] if plain else ('%s %s' % (m.group(1), tag) if tag else None)
        if not main_name: continue
        bodies.setdefault(main_name.split()[-1], (main_name, y[m.end():end], set(plain[1:] + ptrs + ([tag] if tag else []))))
    # typedef ile verilen başka adlar (STARTUPINFO, LPSTARTUPINFOW ...)
    alias = {}
    for n, (_, _, al) in bodies.items():
        for q in al | {n}: alias.setdefault(q, n)
    for n, v in A.typedefs.items():
        b, stars, _ = A.parse_type(v)
        if b in alias and stars <= 1 and n not in alias: alias[n] = alias[b]; bodies[alias[b]][2].add(n)
    keep, work = set(), [alias[w] for w in want if w in alias]
    info = {}
    while work:
        n = work.pop()
        if n in keep: continue
        keep.add(n)
        info[n] = fields(bodies[n][1])
        for _, c, ty, _ in info[n]:
            b = ty.replace('const ', '').rstrip('*').strip()
            if b in alias: work.append(alias[b])
    names = sorted(keep)
    print('yapı %d, alan %d' % (len(names), sum(len(v) for v in info.values())))
    base = open(os.path.join(d, 'a.c')).read() + EK
    vc = os.environ['VCToolsInstallDir']
    def measure(arch):
        cl = os.path.join(vc, 'bin', 'HostX64', arch, 'cl.exe')
        env = dict(os.environ)
        if arch == 'x86': env['LIB'] = re.sub(r'\\x64(?=;|$)', r'\\x86', env['LIB'])
        env['PATH'] = os.path.join(vc, 'bin', 'HostX64', 'x64') + ';' + env['PATH']
        lines = []  # (C satırı, anahtar)
        for n in names:
            T = bodies[n][0]
            lines.append(('{"%s",0,sizeof(%s)},' % (n, T), n))
            for p, _, _, _ in info[n]:
                lines.append(('{"%s|%s",offsetof(%s,%s),sizeof(((%s*)0)->%s)},' % (n, p, T, p, T, p), n + '|' + p))
        for _ in range(40):
            src, exe = os.path.join(d, 'y_%s.c' % arch), os.path.join(d, 'y_%s.exe' % arch)
            head = base + '\n#include <stddef.h>\n#include <stdio.h>\nstatic const struct { const char* n; int o, s; } T[] = {\n'
            first = head.count('\n') + 1
            with open(src, 'w') as f:
                f.write(head + '\n'.join(l for l, _ in lines) + '\n};\nint main(void) { for (int i = 0; i < sizeof T / sizeof *T; i++) printf("%s %d %d\\n", T[i].n, T[i].o, T[i].s); return 0; }\n')
            r = subprocess.run([cl, '/nologo', '/TC', '/w', '/MD', src, '/Fe' + exe, '/Fo' + os.path.join(d, 'y_%s.obj' % arch)], capture_output=True, env=env)
            if r.returncode == 0:
                o = subprocess.run([exe], capture_output=True, text=True).stdout
                return {a[0]: (int(a[1]), int(a[2])) for a in (l.rsplit(' ', 2) for l in o.splitlines()) if len(a) == 3}
            out = r.stdout.decode('cp857', 'replace')
            bad = {int(m) - first for m in re.findall(r'y_x\d+\.c\((\d+)\): error', out)}
            bad = {b for b in bad if 0 <= b < len(lines)}
            if not bad: print(arch, 'olmadı:', out[-400:]); return {}
            lines = [l for i, l in enumerate(lines) if i not in bad]
        return {}
    with ThreadPoolExecutor(2) as ex: m64, m86 = ex.map(measure, ['x64', 'x86'])
    out = []
    for n in names:
        if n not in m64 or n not in m86: continue
        row = []
        for p, c, ty, arr in info[n]:
            k = n + '|' + p
            if k in m64 and k in m86:
                row.append('%d,%d,%d,%d,%s%s:%s %s' % (m64[k][0], m86[k][0], m64[k][1], m86[k][1], c, arr, ty, p))
        if row: out.append('|'.join([n, ' '.join(sorted(bodies[n][2] - {n})), str(m64[n][1]), str(m86[n][1])] + row))
    own = {l.split('|')[0][4:] for l in out if l.startswith('NES_')}  # kendi bildirimlerimiz başlıktakinin yerine geçer
    out = sorted(l.replace('NES_', '') for l in out if l.split('|')[0] not in own)
    with open(os.path.join(root, 'data', 'structs.txt'), 'w', encoding='utf-8', newline='\n') as f: f.write('\n'.join(out) + '\n')
    print('yazılan yapı %d' % len(out))
    cb, al = callbacks(decls)
    names = {}
    for a, r in al.items(): names.setdefault(r, []).append(a)
    with open(os.path.join(root, 'data', 'callbacks.txt'), 'w', encoding='utf-8', newline='\n') as f:
        for n in sorted(cb):
            _, conv, (rc, rn), ps = cb[n]
            f.write('|'.join([n, ' '.join(sorted(names.get(n, []))), conv, rc + ':' + rn] + ['%s:%s %s' % p for p in ps]) + '\n')
    print('geri çağrı tipi %d' % len(cb))

main()
