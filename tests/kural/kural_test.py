# Detect It Easy kuralları: bilinen imza taşıyan örnekler tanınmalı, temiz dosyada paketleyici çıkmamalı, bozuk dosya takılmamalı.
# Kullanım: python kural_test.py <nester-cli.exe> <çalışma klasörü>
import concurrent.futures as cf, ctypes, pathlib, random, re, struct, subprocess, sys, time
sys.stdout.reconfigure(encoding='utf-8')
cli = pathlib.Path(sys.argv[1]).resolve(); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
YAVAS = 0x4000; hata = 0; sayi = 0
def bak(ad, sart, ek=''):
    global hata, sayi
    sayi += 1
    if not sart: hata += 1; print('HATA', ad, str(ek)[:900])
def cal(f, komut='kurallar', sure=60):
    r = subprocess.run([str(cli), str(f), komut] + (['-'] if komut == 'betik' else []), input=b'ozet', capture_output=True, timeout=sure, creationflags=YAVAS)
    return r.returncode, r.stdout.decode('utf-8', 'replace')

class Pe:
    def __init__(s, f):
        s.d = bytearray(pathlib.Path(f).read_bytes()); s.nt = struct.unpack_from('<I', s.d, 60)[0]; s.x64 = struct.unpack_from('<H', s.d, s.nt + 24)[0] == 0x20B
        s.tablo = s.nt + 24 + struct.unpack_from('<H', s.d, s.nt + 20)[0]; s.n = struct.unpack_from('<H', s.d, s.nt + 6)[0]
        e = struct.unpack_from('<I', s.d, s.nt + 40)[0]; s.giris = next((ro + e - va for vs, va, rs, ro in (struct.unpack_from('<4I', s.d, s.tablo + 40 * k + 8) for k in range(s.n)) if va <= e < va + max(vs, rs)), 0)
    def ad(s, k, yeni): s.d[s.tablo + 40 * k:s.tablo + 40 * k + 8] = yeni.encode().ljust(8, b'\0'); return s
    def koy(s, onalti, yer=None): b = bytes.fromhex(onalti.replace('.', '0')); y = s.giris if yer is None else yer; s.d[y:y + len(b)] = b; return s
    def yaz(s, ad): f = ws / ad; f.write_bytes(s.d); return f

p64, p32 = cli, next(cli.parent.rglob('nester-ayikla32.exe'))
ornek = {}  # dosya -> beklenen satır
ornek[Pe(p64).koy('53565755488D3500000000488DBE0000000057').ad(0, 'UPX0').ad(1, 'UPX1').yaz('upx64.exe')] = r'Paketleyici: UPX 3\.91\+'
ornek[Pe(p32).koy('60BE000000008DBE0000000057').ad(0, 'UPX0').ad(1, 'UPX1').yaz('upx32.exe')] = r'Paketleyici: UPX'
v = Pe(p64); ornek[v.ad(v.n - 3, '.vmp0').yaz('vmp.exe')] = r'Koruyucu: VMProtect'
z = Pe(p32); z.d += b'PK\3\4' + bytes(60); ornek[z.yaz('zip.exe')] = r'(Arşiv|Kendini açan arşiv).*[Zz][Ii][Pp]'

# .NET: adlar, metinler, modül başlatıcısı
(ws / 'net.cs').write_text('''using System;
class ConfusedByAttribute : Attribute { public ConfusedByAttribute(string s) {} }
namespace Deneme { static class Ana { static string gizli = "x"; static int Kat(int a) { try { return a * 2; } catch { return 0; } }
  static void Main(string[] a) { Console.WriteLine(gizli + Kat(a.Length) + "ornek metin"); } } }
''', encoding='utf-8')
csc = pathlib.Path(r'C:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe'); net = ws / 'net.exe'
if csc.exists():
    subprocess.run([str(csc), '/nologo', '/out:' + str(net), str(ws / 'net.cs')], check=True, capture_output=True, creationflags=YAVAS)
    ornek[net] = r'Koruyucu: Confuser'
temiz = [p64, p32, r'C:\Windows\System32\kernel32.dll', r'C:\Windows\SysWOW64\user32.dll', r'C:\Windows\System32\hid.dll', r'C:\Windows\System32\notepad.exe']

# Kilitlemeye çalışan dosyalar: küçücük, ama okuyanı milyarlarca adıma ya da gigabaytlarca belleğe sürükler
def kur(ad, veri, dizin, rva=0x1000):
    """Tek bölümlü, 64 bitlik en küçük PE; veri bölümün içi, dizin {sıra: (rva, boy)}"""
    veri = veri + bytes(-len(veri) % 0x200); b = bytearray(0x400); b[0:2] = b'MZ'; struct.pack_into('<I', b, 60, 0x80); b[0x80:0x84] = b'PE\0\0'
    struct.pack_into('<HHIIIHH', b, 0x84, 0x8664, 1, 0, 0, 0, 240, 0x22); o = 0x98
    struct.pack_into('<HBBIIIII', b, o, 0x20B, 14, 0, len(veri), 0, 0, rva, rva); struct.pack_into('<QII', b, o + 24, 0x140000000, 0x1000, 0x200)
    struct.pack_into('<HHHHHH', b, o + 40, 6, 0, 0, 0, 6, 0); struct.pack_into('<II', b, o + 56, (rva + len(veri) + 0xFFF) & ~0xFFF, 0x400); struct.pack_into('<H', b, o + 68, 3); struct.pack_into('<I', b, o + 108, 16)
    for k, (r, n) in dizin.items(): struct.pack_into('<II', b, o + 112 + 8 * k, r, n)
    struct.pack_into('<8sIIII', b, o + 240, b'.text', len(veri), rva, len(veri), 0x400); struct.pack_into('<I', b, o + 240 + 36, 0xE0000060)
    f = ws / ad; f.write_bytes(bytes(b) + veri); f.read_bytes(); return f  # okuma: virüs taraması ölçülen süreye girmesin
R = 0x1000; tuzak = []
# Kaynak klasörü: bütün kayıtları kendini gösterir (65535^3 adım)
tuzak.append(kur('tuzak_kaynak.exe', struct.pack('<IIHHHH', 0, 0, 0, 0, 0, 0xFFFF) + struct.pack('<II', 5, 0x80000000) * 0xFFFF, {2: (R, 0x1000)}))
# İçe aktarma: 4000 kitaplık, hepsi 20000 adlık aynı listeyi, liste de 1000 harflik aynı adı gösterir (80 GB yazı)
liste, ad_ = 4001 * 20, 4001 * 20 + 20001 * 8
tuzak.append(kur('tuzak_alinan.exe', b''.join(struct.pack('<5I', R + liste, 0, 0, R + ad_ + 2, R + liste + 0x100000 * k) for k in range(4000)) + bytes(20) + struct.pack('<Q', R + ad_) * 20000 + bytes(8) + b'\0\0' + b'A' * 1000 + b'\0', {1: (R, 4001 * 20)}))
# Aynısı, gecikmeli içe aktarmayla
tuzak.append(kur('tuzak_gecikmeli.exe', b''.join(struct.pack('<8I', 1, R + 32 * 1025 + 20001 * 8 + 2, 0, R + 0x100000 * k, R + 32 * 1025, 0, 0, 0) for k in range(1024)) + bytes(32) + struct.pack('<Q', R + 32 * 1025 + 20001 * 8) * 20000 + bytes(8) + b'\0\0' + b'A' * 1000 + b'\0', {13: (R, 32 * 1025)}))
# Üst üste binen 18000 kaynak, her biri 40 MB'lık bölümün tamamı
n = 18000; veri_ = 16 + n * 8
tuzak.append(kur('tuzak_dev.exe', struct.pack('<IIHHHH', 0, 0, 0, 0, 0, n) + b''.join(struct.pack('<II', 10, veri_) for _ in range(n)) + struct.pack('<4I', R, 40 << 20, 0, 0) + bytes(40 << 20), {2: (R, 0x1000)}))
# Dışa aktarma: 65535 ad, hepsi aynı uzun ad
adlar, sira, uzun = 40, 40 + 65535 * 4, 40 + 65535 * 6
tuzak.append(kur('tuzak_verilen.dll', struct.pack('<IIHHIIIIIII', 0, 0, 0, 0, R + uzun, 1, 65535, 65535, R + adlar, R + adlar, R + sira) + struct.pack('<I', R + uzun) * 65535 + b''.join(struct.pack('<H', k) for k in range(65535)) + b'B' * 1000 + b'\0', {0: (R, 40)}))
# .NET: 400000 yöntem, hepsi aynı 60000 harflik adı ve aynı uzun imzayı gösterir
satir = 400000; metin = b'\0' + b'C' * 60000 + b'\0'; metin += bytes(-len(metin) % 4); blob = b'\0' + b'\x8F\xFE' + b'D' * 4094; blob += bytes(-len(blob) % 4)
tablo = struct.pack('<IBBBBQQ', 0, 2, 0, 0, 1, 1 << 2 | 1 << 6, 0) + struct.pack('<II', 1, satir) + struct.pack('<IHHHHI', 0, 1, 1, 0, 1, 1)[:14 + 2]
tablo += struct.pack('<IHHHHH', 0, 0, 0, 1, 1, 1) * satir; tablo += bytes(-len(tablo) % 4)
bas = b'BSJB' + struct.pack('<HHII', 1, 1, 0, 12) + b'v4.0.30319\0\0' + struct.pack('<HH', 0, 3); yer = len(bas) + 8 + 4 + 8 + 12 + 8 + 8
for n, d in ((b'#~\0\0', tablo), (b'#Strings\0\0\0\0', metin), (b'#Blob\0\0\0', blob)): bas += struct.pack('<II', yer, len(d)) + n; yer += len(d)
ust = bas + tablo + metin + blob
tuzak.append(kur('tuzak_net.exe', struct.pack('<IHHIIII', 72, 2, 5, R + 72, len(ust), 1, 0) + bytes(48) + ust, {14: (R, 72)}))

class Bellek(ctypes.Structure):
    _fields_ = [('cb', ctypes.c_uint32), ('hata', ctypes.c_uint32)] + [(n, ctypes.c_size_t) for n in ('enCok', 'simdi', 'a', 'b', 'c', 'd', 'e', 'f')]
def olc(f, komut='kurallar', sure=40):
    """çıkış kodu, saniye, en çok bellek (MB), çıktı"""
    t = time.time(); p = subprocess.Popen([str(cli), str(f), komut] + (['-'] if komut == 'betik' else []), stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, creationflags=YAVAS)
    try: o = p.communicate(b'ozet', timeout=sure)[0].decode('utf-8', 'replace')
    except subprocess.TimeoutExpired: p.kill(); p.communicate(); return -1, sure, 0, 'zaman doldu'
    m = Bellek(cb=ctypes.sizeof(Bellek)); ctypes.windll.kernel32.K32GetProcessMemoryInfo(ctypes.c_void_p(int(p._handle)), ctypes.byref(m), m.cb)
    return p.returncode, time.time() - t, m.enCok >> 20, o

# Bozulmuş kopyalar: başlık, .NET tabloları ve rastgele yerler
random.seed(11); bozuk = []
for kaynak in [net if csc.exists() else p32, ws / 'upx32.exe', ws / 'upx64.exe']:
    for k in range(60):
        p = Pe(kaynak); m = p.d.find(b'BSJB') if kaynak == net else -1
        for _ in range(random.choice([1, 4, 30])):
            alt, ust = random.choice([(0x3C, 0x400), (m, m + 0x500) if m > 0 else (0, len(p.d)), (0, len(p.d))])
            p.d[random.randrange(alt, min(ust, len(p.d)))] = random.choice([0, 0xFF, 0x7F, 0x80, random.randrange(256)])
        if k % 10 == 0: del p.d[random.randrange(0x100, len(p.d)):]
        bozuk.append(p.yaz(f'bozuk_{kaynak.stem}_{k}.exe'))

# Okuyucular tek tek: imza yazımı bilinen baytlarda; PE bilgileri programın kendi okuyucusuyla, .NET bilgileri .NET'in kendisiyle aynı olmalı
denet = cli.with_name('kural_check.exe'); burasi = pathlib.Path(__file__).resolve().parent
def kos(*a, sure=120):
    r = subprocess.run([str(x) for x in a], capture_output=True, timeout=sure, creationflags=YAVAS)
    return r.returncode, (r.stdout + r.stderr).decode('utf-8', 'replace').strip()
def net_ayni(f):
    cikti = ws / (f.stem + '_net.txt'); cikti.unlink(missing_ok=True)
    c, o = kos(denet, 'net', f); bizim = dict(s.split('\t', 1) for s in o.splitlines() if '\t' in s)
    c2, o2 = kos('powershell', '-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', burasi / 'net_yontemler.ps1', f, cikti)
    if not cikti.exists(): return 0, o2
    onlar = [s.split('\t', 1) for s in cikti.read_text('utf-8').splitlines()]
    return len(onlar), [(k, v, bizim.get(k)) for k, v in onlar if bizim.get(k) != v]
netler = [net] + [csc.with_name(n + '.dll') for n in ('System.Xml', 'System.Core', 'System.Windows.Forms')] if csc.exists() else []
sistem = [f for k in ('System32', 'SysWOW64') for u in ('*.dll', '*.exe') for f in sorted(pathlib.Path(r'C:\Windows', k).glob(u))[::25]]

t0 = time.time()
with cf.ThreadPoolExecutor(6) as h:
    d1 = h.submit(kos, denet, 'imza'); d2 = [h.submit(kos, denet, 'pe', *sistem[k::3]) for k in range(3)]; d3 = {f: h.submit(net_ayni, f) for f in netler}
    s1 = {f: h.submit(cal, f) for f in [*ornek, *temiz]}; s2 = {f: h.submit(cal, f, 'betik') for f in list(ornek) + [p64]}; s3 = {f: h.submit(cal, f) for f in bozuk}
    for f, beklenen in ornek.items():
        c, o = s1[f].result(); bak(f'{f.name}: {beklenen}', c == 0 and re.search(beklenen, o), o); bak(f.name + ' kural hatası', ' 0 hata' in o, o)
        c, o = s2[f].result(); bak(f.name + ' özet', c == 0 and re.search(beklenen, o), o)
    for f in temiz:
        c, o = s1[f].result(); bak(f'{f} temiz', c == 0 and ' 0 hata' in o and not re.search('Paketleyici|Koruyucu|Şifreleyici|Karıştırıcı', o), o)
        bak(f'{f} derleyici', re.search(r'Derleyici: .*Visual C/C\+\+', o), o)
    acilan = 0
    for f in bozuk:
        try: c, o = s3[f].result()
        except subprocess.TimeoutExpired: bak(f.name + ' takıldı', False); continue
        bak(f'{f.name} çöktü', c in (0, 1), hex(c & 0xFFFFFFFF)); acilan += 'kural,' in o
    for ad, g in [('imza', d1)] + [(f'pe {k + 1}/3', g) for k, g in enumerate(d2)]:
        c, o = g.result(); bak(ad, c == 0 and ' 0 hata' in o, o); print(f'  {ad}: {(o.splitlines() or ["boş"])[-1]}')
    for f, g in d3.items():
        n, fark = g.result(); bak(f.name + ' yöntemleri', n > (5000 if f != net else 3) and not fark, (n, len(fark) if isinstance(fark, list) else '', fark[:3] if isinstance(fark, list) else fark)); print(f'  {f.name}: {n} yöntem')
with cf.ThreadPoolExecutor(4) as h:  # yalnız kurallar, sonra bütün inceleme
    for (f, komut), g in {(f, k): h.submit(olc, f, k) for f in tuzak for k in ('kurallar', 'betik')}.items():
        c, sn, mb, o = g.result(); bak(f'{f.name} {komut} takılmamalı', c in (0, 1) and sn < 20 and mb < 1500, (hex(c & 0xFFFFFFFF), f'{sn:.1f} sn, {mb} MB', o))
        print(f'  {f.name} {komut}: {sn:.1f} sn, {mb} MB')
bak('bozuklardan açılan yeterli', acilan > 60, acilan)
for f in bozuk: f.unlink(missing_ok=True)
print(f'{sayi} denetim, {hata} hata; bozuk {len(bozuk)}, açılan {acilan}; {time.time() - t0:.1f} sn')
sys.exit(bool(hata))
