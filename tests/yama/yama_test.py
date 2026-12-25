# Yama testi: hedef.c derlenir, nester-cli ile yamalanır, yamalı kopya ÇALIŞTIRILIP davranışına bakılır.
# Kullanım: python yama_test.py <nester-cli.exe> <çalışma klasörü>
import concurrent.futures as cf, json, os, pathlib, re, shutil, struct, subprocess, sys
sys.stdout.reconfigure(encoding='utf-8')
cli = str(pathlib.Path(sys.argv[1]).resolve()); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
burasi = pathlib.Path(__file__).resolve().parent

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / f'o{w}.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars{w}.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

def kos(cmd, **k): return subprocess.run(cmd, capture_output=True, timeout=60, **k)

for w in (64, 32): ortam(w)  # denemeler aynı anda kurmaya kalkmasın
havuz = cf.ThreadPoolExecutor(max(4, (os.cpu_count() or 4)))  # denemelerin hepsi aynı anda
def cesit(w, opt):
    d = ws / f'{w}_{opt}'; d.mkdir(exist_ok=True); env = ortam(w)
    exe = d / 'hedef.exe'
    r = kos([shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH')), '/nologo', '/utf-8', '/' + opt, '/MT', str(burasi / 'hedef.c'), '/Fe:' + str(exe), '/link', '/DYNAMICBASE', '/INCREMENTAL:NO', '/RELEASE'], cwd=d, env=env)
    if r.returncode: return f'{w}_{opt}', ['derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-500:]], 0
    hata = []; isler = []
    asil = kos([str(exe)]).stdout.decode().split()
    if asil != ['KILITLI', '11', '-1', '7']: hata.append(f'özgün çıktı beklenmedik: {asil}')
    def kod(ad):
        t = kos([cli, str(exe), 'fonk', ad]).stdout.decode('utf-8', 'replace')
        return [(m[1], m[2].strip()) for m in re.finditer(r'^  ([0-9A-F]{6,16})  (\S.*)$', t, re.M)]
    kSinama, kDeger = havuz.submit(kod, 'sinama'), havuz.submit(kod, 'deger')
    def dene(*a): isler.append(havuz.submit(tek, *a))
    def tek(ad, yamalar, bekle):
        out = d / f'{ad}.exe'
        r = kos([cli, str(exe), 'yama', str(out)] + yamalar)
        t = r.stdout.decode('utf-8', 'replace')
        if r.returncode: return hata.append(f'{ad}: yama yapılamadı: ' + t.strip().splitlines()[-1])
        # Sağlama toplamı Windows'un hesapladığıyla aynı olmalı
        import ctypes
        a, b = ctypes.c_uint32(), ctypes.c_uint32()
        ctypes.WinDLL('imagehlp').MapFileAndCheckSumW(str(out), ctypes.byref(a), ctypes.byref(b))
        if a.value != b.value: hata.append(f'{ad}: sağlama toplamı yanlış {a.value:x} {b.value:x}')
        for _ in range(3):  # ASLR: her kopya başka tabana yüklenebilir
            q = kos([str(out)])
            c = q.stdout.decode('utf-8', 'replace').split()
            if q.returncode or not bekle(c): return hata.append(f'{ad}: çıktı {c}, çıkış {q.returncode:x}\n{t}')
    iyi = lambda *v: (lambda c: c == list(v))
    u = asil[1]
    dene('lisans_1', ['lisans', ':don=1'], iyi('ACIK', u, '-1', '7'))
    dene('lisans_0', ['lisans', ':don=0'], iyi('KILITLI', u, '-1', '7'))
    dene('ucgen_1', ['ucgen', ':don=1'], iyi('KILITLI', '1', '1', '7'))
    dene('ucgen_asm', ['ucgen', 'mov eax, 0x12345678; ret' + (' 0xC' if w == 32 else '')], iyi('KILITLI', '305419896', '305419896', '7'))
    dene('deger_asm', ['deger', 'mov eax, -5; ret'], iyi('KILITLI', u, '-1', '-5'))
    s = kSinama.result()
    k = next((i for i, (a, t) in enumerate(s) if 'call' in t and 'lisans' in t), -1)
    j = next((a for a, t in s[k:] if re.match(r'j(?!mp)\w+', t)), None) if k >= 0 else None
    if not j: hata.append('koşullu atlama bulunamadı: ' + str(s[:14]))
    else:
        dene('ters', [j, ':ters'], iyi('ACIK', u, '-1', '7'))
        c = {}
        for y in ('atla', 'atlama'): dene(y, [j, ':' + y], lambda q, y=y: c.setdefault(y, q[0]) == q[0] and q[1:] == [u, '-1', '7'])
    # Mutlak adres taşıyan komutlar: 32 bitte adres kaydı (relocation) olanlar
    t = next((a for a, x in kDeger.result() if 'tablo' in x or re.search(r'\[\w+\*4\+', x)), None)
    if t: dene('sabit', [t, 'mov eax, 0x12345678'], iyi('KILITLI', u, '-1', '305419896'))
    # Veri: tablo[2] = 100; metin
    veri = exe.read_bytes().find(b'KILITLI\0')
    if veri > 0:
        nt = struct.unpack_from('<I', exe.read_bytes(), 0x3C)[0]; b = exe.read_bytes(); n = struct.unpack_from('<H', b, nt + 6)[0]; o = nt + 24 + struct.unpack_from('<H', b, nt + 20)[0]
        taban = struct.unpack_from('<Q', b, nt + 48)[0] if w == 64 else struct.unpack_from('<I', b, nt + 52)[0]
        for i in range(n):
            vs, rva, rs, ro = struct.unpack_from('<IIII', b, o + 40 * i + 8)
            if ro <= veri < ro + rs: dene('metin', [f'{taban + rva + veri - ro:X}', "db 'SERBEST'"], iyi('SERBEST', u, '-1', '7'))
    # Dosyadaki yer yükleyicinin koyduğu yerle aynı olmalı: Windows bölümün konumunu 512'ye yuvarlar
    b = bytearray(exe.read_bytes()); nt = struct.unpack_from('<I', b, 0x3C)[0]; o = nt + 24 + struct.unpack_from('<H', b, nt + 20)[0]
    struct.pack_into('<I', b, o + 20, struct.unpack_from('<I', b, o + 20)[0] + 0x10); kaymis = d / 'kaymis.exe'; kaymis.write_bytes(b)
    if kos([str(kaymis)]).stdout.decode().split() == asil:
        r = kos([cli, str(kaymis), 'yama', str(d / 'kaymis_yamali.exe'), 'lisans', ':don=1']); cikan = kos([str(d / 'kaymis_yamali.exe')]).stdout.decode('utf-8', 'replace').split() if not r.returncode else r.stdout.decode('utf-8', 'replace')
        if cikan != ['ACIK', u, '-1', '7']: hata.append(f'kaymış bölüm: {cikan}')
    # Başlığı dosyadan büyük gösteren bozuk dosya: dosyada olmayan yer yamalanmaz
    b = bytearray(exe.read_bytes()); struct.pack_into('<II', b, nt + 80, 0x2000000, 0x2000000); sahte = d / 'sahte_baslik.exe'; sahte.write_bytes(b)
    taban = struct.unpack_from('<Q', b, nt + 48)[0] if w == 64 else struct.unpack_from('<I', b, nt + 52)[0]
    r = kos([cli, str(sahte), 'yama', str(d / 'sahte_yamali.exe'), f'{taban + 0x1F00000:X}', 'db 1, 2, 3']); t = r.stdout.decode('utf-8', 'replace')
    if r.returncode not in (1, 2) or 'dosyada karşılığı yok' not in t: hata.append(f'sahte başlık: çıkış {r.returncode & 0xFFFFFFFF:X}, {t[-300:]}')
    for i in isler: i.result()
    if j and sorted(c.values()) != ['ACIK', 'KILITLI']: hata.append(f'atla / atlama: {c}')
    return f'{w}_{opt}', hata, len(isler)

top = kotu = 0
with cf.ThreadPoolExecutor(4) as p:
    for ad, hata, n in p.map(lambda x: cesit(*x), [(64, 'O2'), (64, 'Od'), (32, 'O2'), (32, 'Od')]):
        top += n; kotu += len(hata)
        print(ad, n, 'deneme,', len(hata), 'hata')
        for h in hata: print('   ', h)
print('toplam', top, 'deneme,', kotu, 'hata'); sys.exit(1 if kotu else 0)
