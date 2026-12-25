# Kötü niyetli dosya testi: başka dosyaya gerek duymadan, küçük ama okuyucuyu kilitleyecek ya da belleği dolduracak PE ve
# nesne dosyaları üretir; nester-cli her birini kısa sürede, sınırlı bellekle açabilmelidir. Üretilen dosyalar çalıştırılmaz.
# Kullanım: python kotu_test.py <nester-cli.exe> <çalışma klasörü> [ad...]
import concurrent.futures as cf, ctypes, pathlib, struct, subprocess, sys
from ctypes import wintypes as W
sys.stdout.reconfigure(encoding='utf-8')
cli = str(pathlib.Path(sys.argv[1]).resolve()); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
SURE, BELLEK = 25, 1200  # işlemci saniyesi (bilgisayarın yükü ölçüyü değiştirmez), MB: sağlam sürüm birkaç saniye ve birkaç yüz MB ister
BEKLEME = 240            # saniye: işlemciyi hiç kullanmadan takılan da yakalanır
P = struct.pack

# ---- en küçük PE: kod bölümü (hep "ret"), veri bölümü, istenirse sona eklenen COFF sembol tablosu
class Veri:
    def __init__(s, rva): s.rva, s.b = rva, bytearray()
    def koy(s, x, hiza=4):
        while len(s.b) % hiza: s.b.append(0)
        s.b += x; return s.rva + len(s.b) - len(x)
    def yeri(s): return s.rva + len(s.b)
def yuvarla(n, k): return (n + k - 1) // k * k
KOD, TABAN = 0x1000, {64: 0x140000000, 32: 0x400000}
def pe(bit, veri, dizin={}, kod=0x1000, sembol=b'', adet=0, bosluk=0):
    c = b'\xc3' * kod; d = bytes(veri.b); vrva = veri.rva; ham = 0x400
    vs = max(len(d), 1) + bosluk; toplam = yuvarla(vrva + vs, 0x1000); cr, dr = yuvarla(len(c), 0x200), yuvarla(len(d), 0x200)
    dizinler = b''.join(P('<II', *dizin.get(i, (0, 0))) for i in range(16)); yer = ham + cr + dr
    if bit == 64: opt = P('<HBBIIIIIQIIHHHHHHIIIIHHQQQQII', 0x20B, 14, 0, len(c), len(d), 0, KOD, KOD, TABAN[64], 0x1000, 0x200, 6, 0, 0, 0, 6, 0, 0, toplam, ham, 0, 3, 0, 1 << 20, 1 << 12, 1 << 20, 1 << 12, 0, 16)
    else: opt = P('<HBBIIIIIIIIIHHHHHHIIIIHHIIIIII', 0x10B, 14, 0, len(c), len(d), 0, KOD, KOD, vrva, TABAN[32], 0x1000, 0x200, 6, 0, 0, 0, 6, 0, 0, toplam, ham, 0, 3, 0, 1 << 20, 1 << 12, 1 << 20, 1 << 12, 0, 16)
    opt += dizinler
    fh = P('<HHIIIHH', 0x8664 if bit == 64 else 0x14C, 2, 0, yer if adet else 0, adet, len(opt), 0x22 if bit == 64 else 0x102)
    def bolum(ad, v, rva, r, o, f): return ad.ljust(8, b'\0') + P('<IIIIIIHHI', v, rva, r, o, 0, 0, 0, 0, f)
    bas = b'MZ' + bytes(58) + P('<I', 0x40) + b'PE\0\0' + fh + opt + bolum(b'.text', len(c), KOD, cr, ham, 0x60000020) + bolum(b'.rdata', vs, vrva, dr, ham + cr, 0x40000040)
    return bas.ljust(ham, b'\0') + c.ljust(cr, b'\0') + d.ljust(dr, b'\0') + sembol
def semboller(n, ad, bolum=1): return b''.join(P('<IIIhHBB', 0, 4, i % 0x1000, bolum, 0x20, 2, 0) for i in range(n)) + P('<I', 5 + len(ad)) + ad + b'\0'
def cozulen(boy): return b'_Z1fI' + b'St6vectorIiSaIiEE' * (boy // 17) + b'Evv'  # çözülmesi uzun süren ad

# ---- dosyalar
def sembol_uzun(): n = 400000; return pe(64, Veri(0x2000), sembol=semboller(n, b'a' * 9000), adet=n), 'exe'
def sembol_cozulen(): n = 200000; return pe(64, Veri(0x2000), sembol=semboller(n, cozulen(6800)), adet=n), 'exe'
def nesne_uzun():
    n = 400000; kod = b'\xc3' * 0x1000
    return P('<HHIIIHH', 0x8664, 1, 0, 60 + len(kod), n, 0, 0) + b'.text\0\0\0' + P('<IIIIIIHHI', 0, 0, len(kod), 60, 0, 0, 0, 0, 0x60500020) + kod + semboller(n, b'a' * 9000), 'obj'
def disa_aktarma():
    v = Veri(0x2000); n = 65536; ad = v.koy(cozulen(4000) + b'\0'); lib = v.koy(b'a.dll\0')
    f = v.koy(P('<I', KOD) * n); a = v.koy(P('<I', ad) * n); o = v.koy(P('<%dH' % n, *range(n)))
    return pe(64, v, {0: (v.koy(P('<IIHHIIIIIII', 0, 0, 0, 0, lib, 1, n, n, f, a, o)), 40)}), 'dll'
def ice_aktarma():
    v = Veri(0x2000); ad = v.koy(b'\0\0?' + b'V?$a@H@@' * 120 + b'@@\0'); lib = v.koy(b'a.dll\0'); t = P('<Q', ad) * 65535 + bytes(8)
    d = b''.join(P('<IIIII', x, 0, 0, lib, x) for x in (v.koy(t, 8), v.koy(t, 8)))
    return pe(64, v, {1: (v.koy(d + bytes(20)), 60)}), 'exe'
def taban_siniflar():  # binlerce sınıf, hepsi aynı 4096'lık taban dizisini gösterir
    v = Veri(0x2000); n = 4096
    td = [v.koy(P('<QQ', TABAN[64] + KOD, 0) + b'.?AVk%05d' % i + b'a' * 1000 + b'@@\0', 8) for i in range(3000)]
    bcd = v.koy(P('<IIIIIII', td[0], 0, 0, 0xFFFFFFFF, 0, 0x40, 0)); dizi = v.koy(P('<I', bcd) * n); chd = v.koy(P('<IIII', 0, 0, n, dizi)); tablo = []
    for t in td:
        c = v.koy(bytes(24)); struct.pack_into('<IIIIII', v.b, c - v.rva, 1, 0, 0, t, chd, c); tablo.append(c)
    for c in tablo: v.koy(P('<QQ', TABAN[64] + c, TABAN[64] + KOD), 8)
    return pe(64, v), 'dll'
def hata_tablosu():  # her fonksiyonun kaydı ayrı, durum ve adres dizileri ortak
    v = Veri(0x20000); durum = v.koy(P('<iI', -1, KOD) * 65536); ip = v.koy(b''.join(P('<Ii', KOD + i % 0x8000, i % 65536) for i in range(100000)))
    kayit = []
    for i in range(3000):
        fi = v.koy(P('<IIIIIIIII', 0x19930522, 65536, durum, 0, 0, 100000, ip, 0, 0, ) + P('<I', 0)); ui = v.koy(P('<BBBBI', 0x19, 0, 0, 0, KOD) + P('<I', fi)); kayit.append(P('<III', KOD + i * 16, KOD + i * 16 + 16, ui))
    return pe(64, v, {3: (v.koy(b''.join(kayit)), 12 * len(kayit))}, kod=0x10000), 'dll'
def kapsam_tablosu():  # __C_specific_handler: binlerce fonksiyon aynı 4096 satırlık tabloyu gösterir
    v = Veri(0x100000); ui = v.koy(P('<BBBBI', 0x09, 0, 0, 0, KOD) + P('<I', 4096) + P('<IIII', KOD, KOD + 8, KOD + 32, KOD + 64) * 4096); n = 40000
    return pe(64, v, {3: (v.koy(b''.join(P('<III', KOD + i * 16, KOD + i * 16 + 16, ui) for i in range(n))), 12 * n)}, kod=16 * n), 'dll'
def eh_frame(cie_ek, fde, n):  # 32 bit GCC kayıtları
    v = Veri(0x100000)
    k = bytes([1]) + b'zR\0' + bytes([1, 0x7C, 8, 1, 0x1B, 0x0C, 4, 4, 0x88, 1]) + cie_ek; k += bytes(-len(k) % 4); v.koy(P('<II', len(k) + 4, 0) + k)
    for i in range(n):
        g = P('<ii', 0, 3) + bytes([0]) + fde; g += bytes(-len(g) % 4); at = v.yeri(); v.koy(P('<IIi', len(g) + 4, at + 4 - 0x100000, KOD + i * 3 - (at + 8)) + g[4:])
    v.koy(bytes(4)); return pe(32, v, kod=max(0x1000, 3 * n)), 'exe'
def gcc_uzunluk(): return eh_frame(b'', b'\x0f\xf5' + b'\xff' * 8 + b'\x01', 4)  # uzunluk 64 bitte taşar: imleç aynı komuta döner
def gcc_ortak(): return eh_frame(bytes(2 << 20), b'\x44', 10000)                # her fonksiyon 2 MB'lık ortak komutu yeniden işletir
def kaynak_agaci():  # kendini gösteren kaynak dizini
    v = Veri(0x2000); n = 3000; r = v.koy(P('<IIHHHH', 0, 0, 0, 0, 0, n) + P('<II', 1, 0x80000000) * n); return pe(64, v, {2: (r, len(v.b))}), 'exe'
def bos_bolge(): v = Veri(0x2000); v.koy(b'veri\0'); return pe(64, v, bosluk=0x18000000), 'exe'  # 400 MB, dosyada yok

# ---- süre ve bellek sınırıyla çalıştırma
K = ctypes.WinDLL('kernel32', use_last_error=True); K.CreateJobObjectW.restype = W.HANDLE; K.CreateJobObjectW.argtypes = [ctypes.c_void_p, W.LPCWSTR]
K.SetInformationJobObject.argtypes = [W.HANDLE, ctypes.c_int, ctypes.c_void_p, W.DWORD]; K.AssignProcessToJobObject.argtypes = [W.HANDLE, W.HANDLE]
K.QueryInformationJobObject.argtypes = [W.HANDLE, ctypes.c_int, ctypes.c_void_p, W.DWORD, ctypes.c_void_p]; K.CloseHandle.argtypes = [W.HANDLE]
class Temel(ctypes.Structure): _fields_ = [('a', ctypes.c_int64 * 2), ('bayrak', W.DWORD), ('b', ctypes.c_size_t * 2), ('c', W.DWORD), ('d', ctypes.c_size_t), ('e', W.DWORD * 2)]
class Sinir(ctypes.Structure): _fields_ = [('t', Temel), ('io', ctypes.c_uint64 * 6), ('islem', ctypes.c_size_t), ('toplam', ctypes.c_size_t), ('tepe', ctypes.c_size_t), ('tepe2', ctypes.c_size_t)]
def kos(cmd, girdi):
    j = K.CreateJobObjectW(None, None); x = Sinir(); x.t.bayrak = 0x2000 | 0x100 | 0x2; x.islem = BELLEK << 20; x.t.a[0] = SURE * 10**7  # işlem başına bellek ve süre; tutamak kapanınca öldür
    assert K.SetInformationJobObject(j, 9, ctypes.byref(x), ctypes.sizeof(x)), ctypes.get_last_error()
    p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, creationflags=0x4 | 0x4000)  # askıda başlar, düşük öncelik
    assert K.AssignProcessToJobObject(j, int(p._handle)); ctypes.WinDLL('ntdll').NtResumeProcess(W.HANDLE(int(p._handle)))
    try: o = p.communicate(girdi, timeout=BEKLEME)[0]; c = p.returncode & 0xFFFFFFFF
    except subprocess.TimeoutExpired: p.kill(); o = p.communicate()[0]; c = None
    n = (ctypes.c_int64 * 6)(); K.QueryInformationJobObject(j, 1, n, 48, None); K.QueryInformationJobObject(j, 9, ctypes.byref(x), ctypes.sizeof(x), None)
    K.CloseHandle(j); return c, (n[0] + n[1]) / 1e7, x.tepe >> 20, o.decode('utf-8', 'replace')  # n: kullanıcı ve çekirdek süresi

def dene(f):
    veri, uz = f(); yol = ws / f'{f.__name__}.{uz}'; yol.write_bytes(veri)
    yol.read_bytes()  # virüs koruması dosyayı ilk açılışta tarar, bazılarında uzun sürer: ölçüme karışmasın
    c, s, mb, o = kos([cli, str(yol), 'betik', '-'], b'ozet\nsiniflar\n')  # pencerenin açılışıyla aynı yol
    neden = f'{BEKLEME} saniyede açılmadı' if c is None else f'{SURE} işlemci saniyesinde açılmadı' if c == 0xC0000044 else f'çıkış kodu {c:#x}' if c else '' if 'fonksiyon' in o else 'özet eksik: ' + o.strip()[-200:]
    return f.__name__, len(veri), s, mb, neden
hepsi = [sembol_uzun, sembol_cozulen, nesne_uzun, disa_aktarma, ice_aktarma, taban_siniflar, hata_tablosu, kapsam_tablosu, gcc_uzunluk, gcc_ortak, kaynak_agaci, bos_bolge]
secili = [f for f in hepsi if f.__name__ in sys.argv[3:] or len(sys.argv) < 4]; hata = 0
with cf.ThreadPoolExecutor(3) as h:
    for ad, boy, s, mb, neden in h.map(dene, secili):
        hata += bool(neden); print(f'{"HATA" if neden else "iyi "} {ad:<16} {boy / 1048576:5.1f} MB dosya: {s:5.1f} sn, {mb:4} MB bellek' + (' | ' + neden if neden else ''), flush=True)
print(f'{len(secili) - hata} iyi, {hata} hata'); sys.exit(hata != 0)
