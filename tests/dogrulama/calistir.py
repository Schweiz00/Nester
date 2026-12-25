# Çözücünün doğruluğunu ölçer: islevler.cpp'yi DLL olarak derler, DLL'i (kaynağına bakmadan) C'ye çevirir, bu C'yi yeniden
# derler ve her fonksiyonu özgünüyle aynı rastgele girdilerde karşılaştırır.
# Kullanım: python calistir.py <nester-cli.exe> <çalışma klasörü> [--yalniz ad,ad] [--sade] [--cesit 64_O2,32_Od] [--tur 2000] [--kaynak BAŞKA.cpp]
import argparse, concurrent.futures as cf, json, os, pathlib, re, shutil, subprocess, sys
ap = argparse.ArgumentParser()
ap.add_argument('cli'); ap.add_argument('is_klasoru'); ap.add_argument('--yalniz', default=''); ap.add_argument('--sade', action='store_true')
ap.add_argument('--cesit', default='64_O2,64_O1,64_Od,32_O2,32_O1,32_Od'); ap.add_argument('--tur', default='2000'); ap.add_argument('--kaynak', default='')
a = ap.parse_args()
sys.stdout.reconfigure(encoding='utf-8')
burasi = pathlib.Path(__file__).resolve().parent
ws = pathlib.Path(a.is_klasoru).resolve(); ws.mkdir(parents=True, exist_ok=True)
cli = str(pathlib.Path(a.cli).resolve())
VC = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip() + r'\VC\Auxiliary\Build'

def ortam(w):
    f = ws / f'ortam{w}.json'
    if not f.exists():
        t = subprocess.run(f'"{VC}\\vcvars{w}.bat" >nul 2>nul & set', shell=True, capture_output=True).stdout.decode('utf-8', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in t.splitlines() if '=' in l)), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))

kyol = pathlib.Path(a.kaynak).resolve() if a.kaynak else burasi / 'islevler.cpp'
kaynak = kyol.read_text(encoding='utf-8')
islev = {}
for m in re.finditer(r'^D\("(\w*)"\)\s+(.+?)\s*(__stdcall |__fastcall )?(\w+)\((.*?)\) \{', kaynak, re.M):
    islev[m[4]] = (m[1], m[2].strip(), (m[3] or '').strip(), m[5])

def tip(t):
    t = t.strip()
    if '*' in t: return 'void*'
    t = re.sub(r'\bconst\b', '', t).strip()
    return {'u8': 'unsigned char', 'u16': 'unsigned short', 'u32': 'unsigned', 'u64': 'uint64_t', 'i64': 'int64_t', 'Nokta': 'Yapi8', 'Uclu': 'Yapi20'}.get(t, t)
def param(p):
    if p.strip() == '...': return '...'
    if '(*' in p: return 'void*'
    return tip(p if '*' in p else p.rsplit(' ', 1)[0])

def kos(cmd, cwd, env, timeout=300):
    if env and cmd[0] == 'cl': cmd = [shutil.which('cl', path=next(v for k, v in env.items() if k.upper() == 'PATH'))] + cmd[1:]
    return subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, timeout=timeout)

def calis(cesit):
    w, opt = cesit.split('_')
    env = ortam(w)
    d = ws / (cesit + ('_sade' if a.sade else '')); d.mkdir(exist_ok=True)
    dll = d / 'asil.dll'
    if not dll.exists() or dll.stat().st_mtime < kyol.stat().st_mtime:
        r = kos(['cl', '/nologo', '/std:c++20', '/utf-8', '/' + opt, '/GS-', '/EHsc', '/MT', '/LD', str(kyol), '/Fe:asil.dll', '/link', '/INCREMENTAL:NO', *(['/OPT:NOICF'] if a.kaynak else [])], d, env)
        if r.returncode: return cesit, {'?': 'DLL derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-600:]}, {}
    shutil.copyfile(dll, d / 'kopya.dll')
    c = d / 'c'
    if c.exists():
        for f in c.glob('fn_*'): f.unlink()
    c.mkdir(exist_ok=True)
    r = kos([cli, str(dll), 'derle', str(c)] + (['sade'] if a.sade else []), d, None)
    liste = [l.split(' ') for l in (c / 'liste.txt').read_text(encoding='utf-8').splitlines()]
    for f in ('calisma.h', 'deney.h'): shutil.copyfile(burasi / f, c / f)
    pch = c / 'pch.c'
    pch.write_text('#include "calisma.h"\nchar* IMG;\n')
    ortak = ['/nologo', '/O2', '/GS-', '/MT', '/utf-8', '/w', '/arch:AVX2'] if w == '64' else ['/nologo', '/O2', '/GS-', '/MT', '/utf-8', '/w']
    r = kos(['cl', '/c', '/TC', *ortak, '/Yccalisma.h', '/Fppch.pch', 'pch.c'], c, env)
    dosyalar = [f'fn_{l[0]}.c' for l in liste if l[2] == 'tamam']
    (c / 'dosyalar.rsp').write_text('\n'.join(dosyalar))
    r = kos(['cl', '/c', '/TC', '/MP3', *ortak, '/Yucalisma.h', '/Fppch.pch', '@dosyalar.rsp'], c, env)
    hata = {}
    for l in r.stdout.decode('utf-8', 'replace').splitlines():
        if m := re.match(r'fn_([0-9A-F]+)\.c\((\d+)\)\s*: .*?(error C\d+: .*)', l): hata.setdefault(m[1], (int(m[2]), m[3]))
    var = {l[0] for l in liste if (c / f'fn_{l[0]}.obj').exists()}
    # Başka dosyalarda adı geçen ama aralık dışında kalan fonksiyonlar özgün kopyadan çağrılır
    anilan = set()
    for f in dosyalar: anilan |= set(re.findall(r'extern void\* p_([0-9A-F]+);', (c / f).read_text(encoding='utf-8')))
    taban = int(liste[0][0], 16) - int(liste[0][1], 16)
    hepsi = sorted(anilan | var, key=lambda x: int(x, 16))
    s = ['#include "deney.h"', 'extern "C" {'] + [f'void* p_{v};' for v in hepsi] + [f'extern void* adr_{v};' for v in sorted(var)] + ['}']
    deney = []
    for l in liste:
        ad = l[4]
        if ad not in islev or (a.yalniz and ad not in a.yalniz.split(',')) or l[0] not in var: continue
        tur, don, conv, ps = islev[ad]
        pl = [param(p) for p in ps.split(',')] if ps.strip() else []
        ar = ', '.join(('(int)' if '...' in pl and i >= len(pl) - 1 else f'({pl[i]})') + f'Arg{{{i}}}' for i in range(len(tur)))
        cag = f'(({tip(don)}(' + (conv or '__cdecl') + f'*)({", ".join(pl)}))f)({ar})'
        s.append(f'static void c_{ad}(void* f, Sonuc& s) {{ ' + (cag if tip(don) == 'void' else f's.yaz({cag})') + '; }')
        deney.append(f'{{"{ad}", "{tur}", 0x{l[1]}, adr_{l[0]}, c_{ad}}}')
    s.append('int main(int argc, char** argv) {')
    s.append(f'  static const Yer yer[] = {{{", ".join(f"{{0x{int(v, 16) - taban:X}, &p_{v}, " + (f"adr_{v}" if v in var else "nullptr") + "}" for v in hepsi)}}};')
    s.append(f'  static const Deney deney[] = {{{", ".join(deney)}}};')
    s.append('  return calistir(deney, (int)(sizeof(deney) / sizeof(deney[0])), yer, (int)(sizeof(yer) / sizeof(yer[0])), argc, argv);\n}')
    (c / 'deney.cpp').write_text('\n'.join(s), encoding='utf-8')
    (c / 'nesneler.rsp').write_text('\n'.join(['pch.obj'] + [f'fn_{v}.obj' for v in sorted(var)]))
    exe = d / 'deney.exe'
    r = kos(['cl', '/nologo', '/std:c++20', '/utf-8', '/O1', '/EHa', '/MT', '/w', 'deney.cpp', '@nesneler.rsp', f'/Fe:{exe}', '/link', '/INCREMENTAL:NO'], c, env)
    sonuc = {}
    adlar = {l[0]: l[4] for l in liste}
    for l in liste:
        if l[4] in islev and l[0] not in var: sonuc[l[4]] = 'DERLENMEDI' if l[2] == 'tamam' else 'CEVRILMEDI'
    if r.returncode: return cesit, {'?': 'deney derlenmedi: ' + r.stdout.decode('utf-8', 'replace')[-1500:]}, hata
    sira, tekrar = 0, 0
    while tekrar < 60:
        try: r = kos([str(exe), str(sira), a.tur], d, None, 120)
        except subprocess.TimeoutExpired: sonuc['?'] = 'zaman aşımı'; break
        cikti = r.stdout.decode('utf-8', 'replace').splitlines()
        son = None
        for l in cikti:
            p = l.split(' ', 2)
            if p[0] == 'BASLA': son = (int(p[1]), p[2]); sonuc[p[2]] = 'COKTU'
            elif p[0] in ('TAMAM', 'FARK', 'TAKILDI'): sonuc[p[1]] = p[0] if p[0] != 'FARK' else l
        if cikti and cikti[-1] == 'BITTI' or son is None: break
        sira, tekrar = son[0] + 1, tekrar + 1
    return cesit, sonuc, {f'{k} {adlar.get(k, "-")}': v for k, v in hata.items()}

with cf.ThreadPoolExecutor(3) as ex: hepsi = list(ex.map(calis, a.cesit.split(',')))
kotu = 0
for cesit, s, h in hepsi:
    iyi = sum(v == 'TAMAM' for v in s.values())
    print(f'== {cesit}: {iyi}/{len(s)} aynı, {len(h)} dosya derlenmedi')
    for k, v in h.items(): print(f'   DERLEME {k}: satır {v[0]}: {v[1][:150]}')
    for k, v in s.items():
        if v != 'TAMAM': kotu += 1; print(f'   {v[:260]}' if v.startswith('FARK') else f'   {v[:700]} {k}')
print('sorun yok' if not kotu else f'{kotu} sorun')
