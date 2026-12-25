# Hata ayıklayıcı testi: hedef.c, kitap.c ve eklenti.c iki bitte derlenir, nester-cli ile GERÇEKTEN çalıştırılır.
# Durma, koşul, adımlama, canlı bellek ve yazmaç değiştirme, canlı yama, izleme, bağlanma, girdi, DLL yükleyici, eklenti, gizleme.
# Kullanım: python ayikla_test.py <nester-cli.exe> <çalışma klasörü> [64/ | 32/ | deneme adının parçası]
import concurrent.futures as cf, json, os, pathlib, re, shutil, subprocess, sys, time
sys.stdout.reconfigure(encoding='utf-8')
cli = str(pathlib.Path(sys.argv[1]).resolve()); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
sec = sys.argv[3] if len(sys.argv) > 3 else ''
burasi = pathlib.Path(__file__).resolve().parent

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / f'o{w}.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars{w}.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

def derle(w, ad, cikti, *ek):
    d = ws / str(w); d.mkdir(exist_ok=True); env = ortam(w); out = d / cikti; src = burasi / ad
    if out.exists() and out.stat().st_mtime > src.stat().st_mtime: return out
    cl = shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH'))
    r = subprocess.run([cl, '/nologo', '/utf-8', '/O2', '/Zi', '/MT', '/D_CRT_SECURE_NO_WARNINGS', str(src), '/Fe:' + str(out), '/Fo:' + str(d / (cikti + '.obj')), '/Fd:' + str(d / (cikti + '.vc.pdb')), *ek, '/link', '/DEBUG', '/OPT:REF', '/OPT:NOICF', '/INCREMENTAL:NO'], cwd=d, env=env, capture_output=True)
    if r.returncode: sys.exit(f'{ad} derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-800:])
    return out

def betik(exe, ad, satirlar, sure=60):
    """Komutları çalıştırır; [(komut, oldu mu, çıktı)] döndürür"""
    notlar = ws / 'notlar' / f'{pathlib.Path(exe).parent.name}_{ad}'; shutil.rmtree(notlar, ignore_errors=True); notlar.mkdir(parents=True)
    r = subprocess.run([cli, str(exe), 'betik', '-'], input='\n'.join(satirlar).encode('utf-8'), capture_output=True, timeout=sure, env=dict(os.environ, NESTER_KLASOR=str(notlar)))
    t = r.stdout.decode('utf-8', 'replace').replace('\r\n', '\n')
    p = re.split(r'^> (.*)$', t, flags=re.M)[1:]
    return [(p[i], not p[i + 1].lstrip('\n').startswith('HATA'), p[i + 1].strip('\n')) for i in range(0, len(p), 2)]

class Is:
    def __init__(self, w, ad, exe, satirlar, **k):
        self.w, self.ad, self.hatalar, self.r = w, ad, [], betik(exe, ad, satirlar, **k)
        for c, ok, t in self.r:
            if not ok: self.hatalar.append(f'"{c}" olmadı: {t[:200]}')
    def bak(self, komut, *bekle, yok=()):
        """komutla başlayan (ilk) komutun çıktısında beklenenler var mı"""
        for c, ok, t in sorted(self.r, key=lambda x: x[0] != komut):  # tam adı aynı olan önce
            if c.startswith(komut):
                for b in bekle:
                    if not re.search(b, t): self.hatalar.append(f'"{c}" içinde /{b}/ yok:\n' + '\n'.join('      ' + l for l in t.splitlines()[:14]))
                for b in yok:
                    if re.search(b, t): self.hatalar.append(f'"{c}" içinde /{b}/ olmamalı')
                return self
        self.hatalar.append(f'"{komut}" çalışmadı'); return self

def n5(w): return 'ecx==5' if w == 64 else '[esp+4]==5'

# ---- denemeler: her biri kendi programını başlatır, hepsi aynı anda çalışabilir
def kosullu(w, E):
    d = Is(w, 'kosullu', E['hedef'], [f'kes artir {n5(w)}', 'baslat', 'devam', 'bellek g_sayac 4',
        'yazmac ecx 64' if w == 64 else 'bellek-yaz esp+4 64 00 00 00', 'kes-sil artir', 'devam 5', 'calisma'])
    d.bak('devam', 'durma noktası.*artir').bak('bellek g_sayac', r'  0A 00 00 00')          # 0+1+2+3+4
    return d.bak('devam 5', 'çıkış kodu 3').bak('calisma', r'sayac 140', 'kapi kapali')      # 5 yerine 100
def metin(w, E):
    d = Is(w, 'metin', E['hedef'], ['kes main', 'baslat', 'devam', 'bellek-ara "eski deger"', 'bellek-yaz g_metin 79 65 6E 69 00', 'bellek g_metin 8', 'devam 5', 'calisma'])
    return d.bak('bellek-ara', 'g_metin').bak('bellek g_metin', '79 65 6E 69 00').bak('calisma', 'metin yeni', 'istisna yakalandi', yok=['yakalanmadı'])
def yama(w, E):
    d = Is(w, 'yama', E['hedef'], ['kes main', 'baslat', 'devam', 'yama denetle :don=1', 'yamalar', 'kod denetle', 'devam 5', 'calisma'])
    d.bak('yama denetle', '->').bak('yamalar', 'denetle').bak('kod denetle', 'return 1').bak('calisma', 'kapi acik')
    e = Is(w, 'yama2', E['hedef'], ['kes main', 'baslat', 'devam', 'yama denetle :don=1', 'yama-sil hepsi', 'devam 5', 'calisma'])
    e.bak('calisma', 'kapi kapali'); d.hatalar += e.hatalar
    return d
def izle(w, E):
    d = Is(w, 'izle', E['hedef'], ['kes main', 'baslat', 'devam', 'izle g_sayac 4', 'devam 8', 'bitir', 'olaylar 4000'])
    return d.bak('devam 8', 'çıkış kodu 3').bak('olaylar', r'yazdı, 8 kez: artir +\S.*g_sayac', r'okuyup yazdı, 3 kez: isci +lock x?add')
def adim(w, E):
    d = Is(w, 'adim', E['hedef'], ['baslat', 'git-kadar main', 'yigin', 'gec 4', 'git-kadar kuyruk', 'yigin', 'gir 2', 'durum', 'cik', 'durum', 'moduller', 'isler', 'harita', 'yazmac', 'bitir'])
    d.bak('git-kadar main', 'Durdu: .*main').bak('git-kadar kuyruk', 'Durdu: .*kuyruk').bak('moduller', r'(?i)hedef\.exe', r'(?i)kernel32').bak('harita', 'okunur, çalıştırılır')
    return d.bak('cik', r'Durdu: adım.*main').bak('isler', 'main', yok=['dondurulmuş']).bak('yazmac', 'main').bak('bitir', 'bitti|çalışmıyor')
def canli(w, E):   # program yürürken, hiç durdurmadan
    d = Is(w, 'canli', E['hedef'], ['baslat bekle', 'devam 2', 'bellek g_kilit 4', 'kes artir', 'kes-sil artir', 'bellek-yaz g_kilit 00 00 00 00', 'bekle 8', 'calisma'])
    d.bak('devam 2', 'çalışıyor').bak('bellek g_kilit', '01 00 00 00').bak('bekle', 'çıkış kodu 3').bak('calisma', 'kilit acildi 0')
    e = Is(w, 'canli2', E['hedef'], ['baslat bekle', 'devam 2', 'dur', 'isler', 'moduller', 'devam 1', 'bellek-yaz g_kilit 00 00 00 00', 'bekle 8'])
    e.bak('dur', 'Durdu').bak('devam 1', 'çalışıyor').bak('bekle', 'çıkış kodu 3'); d.hatalar += e.hatalar
    return d
def girdi(w, E):
    d = Is(w, 'girdi', E['hedef'], ['baslat sor', 'devam 2', 'girdi acil susam', 'bekle 8', 'calisma'])
    return d.bak('devam 2', 'çalışıyor').bak('bekle', 'çıkış kodu 3').bak('calisma', r'parola\? dogru')
def tara(w, E):     # program yürürken bellekteki sayının yerini bulma, değiştirme, kimin dokunduğu
    d = Is(w, 'tara', E['hedef'], ['baslat tara', 'devam 1', 'tara 7654', 'girdi vur', 'bekle 1', 'tara-yine 7554', 'girdi vur', 'bekle 1', 'tara-yine azaldi', 'tara-liste', 'dur', 'izle g_can 4 oku', 'devam 1',
        'sayi-yaz g_can 5000', 'girdi vur', 'bekle 1', 'tara f ?', 'girdi vur', 'bekle 1', 'tara-yine artti', 'tara-yine 1243,5', 'tara 1 300', 'girdi bitir', 'bekle 8', 'calisma', 'olaylar 4000'])
    d.bak('tara-yine 7554', '^\\d yer', 'g_can  7554').bak('tara-yine azaldi', 'g_can  7454').bak('tara-liste', 'g_can  7454').bak('tara f ?', r'^\d{4,} yer').bak('tara-yine 1243,5', '1243.5')
    r = next((x for x in d.r if x[0] == 'tara 1 300'), None)
    if not r or r[1] or 'sığmıyor' not in r[2]: d.hatalar.append(f'tara 1 300: {r}')
    d.hatalar = [h for h in d.hatalar if '"tara 1 300" olmadı' not in h]
    return d.bak('bekle 8', 'çıkış kodu 3').bak('calisma', 'can 4900 ', 'can 4800 sure 1243.50').bak('olaylar', 'adresini okuyup yazdı|adresine yazdı', 'adresini okudu')
def gunluk(w, E):
    d = Is(w, 'gunluk', E['hedef'], ['kes-yaz artir ' + ('"eklenen {ecx}"' if w == 64 else '"eklenen {[esp+4]}"'), 'baslat', 'devam 8', 'gunluk 400'])
    return d.bak('devam 8', 'çıkış kodu 3').bak('gunluk', *[f'eklenen {i}' for i in (0, 4, 9)])
def komut(w, E):
    d = Is(w, 'komut', E['hedef'], ['baslat', 'x64dbg 2+3', 'x64dbg bp kernel32.Sleep', 'kesler', 'devam', 'x64dbg bc kernel32.Sleep', 'devam 5'])
    return d.bak('x64dbg 2+3', '5').bak('kesler', '(?i)sleep').bak('devam', 'Sleep').bak('devam 5', 'çıkış kodu 3')
def otomatik(w, E):
    d = Is(w, 'otomatik', E['hedef'], ['calistir 15', 'degerler artir', 'degerler kuyruk', 'degerler sec', 'kod main', 'motor ghidra', 'kod main'], sure=90)
    d.bak('calistir', 'Çıkış kodu: 3', 'sayac 45', 'sec 42 13', 'kuyruk 7', 'isci 345', 'istisna yakalandi', 'hata ayiklayiciya not', yok=['yakalanmadı'])
    return d.bak('degerler artir', r'artir\(0\)', r'artir\(9\)').bak('degerler kuyruk', r'kuyruk\(1\) = 7').bak('degerler sec', r'\(0, 6, 7\) = 42', r'\(1, 6, 7\) = 13').bak('kod main', '//>')
def baglan(w, E):
    p = subprocess.Popen([str(E['hedef']), 'bekle'], stdout=subprocess.PIPE, creationflags=0x08000000)
    try:
        time.sleep(0.6)
        d = Is(w, 'baglan', E['hedef'], [f'baglan {p.pid}', 'durum', 'moduller', 'bellek g_kilit 4', 'dur', 'yigin', 'devam 1', 'bellek-yaz g_kilit 00 00 00 00', 'bekle 8'])
        d.bak('baglan', 'çalışıyor').bak('dur', 'Durdu').bak('bellek g_kilit', '01 00 00 00').bak('bekle', 'çıkış kodu 3')
        out = p.communicate(timeout=10)[0].decode('utf-8', 'replace')
        if 'kilit acildi 0' not in out: d.hatalar.append('bağlanılan program kilidi görmedi: ' + out[-200:])
        q = subprocess.Popen([str(E['hedef']), 'bekle'], stdout=subprocess.PIPE, creationflags=0x08000000); time.sleep(0.6)
        e = Is(w, 'birak', E['hedef'], [f'baglan {q.pid}', 'birak'])
        if q.poll() is not None: e.hatalar.append('bırakılan program kapandı')
        q.kill(); d.hatalar += e.hatalar
        return d
    finally:
        p.kill()
def yaris(w, E):   # durmadan koşan dört iş parçacığı: bağlan, duraklat, sürdür, bırak. Bir an bile bozulursa program yanlış sayar ya da çöker
    kez = int(os.environ.get('YARIS', 8)); p = subprocess.Popen([str(E['hedef']), 'yaris'], stdout=subprocess.PIPE, creationflags=0x08000000)
    try:
        time.sleep(0.6)
        d = Is(w, 'yaris', E['hedef'], [f'baglan {p.pid}', 'dur', 'devam 0', 'dur', 'birak'] * kez + [f'baglan {p.pid}', 'bellek-yaz g_kilit 00 00 00 00', 'bekle 10'], sure=60 + 4 * kez)
        for c, ok, t in d.r:
            if 'istisna' in t or (c == 'dur' and 'Durdu' not in t): d.hatalar.append(f'"{c}": {t[:300]}'); break
        d.bak('bekle', 'çıkış kodu 3')
        out = p.communicate(timeout=10)[0].decode('utf-8', 'replace')
        if 'yaris bitti, hata 0' not in out: d.hatalar.append('program yanlış saydı: ' + out[-200:])
        return d
    finally: p.kill()
def askida(w, E):  # ana iş parçacığı zamanının yarısında askıda: duraklatma isteği o ana denk gelse de sonuç verir
    p = subprocess.Popen([str(E['hedef']), 'askida'], stdout=subprocess.PIPE, creationflags=0x08000000)
    try:
        time.sleep(0.6)
        d = Is(w, 'askida', E['hedef'], [f'baglan {p.pid}'] + ['dur', 'devam 0'] * 15 + ['bellek-yaz g_kilit 00 00 00 00', 'bekle 10'])
        if n := sum(c == 'dur' and 'Durdu' not in t for c, ok, t in d.r): d.hatalar.append(f'15 istekten {n} tanesi durdurmadı')
        d.bak('bekle', 'çıkış kodu 3')
        if 'askida bitti' not in (out := p.communicate(timeout=10)[0].decode('utf-8', 'replace')): d.hatalar.append('program bitemedi: ' + out[-200:])
        return d
    finally: p.kill()
def kayit(w, E):
    d = Is(w, 'kayit', E['hedef'], ['kes main', 'baslat', 'devam', 'kes-sil main', 'kayit-al 30 gir', 'kayit 0 30', 'kayit-al 100000 gir ' + ('rcx==9' if w == 64 else '[esp+4]==9'), 'kayit-ara 24', 'devam 5'])
    d.bak('kayit-al 30', 'artir', 'main').bak('kayit 0', 'main', 'artir').bak('kayit-ara 24', r'artir.*add').bak('devam 5', 'çıkış kodu 3')     # 0+1+...+8 = 24
    e = Is(w, 'kayit2', E['hedef'], ['kes main', 'baslat bekle', 'devam', 'kes-sil main', 'kayit-al 1000000 3sn', 'bellek-yaz g_kilit 00 00 00 00', 'devam 8', 'calisma'], sure=90)  # Sleep'te bekleyen kayıt duraklatılır
    e.bak('kayit-al', 'komut', 'Durdu').bak('devam 8', 'çıkış kodu 3').bak('calisma', 'kilit acildi 0'); d.hatalar += e.hatalar
    e = Is(w, 'kayit3', E['hedef'], ['kes main', 'baslat sonsuz', 'devam', 'kes-sil main', 'kayit-al 1000000 2sn', 'isler', 'devam 1', 'dur', 'bitir'])  # hiç bitmeyecek beklemede de durur
    e.bak('kayit-al', 'komut', 'Durdu').bak('devam 1', 'çalışıyor').bak('dur', 'Durdu'); d.hatalar += e.hatalar
    return d
def iz(w, E):  # kaydın kopmaması gereken yerler: istisnalar, geri çağrılar, longjmp, pencere iletisi, aynı kodu koşan iş parçacıkları
    d = Is(w, 'iz', E['iz'], ['kes main', 'baslat', 'devam', 'kes-sil main', 'kayit-al 1000000 6sn', 'kayit 0 900', 'calisma'], sure=90)  # çağrıların üstünden
    d.bak('kayit-al', r'  main\n', 'son komut: .*main', 'çıkış kodu 3').bak('kayit 0', r'call +son').bak('calisma', 'son 74 adim 188')
    e = Is(w, 'iz2', E['iz'], ['kes main', 'baslat', 'devam', 'kes-sil main', 'kayit-al 1000000 6sn gir cip==son', 'devam 5', 'calisma'], sure=90)
    e.bak('kayit-al', *(rf'  {a}\n' for a in ('suzgec', 'yakala', 'vektor', 'karsilastir', 'pencere', 'fib')), 'Durdu').bak('devam 5', 'çıkış kodu 3').bak('calisma', 'son 74 adim 188'); d.hatalar += e.hatalar
    return d
def geri(w, E):  # Windows'un geri çağırdığı fonksiyonlar da kaydedilir (iç içe: ilk -> EnumSystemCodePages -> sayfa)
    d = Is(w, 'geri', E['hedef'], ['kes main', 'baslat geri', 'devam', 'kes-sil main', 'kayit-al 100000 gir 4:[g_geri]==6C', 'kayit-ara 6C', 'devam 5', 'calisma'])
    for c, ok, t in d.r:
        if c.startswith('kayit-al'):
            n = {a: int(k) for k, a in re.findall(r'^ +(\d+)  (\S+)', t, re.M)}
            if not (n.get('ilk') and n.get('sayfa', 0) >= 6 * 5 and n.get('iki', 0) >= 6 * 2): d.hatalar.append(f'geri çağrılar kayıtta yok: {t[:400]}')
    return d.bak('devam 5', 'çıkış kodu 3').bak('calisma', 'geri 108')
def pencere(w, E):  # x64dbg'nin öteki pencereleri: arama, modül adları, tutamaçlar, SEH zinciri, olayda durma, betik
    b = ws / f'betik{w}.txt'; b.write_text('mov $x, 5\ndongu:\ninc $x\ncmp $x, 8\njne dongu\nlog "x = {$x}"\nret\n', encoding='utf-8')
    d = Is(w, 'pencere', E['hedef'], ['kes main', 'baslat', 'devam', 'x64dbg refstr main', 'sonuclar', 'sonuclar 1 kilit', 'semboller hedef artir', 'semboller kernel32 CreateFileW', 'tutamaclar', 'seh', f'betik-calistir {b}',
        'olayda-dur ThreadEntry', 'devam', 'olayda-dur ThreadEntry kapat', 'olayda-dur Exceptions', 'devam', 'bitir'])
    d.bak('x64dbg refstr', r'satır buldu: sonuclar 1').bak('sonuclar 1', 'kilit acildi').bak('semboller hedef', 'artir').bak('semboller kernel32', 'CreateFileW').bak('betik-calistir', 'x = 8')
    if w == 32: d.bak('seh', r'[0-9A-F]+  \S+')
    durus = [t for c, ok, t in d.r if c == 'devam']
    if len(durus) != 3 or 'Durdu' not in durus[1] or 'C0000005' not in durus[2]: d.hatalar.append('olayda durmadı:\n' + '\n--\n'.join(x[:300] for x in durus))
    return d
def kitap(w, E):
    d = Is(w, 'kitap', E['kitap'], ['calistir 10 Topla 5 7', 'degerler Topla', 'calisma-sil', 'calistir 10 ' + ('Uzunluk' if w == 64 else '_Uzunluk@8') + ' metin:merhaba 3', 'calisma'])
    d.bak('calistir 10 Topla', r'kitap yuklendi\n  nester: yuklendi\n  nester: sonuc 112 \(0x70\)').bak('degerler Topla', r'\(5, 7\) = 112')
    return d.bak('calistir 10 ' + ('U' if w == 64 else '_U'), r'sonuc 21 \(0x15\)')
def eklenti(w, E):
    d = Is(w, 'eklenti', E['hedef'], ['baslat', f'eklenti {E["eklenti"]}', 'x64dbg nester_deneme merhaba', 'menuler', 'gunluk 100', 'bitir'])
    d.bak('x64dbg nester_deneme', 'calisti: merhaba').bak('menuler', 'Selam ver')
    m = next((re.search(r'(\d+)  .*Selam ver', t) for c, ok, t in d.r if c == 'menuler'), None)
    if m:
        e = Is(w, 'eklenti2', E['hedef'], ['baslat', f'eklenti {E["eklenti"]}', f'menu {m[1]}', 'bekle 1', 'gunluk 100', 'bitir'])
        e.bak('gunluk', 'menusu tiklandi'); d.hatalar += e.hatalar
    return d
def paket(w, E):    # Neşter'le gelen eklentiler: yüklenir, komutları ve işlevleri çalışır
    k = pathlib.Path(cli).parent / 'x64dbg' / ('x64' if w == 64 else 'x32') / 'eklentiler'; sp = 'rsp' if w == 64 else 'esp'
    d = Is(w, 'paket', E['sinif'], ['kes konus', 'baslat', *(f'eklenti {k / (ad + ".dp" + str(w))}' for ad in ('StackContains', 'TimeStampFormat', 'regstep', 'LabelPEB', 'PEHeaderDumpUtilities', 'rtti')),
        'devam', f'x64dbg log "var {{stack.contains({sp}, [{sp}])}} yok {{stack.contains({sp}, 12345678)}}"', 'x64dbg log "[{timestamp@0}] saat"', 'x64dbg log "taban {PEB.ImageBaseAddress}"',
        'x64dbg pedumpSections ' + ('rip' if w == 64 else 'eip'), 'x64dbg pedumpFileHeader', 'x64dbg rtti ' + ('rcx' if w == 64 else '[esp+4]'), 'gir', 'gunluk 12', 'menuler', 'devam', 'x64dbg rtti ' + ('rcx' if w == 64 else '[esp+4]'), 'bitir'])
    d.bak('x64dbg log "var', r'var 1 yok 0').bak('x64dbg log "[', r'\[20\d\d-\d\d-\d\dT.*\] saat').bak('x64dbg log "taban', r'taban [1-9A-F][0-9A-F]+').bak('x64dbg pedumpSections', r'BÖLÜMLER', r'\.text')
    d.bak('x64dbg pedumpFileHeader', 'AMD64' if w == 64 else 'I386').bak('gunluk 12', 'rax=' if w == 64 else 'eax=').bak('menuler', 'Bölümleri günlüğe yaz', 'Her adımda yazmaçları yaz')
    son = [t for c, ok, t in d.r if c.startswith('x64dbg rtti')]
    if len(son) != 2 or 'struct Kedi  :  struct Hayvan (+0)' not in son[0] or not re.search(r'struct Fok  :  struct Hayvan \(\+0\), struct Yuzen \(\+' + ('10' if w == 64 else '8') + r'\)', son[1]): d.hatalar.append('sınıf adı:\n' + '\n--\n'.join(son))
    return d
def gizle(w, E):   # ScyllaHide ve TitanHide: eklentisiz denetimler hata ayıklayıcıyı görür, ScyllaHide ile hiçbiri görmez;
                   # ScyllaHide'ın kancaları ve kanca DLL'i kapanıştaki bellek denetiminde programın işi sayılmaz
    d = Is(w, 'gizle', E['gizle'], ['calistir 20'])
    d.bak('calistir', r'denetim IsDebuggerPresent +GORDU', r'denetim PEB.BeingDebugged +GORDU', r'denetim ProcessDebugPort +GORDU')
    e = Is(w, 'gizle2', E['gizle'], ['baslat', 'eklenti ScyllaHide', 'eklenti TitanHide', 'devam 20', 'calisma', 'gunluk 200'])
    e.bak('calisma', r'gizleme sonucu 0\b', r'şüpheli kod bulunmadı', yok=['GORDU']).bak('gunluk', r'ScyllaHide v\S+ yüklendi, profil: VMProtect', r'Kancalar kuruldu', r'\[TitanHide\] (Süreç gizlendi|TitanHide sürücüsü açılamadı)')
    d.hatalar += e.hatalar
    return d
def hatali(w, E):   # olmayacak istekler: takılmadan, anlaşılır bir hatayla dönmeli
    r = betik(E['hedef'], 'hatali', ['devam', 'gir', 'bellek main', 'baslat', 'bellek 10', 'bellek-yaz 10 90', 'yazmac xyz 5', 'kes yokboyle', 'eklenti C:\\yok\\olmayan.dp64', 'x64dbg hidedebugger', 'baslat', 'bitir', 'devam', 'baglan 4', 'baglan 999999'])
    d = Is.__new__(Is); d.w, d.ad, d.r, d.hatalar = w, 'hatali', r, []
    for c, ok, t in r:
        if ok != (c in ('baslat', 'bitir') and not (c == 'baslat' and 'zaten' in t)) and c not in ('bellek main', 'bitir'): d.hatalar.append(f'"{c}" beklenmedik: {ok} {t[:150]}')
        if not ok and len(t) < 8: d.hatalar.append(f'"{c}" açıklamasız: {t}')
    if len(r) != 15: d.hatalar.append(f'betik yarım kaldı: {len(r)} komut')
    return d

# Yardımcı bir isteğin ortasında çökerse komut yalnız boş yanıt döndürebilir: Windows'un çökme dökümlerine de bakılır
def dokumler():
    d = pathlib.Path(os.environ.get('LOCALAPPDATA', '')) / 'CrashDumps'
    return {p.name for p in d.glob('nester-*.dmp')} | {p.name for p in d.glob('Nester*.dmp')} if d.exists() else set()

t0 = time.time(); eski = dokumler()
with cf.ThreadPoolExecutor(6) as h:
    def hazirla(w): return w, {'hedef': derle(w, 'hedef.c', 'hedef.exe'), 'kitap': derle(w, 'kitap.c', 'kitap.dll', '/LD'), 'eklenti': derle(w, 'eklenti.c', f'deneme.dp{w}', '/LD'), 'sinif': derle(w, 'sinif.cpp', 'sinif.exe', '/EHsc'), 'iz': derle(w, 'iz.cpp', 'iz.exe', '/EHsc', '/Ob1', 'user32.lib'), 'gizle': derle(w, 'gizle.c', 'gizle.exe')}
    ortam(64), ortam(32)
    E = dict(h.map(hazirla, (64, 32)))
    isler = [(w, f) for w in (64, 32) for f in (kosullu, metin, yama, izle, tara, adim, canli, girdi, gunluk, komut, otomatik, baglan, yaris, askida, kayit, iz, geri, pencere, kitap, eklenti, paket, gizle, hatali) if sec in f'{w}/{f.__name__}']
    def kos(x):
        w, f = x
        try: return w, f.__name__, f(w, E[w]).hatalar
        except Exception as e: return w, f.__name__, [f'{type(e).__name__}: {str(e)[:300]}']
    kotu = 0
    for w, ad, hata in h.map(kos, isler):
        print(f'{w} {ad:9} ' + ('iyi' if not hata else 'HATA'))
        for x in hata: print('    ' + x)
        kotu += bool(hata)
if yeni := dokumler() - eski: kotu += 1; print('HATA çökme dökümü: ' + ', '.join(sorted(yeni)))
print(f'{len(isler)} deneme, {kotu} hatalı, {time.time() - t0:.0f} sn')
sys.exit(kotu != 0)
