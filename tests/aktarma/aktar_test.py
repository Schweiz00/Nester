# Kaynak başvurusu, komut kalıbı araması, yer imi, etiket, değişken izi, eski sürümden ad aktarma ve bilinen
# fonksiyonlar. Notlar geçici klasöre yazılır; Belgeler klasörüne dokunulmaz.
# Kullanım: python aktar_test.py [nester-cli.exe]     (Visual Studio gerekir)
import concurrent.futures, os, re, shutil, subprocess, sys, tempfile
here = os.path.dirname(os.path.abspath(__file__))
root = os.path.dirname(os.path.dirname(here))
cli = sys.argv[1] if len(sys.argv) > 1 else os.path.join(root, 'build', 'bin', 'nester-cli.exe')
src = os.path.join(root, 'tests', 'ornek')
vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()

def environment(bits):
    bat = os.path.join(vs, 'VC', 'Auxiliary', 'Build', f'vcvars{bits}.bat')
    out = subprocess.run(f'"{bat}" >nul && set', shell=True, capture_output=True).stdout.decode('oem', 'replace')
    return dict(l.split('=', 1) for l in out.splitlines() if '=' in l and l[0] != '=')

class Case:
    def __init__(self, bits, tmp):
        self.bits, self.dir, self.good, self.bad = bits, os.path.join(tmp, bits), 0, []
        os.makedirs(self.dir)
    def check(self, ok, what, got=''):
        if ok: self.good += 1
        else: self.bad.append(f'{self.bits}: {what}\n      {str(got)[:600]}')
    def run(self, file, commands):
        r = subprocess.run([cli, os.path.join(self.dir, file), 'betik', '-'], input='\n'.join(commands).encode(), capture_output=True, env={**os.environ, 'NESTER_KLASOR': os.path.join(self.dir, 'notlar')}, timeout=120)
        out = r.stdout.decode('utf-8', 'replace')
        parts = re.split(r'^> .*\n', out, flags=re.M)[1:]
        return [p.strip('\n') for p in parts]
    def build(self):
        env = environment(self.bits)
        path = next(v for k, v in env.items() if k.upper() == 'PATH')
        rc, cl = shutil.which('rc', path=path), shutil.which('cl', path=path)
        res = os.path.join(self.dir, 'kaynak.res')
        subprocess.run([rc, '/nologo', '/c65001', '/fo', res, 'kaynak.rc'], cwd=src, env=env, check=True, capture_output=True)
        for v in ('1', '2'):
            subprocess.run([cl, '/nologo', '/utf-8', '/O2', f'/DSURUM={v}', os.path.join(src, 'kaynak.c'), res, f'/Fe:s{v}.exe', f'/Fo:s{v}.obj', f'/Fm:s{v}.map', 'user32.lib'], cwd=self.dir, env=env, check=True, capture_output=True)
        self.map = [self.symbols(f's{v}.map') for v in (1, 2)]
    def symbols(self, name):
        r = {}
        for l in open(os.path.join(self.dir, name), encoding='utf-8', errors='replace'):
            m = re.match(r'\s*[0-9a-f]{4}:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{8,16})\s', l)
            if m: r[re.sub(r'@\d+$', '', m[1]).lstrip('_')] = int(m[2], 16)
        return r

    def go(self):
        self.build()
        a, b = self.map
        x = lambda m, n: f'0x{m[n]:X}'
        # Kaynaklar
        out = self.run('s1.exe', ['kaynaklar', f'kod {x(a, "metinGetir")}', f'kod {x(a, "ayarAc")}', 'ara xor *, *; imul *', 'ara imul *, *, 0x1000193', f'ara {"mov"} qq*; ret'])
        for want in ('DIALOG/300  "Ayarlar"', 'GROUP_ICON/7', 'RCDATA/GIZLI', 'STRING/1201  "Hoş geldin"'):
            self.check(want in out[0], f'kaynak kullanımı: {want}', out[0])
        self.check('32512' not in out[0], 'Windows imleci dosyanın kaynağı sayılmamalı', out[0])
        self.check('"Ayarlar"' in out[2], 'pencere başlığı kodun yanında', out[2])
        self.check(out[5] == '', 'olmayan komut dizisi', out[5])
        self.check(any(f'{a["ozet"] + d:X} ' in out[3] + out[4] for d in range(64)), 'komut dizisi araması', out[3] + out[4])
        # Kalıbı koddan alıp geri ara: çıktığı yeri bulmalı
        out = self.run('s1.exe', [f'kalip {x(a, "ozet")} 0x{a["ozet"] + 24:X}'])
        found = self.run('s1.exe', ['ara ' + out[0]])
        self.check(f'{a["ozet"]:X} ' in found[0], 'kalip çıktısıyla arama', out[0] + '\n' + found[0])
        # Eski sürüm: ad, yorum, imza, değişken, tip, veri, yer imi, etiket
        cmds = [f'ad {x(a, "ozet")} metniOzetle', f'ad {x(a, "ayarAc")} ayarlariGoster', f'ad {x(a, "metinGetir")} metniYukle', f'ad {x(a, "sayac")} cagriSayisi', f'ad {x(a, "tampon")} metinTamponu',
                f'yorum {x(a, "ozet")} FNV özeti', 'tip struct Ayar { int boy; int en; };', f'genel {x(a, "sayac")} unsigned int', f'imza {x(a, "ozet")} unsigned int metniOzetle(const char* metin)',
                f'isaret {x(a, "ozet")} buraya bak', f'etiket {x(a, "ozet")} özet önemli', 'isaretler', 'etiketler', f'degiskenler {x(a, "ozet")}']
        out = self.run('s1.exe', cmds)
        self.check('buraya bak' in out[11] and 'özet önemli' in out[12], 'yer imi ve etiket', out[11:13])
        local = next((l.split()[0] for l in out[13].splitlines() if 'parametre' not in l), None)
        self.check(local is not None, 'yerel değişken yok', out[13])
        out = self.run('s1.exe', cmds + [f'yerel {x(a, "ozet")} {local} hash', 'kaydet'])
        out = self.run('s1.exe', ['isaretler', 'etiketler', f'kod {x(a, "ozet")}', f'iz {x(a, "ozet")} hash', f'iz {x(a, "ozet")} metin ileri'])
        self.check('buraya bak' in out[0] and 'özet önemli' in out[1], 'yer imi ve etiket kaydedildi', out[:2])
        self.check('hash' in out[2] and 'uint32_t metniOzetle(char* metin)' in out[2], 'notlar geri okundu', out[2])
        self.check('return' in out[3] and '16777619' in out[3].replace('0x1000193', '16777619'), 'iz: dönüş değeri çarpmadan gelir', out[3])
        self.check('return' in out[4], 'iz: parametre dönüş değerini etkiler', out[4])
        # Yeni sürüm: adı aynı kalan kod bilinen fonksiyonlardan tanınır
        out = self.run('s2.exe', [f'kod {x(b, "ozet")}', f'kod {x(b, "metinGetir")}', f'kod {x(b, "ayarAc")}', 'aktar ' + os.path.join(self.dir, 's1.exe'), f'kod {x(b, "ozet")}', f'kod {x(b, "metinGetir")}', f'kod {x(b, "ayarAc")}', 'tipler', 'geri', f'kod {x(b, "ayarAc")}', 'ileri', f'kod {x(b, "ayarAc")}'])
        self.check('metniOzetle' in out[0], 'bilinen fonksiyon kendiliğinden adlandı', out[0])
        self.check('ayarlariGoster' not in out[2], 'değişen fonksiyon kendiliğinden adlanmaz', out[2])
        self.check('ayarlariGoster' in out[6] and 'metniYukle' in out[5], 'fonksiyon adları aktarıldı', out[3] + '\n' + out[6])
        self.check('uint32_t metniOzetle(char* metin)' in out[4] and 'hash' in out[4] and 'FNV' in out[4], 'imza, değişken ve yorum aktarıldı', out[4])
        self.check('cagriSayisi' in out[5] and 'metinTamponu' in out[5], 'veri adları aktarıldı', out[5])
        self.check('Ayar' in out[7], 'tipler aktarıldı', out[7])
        self.check('ayarlariGoster' not in out[9] and 'ayarlariGoster' in out[11], 'aktarma tek adımda geri alınıp yinelendi', out[9])
        # Adı kaldırınca bilinenlerden de çıkar
        self.run('s1.exe', [f'ad {x(a, "ozet")}', 'kaydet'])
        out = self.run('s2.exe', [f'kod {x(b, "ozet")}'])
        self.check('metniOzetle' not in out[0], 'geri alınan ad unutuldu', out[0])
        return self

tmp = tempfile.mkdtemp(prefix='nester_aktar_')
try:
    with concurrent.futures.ThreadPoolExecutor(2) as pool: cases = list(pool.map(lambda b: Case(b, tmp).go(), ('64', '32')))
finally:
    shutil.rmtree(tmp, ignore_errors=True)
bad = [x for c in cases for x in c.bad]
print(f'{sum(c.good for c in cases)} iyi, {len(bad)} kötü')
for x in bad: print('  ' + x)
sys.exit(bool(bad))
