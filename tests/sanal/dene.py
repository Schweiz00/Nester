# Sanal kod çözücünün doğruluğunu ölçer: korunmuş DLL (kaynağına bakmadan) C'ye çevrilir, bu C yeniden derlenir ve her
# fonksiyon korunmamış özgünüyle aynı rastgele girdilerde karşılaştırılır. Korunmuş DLL'in kodu çalıştırılmaz.
# Kullanım: python dene.py <nester-cli.exe> <korumalı.dll> <özgün sanal.dll> <çalışma klasörü> [--yalniz ad,ad] [--tur 2000]
import argparse, json, pathlib, re, shutil, subprocess, sys, time
ap = argparse.ArgumentParser()
ap.add_argument('cli'); ap.add_argument('korumali'); ap.add_argument('ozgun'); ap.add_argument('is_klasoru')
ap.add_argument('--yalniz', default=''); ap.add_argument('--tur', default='2000'); ap.add_argument('--sure', type=int, default=50)
a = ap.parse_args()
sys.stdout.reconfigure(encoding='utf-8')
kok = pathlib.Path(__file__).resolve().parents[1]
ws = pathlib.Path(a.is_klasoru).resolve(); ws.mkdir(parents=True, exist_ok=True)
VC = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip() + r'\VC\Auxiliary\Build'
b = pathlib.Path(a.ozgun).read_bytes()
pe = int.from_bytes(b[0x3c:0x40], 'little')
w = '64' if int.from_bytes(b[pe + 4:pe + 6], 'little') == 0x8664 else '32'

def ortam():
    f = ws / f'ortam{w}.json'
    if not f.exists():
        t = subprocess.run(f'"{VC}\\vcvars{w}.bat" >nul 2>nul & set', shell=True, capture_output=True).stdout.decode('utf-8', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in t.splitlines() if '=' in l)), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))
env = ortam()
def kos(cmd, cwd, e=None, timeout=60):
    if e and cmd[0] == 'cl': cmd = [shutil.which('cl', path=next(v for k, v in e.items() if k.upper() == 'PATH'))] + cmd[1:]
    return subprocess.run(cmd, cwd=cwd, env=e, capture_output=True, timeout=timeout)

# Fonksiyonların imzaları kaynaktan
TIP = {'u8': 'unsigned char', 'u16': 'unsigned short', 'u32': 'unsigned', 'u64': 'uint64_t', 'int': 'int', 'double': 'double'}
OZEL = {('secim', 'k'): 'z', ('ozyineleme', 'n'): 'n', ('parola', 's'): 'P', ('liste', 'id'): 'z'}
islev = {}
for m in re.finditer(r'^DISA (.+?) (\w+)\((.*?)\) \{', (kok / 'ornek/sanal.cpp').read_text(encoding='utf-8'), re.M):
    kod, tipler = '', []
    for p in m[3].split(','):
        t, ad = re.match(r'\s*(.+?)\s*(\w+)\s*$', p.replace('*', '* ')).groups()
        k = 'k' if 'Kayit' in t else 's' if 'char*' in t.replace(' ', '') else 'b' if '*' in t else 'n' if ad == 'n' else {'u32': 'u', 'int': 'i', 'u64': 'L', 'u8': 'c', 'u16': 'h', 'double': 'd'}[t]
        kod += OZEL.get((m[2], ad), k); tipler.append('void*' if '*' in t else TIP[t])
    islev[m[2]] = (kod, TIP.get(m[1], m[1]), tipler)

c = ws / 'c'; c.mkdir(exist_ok=True)
for f in c.glob('fn_*'): f.unlink()
shutil.copyfile(a.ozgun, ws / 'asil.dll'); shutil.copyfile(a.ozgun, ws / 'kopya.dll')
t0 = time.time()
try: r = kos([str(pathlib.Path(a.cli).resolve()), str(pathlib.Path(a.korumali).resolve()), 'derle', str(c)] + (['yalniz=' + a.yalniz] if a.yalniz else []), ws, None, a.sure)
except subprocess.TimeoutExpired: sys.exit(f'çözme {a.sure} saniyede bitmedi')
t1 = time.time()
liste = [l.split(' ') for l in (c / 'liste.txt').read_text(encoding='utf-8').splitlines()]
for f in ('calisma.h', 'deney.h'): shutil.copyfile(kok / 'dogrulama' / f, c / f)
(c / 'pch.c').write_text('#include "calisma.h"\nchar* IMG;\n')
ortak = ['/nologo', '/O2', '/GS-', '/MT', '/utf-8', '/w'] + (['/arch:AVX2'] if w == '64' else [])
kos(['cl', '/c', '/TC', *ortak, '/Yccalisma.h', '/Fppch.pch', 'pch.c'], c, env)
dosyalar = [f'fn_{l[0]}.c' for l in liste if l[2] == 'tamam']
(c / 'dosyalar.rsp').write_text('\n'.join(dosyalar))
r = kos(['cl', '/c', '/TC', '/MP3', *ortak, '/Yucalisma.h', '/Fppch.pch', '@dosyalar.rsp'], c, env)
hata = {}
for l in r.stdout.decode('utf-8', 'replace').splitlines():
    if m := re.match(r'fn_([0-9A-F]+)\.c\((\d+)\)\s*: .*?(error C\d+: .*)', l): hata.setdefault(m[1], (int(m[2]), m[3]))
var = {l[0] for l in liste if (c / f'fn_{l[0]}.obj').exists()}
anilan = set()
for f in dosyalar: anilan |= set(re.findall(r'extern void\* p_([0-9A-F]+);', (c / f).read_text(encoding='utf-8')))
taban = int(liste[0][0], 16) - int(liste[0][1], 16)
hepsi = sorted(anilan | var, key=lambda x: int(x, 16))
s = ['#include "deney.h"', 'extern "C" {'] + [f'void* p_{v};' for v in hepsi] + [f'extern void* adr_{v};' for v in sorted(var)] + ['}']
deney, sonuc, cozulmedi = [], {}, {}
for l in liste:
    ad = l[4]
    if ad not in islev or (a.yalniz and ad not in a.yalniz.split(',')): continue
    if l[0] not in var:
        sonuc[ad] = f'DERLENMEDI satır {hata[l[0]][0]}: {hata[l[0]][1][:140]}' if l[2] == 'tamam' and l[0] in hata else 'ÇEVRİLMEDİ'
        continue
    metin = (c / f'fn_{l[0]}.c').read_text(encoding='utf-8')
    if m := re.search(r'ozulemedi: (.*)', metin) or re.search(r'çözülemedi: (.*)', metin): cozulmedi[ad] = m[1].strip()[:160]
    kod, don, tipler = islev[ad]
    ar = ', '.join(f'({t})Arg{{{i}}}' for i, t in enumerate(tipler))
    cag = f'(({don}(__cdecl*)({", ".join(tipler)}))f)({ar})'
    s.append(f'static void c_{ad}(void* f, Sonuc& s) {{ ' + (cag if don == 'void' else f's.yaz({cag})') + '; }')
    deney.append(f'{{"{ad}", "{kod}", 0x{l[1]}, adr_{l[0]}, c_{ad}}}')
s.append('int main(int argc, char** argv) {')
s.append(f'  static const Yer yer[] = {{{", ".join(f"{{0x{int(v, 16) - taban:X}, &p_{v}, " + (f"adr_{v}" if v in var else "nullptr") + "}" for v in hepsi)}}};')
s.append(f'  static const Deney deney[] = {{{", ".join(deney)}}};')
s.append('  return calistir(deney, (int)(sizeof(deney) / sizeof(deney[0])), yer, (int)(sizeof(yer) / sizeof(yer[0])), argc, argv);\n}')
(c / 'deney.cpp').write_text('\n'.join(s), encoding='utf-8')
(c / 'nesneler.rsp').write_text('\n'.join(['pch.obj'] + [f'fn_{v}.obj' for v in sorted(var)]))
exe = ws / 'deney.exe'
if deney:
    r = kos(['cl', '/nologo', '/std:c++20', '/utf-8', '/O1', '/EHa', '/MT', '/w', 'deney.cpp', '@nesneler.rsp', f'/Fe:{exe}', '/link', '/INCREMENTAL:NO'], c, env)
    if r.returncode: sys.exit('deney derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-1500:])
    sira = 0
    for _ in range(len(deney) + 1):
        try: r = kos([str(exe), str(sira), a.tur], ws, None, 40)
        except subprocess.TimeoutExpired: sonuc['?'] = 'zaman aşımı'; break
        cikti, son = r.stdout.decode('utf-8', 'replace').splitlines(), None
        for l in cikti:
            p = l.split(' ', 2)
            if p[0] == 'BASLA': son = (int(p[1]), p[2]); sonuc[p[2]] = 'ÇÖKTÜ'
            elif p[0] in ('TAMAM', 'FARK', 'TAKILDI'): sonuc[p[1]] = p[0] if p[0] != 'FARK' else l
        if cikti and cikti[-1] == 'BITTI' or son is None: break
        sira = son[0] + 1
iyi = sorted(k for k, v in sonuc.items() if v == 'TAMAM')
print(f'== {pathlib.Path(a.korumali).parent.name} x{w}: {iyi and len(iyi) or 0}/{len(sonuc)} aynı ({", ".join(iyi)}); çözme {t1 - t0:.1f} sn, toplam {time.time() - t0:.1f} sn')
for k, v in sorted(sonuc.items()):
    if v != 'TAMAM': print(f'   {k}: {v[:230]}' + (f' [{cozulmedi[k]}]' if k in cozulmedi else ''))
sys.exit(len(iyi) != len(sonuc))
