#!/usr/bin/env python
"""Windows SDK ve CRT başlıklarından API veritabanı üretir: data/api.txt

Bilgisayarda kurulu başlıkları önişlemciden geçirir, fonksiyon bildirimlerini ve typedef
zincirlerini çözer. Bir şey indirmez. Visual Studio komut isteminde çalıştırın:
    python tools/api_uret.py
Satır biçimi:  ad|çağrı|dönüş|parametre|parametre...      tip = kod:TİPADI ad
  çağrı: s stdcall, c cdecl, v değişken sayıda argüman
  kod:   v void, i/u + boyut (n = işaretçi boyu), f4 f8, h tutamaç, zN yapı (x64) , p<kod> işaretçi
  İşaretçi parametresinin başında yön olabilir: > yalnız yazılır, & okunup yazılır, < yalnız okunur; ardından
  gösterdiği yerin boyu: {1*2} 1. (0'dan) parametre * 2 bayt, {*1*2} o parametrenin gösterdiği sayı, {=520} sabit
"""
import os, re, subprocess, sys, tempfile

sys.stdout.reconfigure(encoding='utf-8')

HEADERS = """winsock2.h ws2tcpip.h mswsock.h windows.h windowsx.h winternl.h ntstatus.h shellapi.h shlobj.h shlwapi.h tlhelp32.h psapi.h dbghelp.h
wincrypt.h bcrypt.h ncrypt.h ntsecapi.h iphlpapi.h icmpapi.h lm.h wininet.h urlmon.h wtsapi32.h userenv.h setupapi.h cfgmgr32.h winspool.h commctrl.h commdlg.h
uxtheme.h dwmapi.h ole2.h oleauto.h objbase.h olectl.h mmsystem.h mmdeviceapi.h dsound.h winver.h powrprof.h windns.h rpc.h rpcdce.h evntrace.h evntprov.h sddl.h aclapi.h
fltuser.h winioctl.h softpub.h wintrust.h mscat.h imm.h gdiplusflat.h msacm.h vfw.h ras.h raserror.h rasdlg.h winldap.h snmp.h mprapi.h
virtdisk.h wlanapi.h bluetoothapis.h dhcpcsdk.h netsh.h lmcons.h sspi.h security.h credui.h wincred.h winuser.h restartmanager.h wer.h
d3d9.h d3d11.h d3d12.h dxgi.h d3dcompiler.h dinput.h xinput.h propsys.h propvarutil.h msi.h msiquery.h cabinet.h fci.h fdi.h
stdio.h stdlib.h string.h wchar.h math.h time.h process.h io.h conio.h direct.h fcntl.h sys/stat.h sys/timeb.h sys/utime.h signal.h locale.h malloc.h mbstring.h ctype.h wctype.h
search.h float.h errno.h setjmp.h stdarg.h corecrt_startup.h corecrt_wstdio.h eh.h new.h crtdbg.h""".split()

# Başlıklarda bulunmayan, zararlı yazılımlarda sık görülen ntdll çağrıları
NT = """
LONG NTAPI NtAllocateVirtualMemory(HANDLE ProcessHandle, PVOID* BaseAddress, ULONG_PTR ZeroBits, PSIZE_T RegionSize, ULONG AllocationType, ULONG Protect);
LONG NTAPI NtFreeVirtualMemory(HANDLE ProcessHandle, PVOID* BaseAddress, PSIZE_T RegionSize, ULONG FreeType);
LONG NTAPI NtProtectVirtualMemory(HANDLE ProcessHandle, PVOID* BaseAddress, PSIZE_T RegionSize, ULONG NewProtect, PULONG OldProtect);
LONG NTAPI NtReadVirtualMemory(HANDLE ProcessHandle, PVOID BaseAddress, PVOID Buffer, SIZE_T Size, PSIZE_T Read);
LONG NTAPI NtWriteVirtualMemory(HANDLE ProcessHandle, PVOID BaseAddress, PVOID Buffer, SIZE_T Size, PSIZE_T Written);
LONG NTAPI NtQueryVirtualMemory(HANDLE ProcessHandle, PVOID BaseAddress, ULONG InfoClass, PVOID Buffer, SIZE_T Length, PSIZE_T ResultLength);
LONG NTAPI NtCreateThreadEx(PHANDLE ThreadHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes, HANDLE ProcessHandle, PVOID StartRoutine, PVOID Argument, ULONG CreateFlags, SIZE_T ZeroBits, SIZE_T StackSize, SIZE_T MaximumStackSize, PVOID AttributeList);
LONG NTAPI NtOpenProcess(PHANDLE ProcessHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes, PVOID ClientId);
LONG NTAPI NtOpenThread(PHANDLE ThreadHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes, PVOID ClientId);
LONG NTAPI NtSuspendThread(HANDLE ThreadHandle, PULONG PreviousSuspendCount);
LONG NTAPI NtResumeThread(HANDLE ThreadHandle, PULONG PreviousSuspendCount);
LONG NTAPI NtGetContextThread(HANDLE ThreadHandle, PCONTEXT Context);
LONG NTAPI NtSetContextThread(HANDLE ThreadHandle, PCONTEXT Context);
LONG NTAPI NtQueueApcThread(HANDLE ThreadHandle, PVOID ApcRoutine, PVOID Arg1, PVOID Arg2, PVOID Arg3);
LONG NTAPI NtTerminateProcess(HANDLE ProcessHandle, LONG ExitStatus);
LONG NTAPI NtTerminateThread(HANDLE ThreadHandle, LONG ExitStatus);
LONG NTAPI NtCreateSection(PHANDLE SectionHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes, PLARGE_INTEGER MaximumSize, ULONG PageProtection, ULONG AllocationAttributes, HANDLE FileHandle);
LONG NTAPI NtOpenSection(PHANDLE SectionHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes);
LONG NTAPI NtMapViewOfSection(HANDLE SectionHandle, HANDLE ProcessHandle, PVOID* BaseAddress, ULONG_PTR ZeroBits, SIZE_T CommitSize, PLARGE_INTEGER SectionOffset, PSIZE_T ViewSize, ULONG InheritDisposition, ULONG AllocationType, ULONG Protect);
LONG NTAPI NtUnmapViewOfSection(HANDLE ProcessHandle, PVOID BaseAddress);
LONG NTAPI NtSetInformationThread(HANDLE ThreadHandle, ULONG InfoClass, PVOID Info, ULONG Length);
LONG NTAPI NtSetInformationProcess(HANDLE ProcessHandle, ULONG InfoClass, PVOID Info, ULONG Length);
LONG NTAPI NtDelayExecution(BOOLEAN Alertable, PLARGE_INTEGER DelayInterval);
LONG NTAPI NtCreateMutant(PHANDLE MutantHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes, BOOLEAN InitialOwner);
LONG NTAPI NtCreateKey(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes, ULONG TitleIndex, PVOID Class, ULONG CreateOptions, PULONG Disposition);
LONG NTAPI NtOpenKey(PHANDLE KeyHandle, ACCESS_MASK DesiredAccess, PVOID ObjectAttributes);
LONG NTAPI NtSetValueKey(HANDLE KeyHandle, PVOID ValueName, ULONG TitleIndex, ULONG Type, PVOID Data, ULONG DataSize);
LONG NTAPI NtQueryValueKey(HANDLE KeyHandle, PVOID ValueName, ULONG InfoClass, PVOID Info, ULONG Length, PULONG ResultLength);
LONG NTAPI NtDeleteKey(HANDLE KeyHandle);
LONG NTAPI NtDeleteFile(PVOID ObjectAttributes);
LONG NTAPI NtReadFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PVOID IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, PULONG Key);
LONG NTAPI NtWriteFile(HANDLE FileHandle, HANDLE Event, PVOID ApcRoutine, PVOID ApcContext, PVOID IoStatusBlock, PVOID Buffer, ULONG Length, PLARGE_INTEGER ByteOffset, PULONG Key);
LONG NTAPI NtLoadDriver(PVOID DriverServiceName);
LONG NTAPI NtSystemDebugControl(ULONG Command, PVOID InputBuffer, ULONG InputLength, PVOID OutputBuffer, ULONG OutputLength, PULONG ReturnLength);
LONG NTAPI NtRaiseHardError(LONG ErrorStatus, ULONG NumberOfParameters, ULONG UnicodeStringParameterMask, PVOID Parameters, ULONG ResponseOption, PULONG Response);
LONG NTAPI RtlAdjustPrivilege(ULONG Privilege, BOOLEAN Enable, BOOLEAN CurrentThread, PBOOLEAN Enabled);
LONG NTAPI RtlCreateUserThread(HANDLE ProcessHandle, PVOID SecurityDescriptor, BOOLEAN CreateSuspended, ULONG StackZeroBits, SIZE_T StackReserve, SIZE_T StackCommit, PVOID StartAddress, PVOID Parameter, PHANDLE ThreadHandle, PVOID ClientId);
LONG NTAPI RtlDecompressBuffer(USHORT CompressionFormat, PUCHAR UncompressedBuffer, ULONG UncompressedBufferSize, PUCHAR CompressedBuffer, ULONG CompressedBufferSize, PULONG FinalUncompressedSize);
LONG NTAPI RtlGetVersion(PVOID VersionInformation);
LONG NTAPI LdrLoadDll(LPCWSTR PathToFile, PULONG Flags, PVOID ModuleFileName, PHANDLE ModuleHandle);
LONG NTAPI LdrGetProcedureAddress(PVOID ModuleHandle, PVOID FunctionName, ULONG Ordinal, PVOID* FunctionAddress);
LONG NTAPI LdrGetDllHandle(LPCWSTR PathToFile, PULONG Flags, PVOID ModuleFileName, PHANDLE ModuleHandle);
ULONG NTAPI DbgPrint(const char* Format, ...);
PVOID NTAPI RtlAllocateHeap(PVOID HeapHandle, ULONG Flags, SIZE_T Size);
BOOLEAN NTAPI RtlFreeHeap(PVOID HeapHandle, ULONG Flags, PVOID BaseAddress);
PVOID NTAPI RtlImageNtHeader(PVOID Base);
"""

PTRINT = {n: s for n, s in [(x, 'i') for x in "INT_PTR LONG_PTR SSIZE_T LPARAM LRESULT intptr_t ptrdiff_t SHANDLE_PTR".split()] +
          [(x, 'u') for x in "UINT_PTR ULONG_PTR DWORD_PTR SIZE_T size_t WPARAM uintptr_t HANDLE_PTR SOCKET KAFFINITY".split()]}
BASE = {'char': 'c1', 'signed char': 'i1', 'unsigned char': 'u1', 'short': 'i2', 'unsigned short': 'u2', 'int': 'i4', 'unsigned int': 'u4', 'unsigned': 'u4', 'long': 'i4',
        'unsigned long': 'u4', 'long long': 'i8', 'unsigned long long': 'u8', '__int64': 'i8', 'unsigned __int64': 'u8', 'float': 'f4', 'double': 'f8', 'long double': 'f8', 'void': 'v',
        'wchar_t': 'w2', '_Bool': 'u1', '__int8': 'i1', 'unsigned __int8': 'u1', '__int16': 'i2', 'unsigned __int16': 'u2', '__int32': 'i4', 'unsigned __int32': 'u4', 'signed int': 'i4',
        'signed long': 'i4', 'signed short': 'i2', 'bool': 'u1', 'va_list': 'pc', 'signed __int64': 'i8', 'signed __int32': 'i4', 'signed __int8': 'i1', 'signed __int16': 'i2'}
SPECIAL = {'BOOL': 'b4', 'BOOLEAN': 'b1', 'WCHAR': 'w2', 'CHAR': 'c1', 'TCHAR': 'w2', 'HANDLE': 'h'}

# wininet ile birlikte kullanılamayan ya da öncesinde başka başlık isteyenler ayrı ayrı işlenir
EXTRA = [['winhttp.h'], ['ntsecapi.h'], ['mmreg.h', 'msacm.h'], ['credui.h'], ['wer.h'], ['fwpmu.h'], ['ntddvdeo.h'], ['sqlext.h'], ['lmaccess.h', 'lmapibuf.h', 'lmshare.h', 'lmuse.h'],
         ['compressapi.h'], ['appmodel.h'], ['processsnapshot.h'], ['hidsdi.h'], ['winusb.h'], ['wincodec.h'], ['vsstyle.h', 'vssym32.h'], ['userenv.h', 'profinfo.h'], ['ktmw32.h'],
         ['wlanapi.h'], ['mfapi.h'], ['magnification.h'], ['physicalmonitorenumerationapi.h'], ['highlevelmonitorconfigurationapi.h'], ['perflib.h'], ['pdh.h'], ['resapi.h'], ['tbs.h'],
         ['wsnmp32.h'], ['msports.h'], ['avrt.h'], ['amsi.h'], ['fileapi.h', 'ioapiset.h'], ['dbghelp.h'], ['imagehlp.h']]

def sal_macros():
    """sal.h içindeki _In_ / _Out_ / _Inout_ makrolarını, ayrıştırıcının göreceği işaretlere çevirir."""
    out, seen = [], set()
    for d in os.environ.get('INCLUDE', '').split(';'):
        p = os.path.join(d, 'sal.h')
        if not os.path.isfile(p): continue
        for m in re.finditer(r'^\s*#\s*define\s+(_(?:Out|Inout|In|Outptr|COM_Outptr)\w*_)(\(([^)]*)\))?', open(p, encoding='latin-1').read(), re.M):
            n, args = m.group(1), m.group(3)
            if n in seen or n.startswith('_In_function') or n.startswith('_Interlocked') or '_impl_' in n: continue
            seen.add(n)
            k = 'b' if n.startswith('_Inout') else 'i' if n.startswith('_In_') else 'o'
            if 'ptr_' in n: size = '0'  # işaretçinin işaretçisi: boyu tipinden belli
            else: size = args.split(',')[0].strip() if args is not None and re.search('writes|reads|updates', n) else '0'
            unit = 'b' if 'bytes' in n else 'e'
            out.append('#undef %s\n#define %s%s __ns%s%s__(%s)' % (n, n, m.group(2) or '', k, unit, size))
        break
    return '#include <sal.h>\n#ifdef NESTER_SAL\n' + '\n'.join(out) + '\n#endif\n'

def preprocess(headers, nt):
    """Hangi başlıklar birlikte derlenebiliyorsa onları kullanır."""
    use = list(headers)
    d = tempfile.mkdtemp(prefix='nester_api')
    while True:
        src = os.path.join(d, 'a.c')
        with open(src, 'w') as f:
            f.write('#define UNICODE\n#define _UNICODE\n#define _WIN32_WINNT 0x0A00\n#define NTDDI_VERSION 0x0A00000C\n#define SECURITY_WIN32\n#define COBJMACROS\n#define UMDF_USING_NTSTATUS\n#define _CRT_RAND_S\n')
            f.write('#pragma warning(disable:4005 4668)\n' + sal_macros())
            for h in use:
                f.write('#include <%s>\n' % h)
            if nt: f.write(NT)
        r = subprocess.run(['cl', '/nologo', '/E', '/TC', '/DNESTER_SAL', src], capture_output=True)
        t = r.stdout.decode('utf-8', 'replace')
        if r.returncode == 0:
            # Bildirimlerin birlikte geçerli olduğunu da sına
            c = subprocess.run(['cl', '/nologo', '/c', '/TC', '/w', '/Fo' + os.path.join(d, 'a.obj'), src], capture_output=True)
            if c.returncode == 0:
                return t, use, d
            r = c
        out = (r.stderr + r.stdout).decode('cp857', 'replace')
        m = re.search(r"'([\w/\.]+\.h)'", out) if 'C1083' in out else None
        bad = m.group(1) if m and m.group(1) in use else None
        if not bad:
            m = re.search(r'([\w\.]+\.h)\(\d+\)\s*:\s*(?:fatal )?error', out)
            low = {h.split('/')[-1].lower(): h for h in use}
            bad = low.get(m.group(1).lower()) if m else None
        if not bad:
            if len(use) <= 1: return '', [], d
            bad = use[-1]
        print('  atlanan başlık:', bad)
        use.remove(bad)
        if not use: return '', [], d

def split_decls(t):
    """Üst düzey bildirimleri ayırır; gövdeli fonksiyonların gövdesini atar."""
    t = re.sub(r'^\s*#.*$', '', t, flags=re.M)
    t = re.sub(r'__pragma\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', ' ', t)
    out, depth, cur, par, i, n = [], 0, [], 0, 0, len(t)
    body = None
    for m in re.finditer(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|[{};()]|[^{};()"\']+', t):
        s = m.group(0)
        if s == '(' and depth == 0: par += 1
        if s == ')' and depth == 0: par -= 1
        if s == '{':
            depth += 1
            if depth == 1: body = len(cur)
        cur.append(s)
        if s == '}':
            depth -= 1
            if depth == 0:
                head = ''.join(cur[:body]).strip()
                if head.endswith(')'):  # fonksiyon gövdesi
                    out.append(head); cur = []
        elif s == ';' and depth == 0 and par == 0:
            out.append(''.join(cur[:-1]).strip()); cur = []
    return out

def clean(s):
    s = re.sub(r'__declspec\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', ' ', s)
    s = re.sub(r'\b(extern|static|__inline|__forceinline|inline|_inline|const|volatile|__unaligned|__ptr64|__ptr32|__w64|__restrict|register|__noreturn|_Noreturn)\b', ' ', s)
    s = re.sub(r'\[[^\]]*\]', lambda m: '[]', s)
    return re.sub(r'\s+', ' ', s).strip()

typedefs, structs = {}, set()

def parse_type(s):
    """'struct _X *' -> (taban, yıldız sayısı)"""
    s = s.strip()
    stars = s.count('*')
    b = re.sub(r'\b(struct|union|enum|const)\b', '', s.replace('*', ' '))
    kind = 'enum' if re.search(r'\benum\b', s) else 'struct' if re.search(r'\b(struct|union)\b', s) else ''
    return re.sub(r'\s+', ' ', b).strip(), stars, kind

def code(t, depth=0):
    base, stars, kind = parse_type(t)
    if depth > 24: return 'v'
    if base == '__fn': return 'p' * max(stars - 1, 0) + 'pf' if stars else 'v'
    if stars == 0:
        if base in SPECIAL: return SPECIAL[base]
        if base in PTRINT: return PTRINT[base] + 'n'
        if base in BASE: return BASE[base]
        if kind == 'enum': return 'i4'
        if kind == 'struct': return 'z' if not base.startswith('H') or not base.endswith('__') else 'zh'
        if base in typedefs:
            c = code(typedefs[base], depth + 1)
            if c == 'pzh': return 'h'
            if c == 'h' : return 'h'
            return c
        return 'z'
    inner = ('struct ' if kind == 'struct' else 'enum ' if kind == 'enum' else '') + base + '*' * (stars - 1)
    c = code(inner, depth + 1)
    if c == 'zh': return 'h'
    return 'p' + (c if len(c) < 4 else c[:3])

def add_typedef(d):
    d = d[len('typedef'):].strip()
    d = re.sub(r'__declspec\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', ' ', d).strip()  # DECLSPEC_ALIGN(16) ...
    m = re.match(r'(struct|union|enum)\s*(\w*)\s*\{', d)
    if m:
        close = d.rindex('}')
        tag = m.group(2) or None
        names = clean(d[close + 1:]).split(',')
        plain = next((n.strip() for n in names if re.fullmatch(r'\w+', n.strip())), None)
        base = m.group(1) + ' ' + (tag or plain or '_anon')
        for n in names:
            n = n.strip()
            mm = re.fullmatch(r'(\**)\s*(\w+)', n.replace('* ', '*'))
            if mm: typedefs[mm.group(2)] = base + mm.group(1)
        return
    d = clean(d)
    m = re.search(r'\(\s*(?:__\w+\s*)*\**\s*(\w+)\s*\)\s*\(', d)
    if m:  # fonksiyon işaretçisi
        typedefs[m.group(1)] = '__fn*'
        return
    if '(' in d: return
    if '{' in d: return
    parts = d.split(',')
    m = re.fullmatch(r'(.*?[\s\*])(\w+)\s*(\[\])?', parts[0].strip())
    if not m: return
    first = m.group(1).strip()
    typedefs[m.group(2)] = first + ('*' if m.group(3) else '')
    root = first.rstrip('* ')
    for p in parts[1:]:
        mm = re.fullmatch(r'(\**)\s*(\w+)\s*(\[\])?', p.strip().replace('* ', '*'))
        if mm: typedefs[mm.group(2)] = root + mm.group(1) + ('*' if mm.group(3) else '')

def split_params(s):
    out, d, cur = [], 0, ''
    for c in s:
        if c == '(' : d += 1
        if c == ')' : d -= 1
        if c == ',' and d == 0: out.append(cur); cur = ''
        else: cur += c
    if cur.strip(): out.append(cur)
    return out

MARK = re.compile(r'__ns([oib])([be])__\s*\(((?:[^()]|\([^()]*\))*)\)')

def parse_func(d):
    raw = d
    const_char = lambda s: s
    d = re.sub(r'__declspec\s*\((?:[^()]|\((?:[^()]|\([^()]*\))*\))*\)', ' ', d)
    d = re.sub(r'\b(extern|static|__inline|__forceinline|inline|_inline|volatile|__unaligned|__ptr64|__ptr32|__w64|__restrict|register)\b', ' ', d)
    d = re.sub(r'\s+', ' ', d).strip()
    m = re.match(r'^([\w\s\*]+?)\b(\w+)\s*\((.*)\)$', d)
    if not m: return None
    head, name, params = m.group(1), m.group(2), m.group(3)
    if name.startswith('__pragma') or name in ('if', 'while', 'for', '__declspec', '_Static_assert', 'static_assert'): return None
    conv = 's' if re.search(r'__stdcall|_stdcall', head) else 'c'
    ret = re.sub(r'\b(__stdcall|_stdcall|__cdecl|_cdecl|__fastcall|__vectorcall|const)\b', ' ', head).strip()
    if not ret or ret.split()[0] in ('typedef', 'return', 'else'): return None
    ps, marks = [], []
    for i, p in enumerate(split_params(params)):
        mk = MARK.search(p)
        p = MARK.sub(' ', p).strip()
        if p and p not in ('void', '...'): marks.append(mk.groups() if mk else None)
        if p == 'void' or not p: continue
        if p == '...': conv = 'v'; continue
        fm = re.search(r'\(\s*(?:__\w+\s*)*\*+\s*(\w*)\s*\)\s*\(', p)
        if fm: ps.append(('pf', 'void*', fm.group(1) or 'a%d' % (i + 1))); continue
        p2 = re.sub(r'\[[^\]]*\]', '[]', p)
        p2 = re.sub(r'\*\s*const\b', '*', p2)  # "char* const p": işaretçinin kendisi sabit
        cst = bool(re.search(r'\bconst\b', p2))
        p2 = re.sub(r'\bconst\b', ' ', p2)
        mm = re.fullmatch(r'\s*(.*?)\s*(\b\w+)?\s*((?:\[\])*)\s*', p2)
        ty, nm, arr = mm.group(1), mm.group(2), mm.group(3)
        if nm and (not ty or ty in ('struct', 'enum', 'union') or nm in ('int', 'char', 'long', 'short', 'double', 'float')):
            ty, nm = (ty + ' ' + nm).strip(), None
        ty = re.sub(r'\s+', ' ', ty).strip() + '*' * (arr.count('['))
        ty = re.sub(r'\s*\*', '*', re.sub(r'\b(struct|union|enum) ', '', ty)) if True else ty
        full = p2 if False else ty
        c = code(('struct ' if re.search(r'\b(struct|union)\b', p2) else 'enum ' if re.search(r'\benum\b', p2) else '') + ty)
        ps.append((c, ('const ' if cst and '*' in ty else '') + ty, nm or 'a%d' % (i + 1)))
    ps = with_marks(ps, marks)
    ret = MARK.sub(' ', ret).strip()
    rcode = code(re.sub(r'\b(static)\b', '', ret))
    rname = re.sub(r'\s*\*', '*', re.sub(r'\b(struct|union|enum) ', '', ret))
    return name, conv, (rcode, re.sub(r'\s+', ' ', rname)), ps

ELEM = {'c1': 1, 'w2': 2, 'u1': 1, 'i1': 1, 'u2': 2, 'i2': 2, 'u4': 4, 'i4': 4, 'b4': 4, 'u8': 8, 'i8': 8, 'f4': 4, 'f8': 8, 'v': 1}
def with_marks(ps, marks):
    names = [nm for _, _, nm in ps]
    out = []
    for (c, ty, nm), m in zip(ps, marks):
        if m and c.startswith('p') and c != 'pf':
            k, unit, size = m
            size = re.sub(r'\s+', '', size).strip('()')
            mul = 1 if unit == 'b' else ELEM.get(c[1:], 0)
            ln = ''
            if mul and size != '0':
                star = size.startswith('*')
                if size.lstrip('*') in names: ln = '{%s%d*%d}' % ('*' if star else '', names.index(size.lstrip('*')), mul)
                elif re.fullmatch(r'\d+', size): ln = '{=%d}' % (int(size) * mul)
            if k != 'i' or ln: c = {'o': '>', 'b': '&', 'i': '<'}[k] + ln + c
        out.append((c, ty, nm))
    return out

def sizes(names, d):
    """Değerle geçen yapıların boyutunu küçük bir programla ölçer."""
    names = [n for n in names if re.fullmatch(r'\w+', n)]
    base = open(os.path.join(d, 'a.c')).read()
    first = base.count('\n') + 4
    expr = {n: n for n in names}
    for _ in range(12):
        src, exe = os.path.join(d, 's.c'), os.path.join(d, 's.exe')
        with open(src, 'w') as f:
            f.write(base + '\n#include <stdio.h>\nint main(void){\n' + ''.join('printf("%s %%d\\n",(int)sizeof(%s));\n' % (n, expr[n]) for n in names) + 'return 0;}\n')
        r = subprocess.run(['cl', '/nologo', '/TC', '/w', '/MD', src, '/Fe' + exe, '/Fo' + os.path.join(d, 's.obj')], capture_output=True)
        if r.returncode == 0:
            return {k: int(v) for k, v in (l.split() for l in subprocess.run([exe], capture_output=True, text=True).stdout.split('\n') if ' ' in l)}
        out = r.stdout.decode('cp857', 'replace')
        bad = {names[int(m) - first] for m in re.findall(r's\.c\((\d+)\): error', out) if 0 <= int(m) - first < len(names)}
        if not bad:
            print('  boyut ölçülemedi:', out[-300:])
            break
        for n in bad:  # önce "struct ad" olarak dene, olmazsa listeden çıkar
            if expr[n] == n: expr[n] = 'struct ' + n
            else: names.remove(n)
    return {}

def main():
    root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    t, used, d = preprocess(HEADERS, True)
    decls = split_decls(t)
    from concurrent.futures import ThreadPoolExecutor
    with ThreadPoolExecutor(6) as ex:
        for t2, u2, _ in ex.map(lambda h: preprocess(['windows.h'] + h, False), EXTRA):
            decls += split_decls(t2)
            used += u2[1:]
    funcs = {}
    for x in decls:
        if x.startswith('typedef'): add_typedef(x)
    for x in decls:
        if x.startswith('typedef') or '(' not in x: continue
        x = re.sub(r'^\s*(?:extern\s+"C"\s*)', '', x)
        try: f = parse_func(x)
        except Exception: f = None
        if f and f[0] not in funcs: funcs[f[0]] = f
    byval = set()
    for f in funcs.values():
        for c, ty, nm in f[3] + [(f[2][0], f[2][1], '')]:
            if c == 'z': byval.add(ty)
    sz = sizes(sorted(byval), d)
    fix = lambda c, ty: 'z%d' % sz[ty] if c == 'z' and ty in sz else c
    lines = []
    for n in sorted(funcs):
        name, conv, (rc, rn), ps = funcs[n]
        if name.startswith('_mm') or name.startswith('__m') and name[3:4].isdigit(): continue
        lines.append('|'.join([name, conv, fix(rc, rn) + ':' + rn] + ['%s:%s %s' % (fix(c, ty), ty, nm) for c, ty, nm in ps]))
    with open(os.path.join(root, 'data', 'api.txt'), 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join(lines) + '\n')
    print('başlık %d, bildirim %d, typedef %d, API %d, değerle yapı %d/%d' % (len(set(used)), len(decls), len(typedefs), len(lines), len(sz), len(byval)))

if __name__ == '__main__':
    main()
