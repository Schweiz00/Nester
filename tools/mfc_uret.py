# Ghidra'nın MFC sıra numarası tablolarını (Features/Base/data/symbols/win32|win64/mfc*.exports) tek sıkıştırılmış dosyaya çevirir.
# Kullanım: mfc_uret.py <Ghidra\Features\Base\data\symbols> <data\mfc.dat>
# Biçim: "NSTR", açık boy (u32), LZMS akışı (Windows Compression API). Açılınca satırlar: "#mfc42.dll 32" başlığı, ardından "SIRA AD".
import ctypes, html, os, re, struct, sys
from ctypes import wintypes

LZMS = 5
def sikistir(d):
    cab = ctypes.WinDLL('cabinet')
    h = wintypes.HANDLE()
    if not cab.CreateCompressor(LZMS, None, ctypes.byref(h)): raise ctypes.WinError()
    n = ctypes.c_size_t()
    cab.Compress(h, d, ctypes.c_size_t(len(d)), None, ctypes.c_size_t(0), ctypes.byref(n))
    b = ctypes.create_string_buffer(n.value)
    if not cab.Compress(h, d, ctypes.c_size_t(len(d)), b, n, ctypes.byref(n)): raise ctypes.WinError()
    cab.CloseCompressor(h)
    return b.raw[:n.value]

def main():
    kok, hedef = sys.argv[1:3]
    o, toplam = [], 0
    dosyalar = sorted((f, w) for w in ('32', '64') for f in os.listdir(os.path.join(kok, 'win' + w)) if f.startswith('mfc') and f.endswith('.exports'))
    for f, w in dosyalar:  # aynı DLL'in sürümleri yan yana: daha iyi sıkışır
        t = open(os.path.join(kok, 'win' + w, f), encoding='utf-8').read()
        v = {}
        for m in re.finditer(r'<EXPORT ORDINAL="(\d+)" NAME="([^"]*)"', t):
            if m[2] and not m[2].startswith('Ordinal_'): v.setdefault(int(m[1]), html.unescape(m[2]))
        o.append(f'#{f[:-8]}.dll {w}')
        o += [f'{k} {v[k]}' for k in sorted(v)]
        toplam += len(v)
    d = ('\n'.join(o) + '\n').encode('ascii')
    c = sikistir(d)
    open(hedef, 'wb').write(b'NSTR' + struct.pack('<I', len(d)) + c)
    print(f'{len(dosyalar)} DLL, {toplam} ad, {len(d) / 1e6:.1f} MB -> {len(c) / 1e6:.2f} MB')
main()
