# Karşılaştırma testi: Dear ImGui farklı ayarlarla derlenir; hangi fonksiyonun hangisi olduğu bağlayıcının .map dosyasından
# bilinir. Neşter'e yalnız exe'ler verilir (PDB yok), bulduğu eşlemeler gerçekle karşılaştırılır.
# Kullanım: python karsilastir_test.py <nester-cli.exe> <çalışma klasörü>
import concurrent.futures as cf, json, os, pathlib, re, shutil, subprocess, sys, time
sys.stdout.reconfigure(encoding='utf-8')
cli = str(pathlib.Path(sys.argv[1]).resolve()); ws = pathlib.Path(sys.argv[2]).resolve(); ws.mkdir(parents=True, exist_ok=True)
imgui = pathlib.Path(__file__).resolve().parents[2] / 'third_party' / 'imgui'

def ortam():
    f = ws / 'ortam64.json'
    if not f.exists():
        vs = subprocess.run([r'C:\Program Files (x86)\Microsoft Visual Studio\Installer\vswhere.exe', '-latest', '-products', '*', '-property', 'installationPath'], capture_output=True, text=True).stdout.strip()
        b = ws / 'o64.bat'; b.write_text(f'@call "{vs}\\VC\\Auxiliary\\Build\\vcvars64.bat" >nul 2>nul\n@set\n')
        o = subprocess.run(['cmd', '/c', str(b)], capture_output=True).stdout.decode('oem', 'replace')
        f.write_text(json.dumps(dict(l.split('=', 1) for l in o.splitlines() if '=' in l and l[0] != '=')), encoding='utf-8')
    return json.loads(f.read_text(encoding='utf-8'))
env = ortam(); yol = next(v for k, v in env.items() if k.upper() == 'PATH')

ANA = '''#include "imgui.h"
#include <stdio.h>
int main() {
  ImGui::CreateContext();
  ImGuiIO& io = ImGui::GetIO();
  io.DisplaySize = ImVec2(800, 600), io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
  for (int i = 0; i < 3; i++) { ImGui::NewFrame(); ImGui::Begin("a"); ImGui::Text("%d", i); ImGui::End(); ImGui::Render(); }
  printf("%d\\n", ImGui::GetDrawData()->TotalVtxCount);
  return 0;
}
'''
KAYNAK = ['imgui.cpp', 'imgui_draw.cpp', 'imgui_tables.cpp', 'imgui_widgets.cpp']
CESIT = {
    'temel': (['/O2'], KAYNAK, []),
    'surum': (['/O2', '/DImDrawIdx=unsigned int', '/DIMGUI_DISABLE_OBSOLETE_FUNCTIONS', '/DIMGUI_USE_BGRA_PACKED_COLOR'], KAYNAK[::-1], ['/BASE:0x180000000']),
    'kucuk': (['/O1'], KAYNAK, []),
    'satirici': (['/O2', '/Ob1', '/GS-'], KAYNAK[2:] + KAYNAK[:2], []),
}
def derle(ad):
    opt, kaynak, bag = CESIT[ad]; d = ws / ad; exe = d / 'ornek.exe'
    if exe.exists() and (d / 'ornek.map').exists(): return
    d.mkdir(exist_ok=True); (d / 'ana.cpp').write_text(ANA, encoding='utf-8')
    r = subprocess.run([shutil.which('cl', path=yol), '/nologo', '/MP', '/EHsc', '/MT', '/std:c++17', '/utf-8', '/I' + str(imgui), *opt, *[str(imgui / k) for k in kaynak], 'ana.cpp', '/Fe:ornek.exe',
                        '/link', '/MAP', '/INCREMENTAL:NO', '/OPT:NOREF', '/OPT:NOICF', *bag], cwd=d, env=env, capture_output=True)
    if r.returncode: print(r.stdout.decode('utf-8', 'replace')[-1500:]); sys.exit(2)

def harita(ad):  # adres -> ad
    s = (ws / ad / 'ornek.map').read_text(encoding='utf-8', errors='replace'); m = {}
    for a, v in re.findall(r'^ 0001:[0-9a-f]{8}\s+(\S+)\s+([0-9a-f]{16}) f', s, re.M): m.setdefault(int(v, 16), a)
    return m

def olc(b):
    t0 = time.time()
    o = subprocess.run([cli, str(ws / 'temel' / 'ornek.exe'), 'karsilastir', str(ws / b / 'ornek.exe'), 'hepsi'], capture_output=True, timeout=300).stdout.decode('utf-8', 'replace')
    A, B = harita('temel'), harita(b)
    # Aynı adı taşıyan birden çok fonksiyon (static) ve ikizler doğruyu belirsiz kılar: yalnız iki tarafta da tek olan adlara bakılır
    sa, sb = {}, {}
    for v in A.values(): sa[v] = sa.get(v, 0) + 1
    for v in B.values(): sb[v] = sb.get(v, 0) + 1
    ortak = {n for n in sa if sa[n] == 1 and sb.get(n) == 1}
    dogru = yanlis = ikiz = 0; nasil = {}; oran = {}; ornek = []; bulunan = set()
    for a, c, yuzde, h in re.findall(r'^= ([0-9A-F]+) ([0-9A-F]+) ([0-9.]+) (.*)$', o, re.M):
        x, y = A.get(int(a, 16)), B.get(int(c, 16))
        if x not in ortak or (y not in ortak and y is not None): continue
        if y is None: continue
        s = nasil.setdefault(h, [0, 0]); bulunan.add(x)
        oran.setdefault((h, int(float(yuzde) * 10)), [0, 0])[x != y] += 1
        if x == y: dogru += 1; s[0] += 1
        elif float(yuzde) == 1: ikiz += 1  # kodları birebir aynı iki fonksiyon: hangisi olduğu koddan anlaşılmaz
        else: yanlis += 1; s[1] += 1; ornek.append((x[:44], y[:44], yuzde, h))
    top = len(ortak)
    print(f'{b}: ortak {top}, doğru {dogru} (%{100 * dogru / max(1, top):.1f}), aynı kodlu ikiz {ikiz}, yanlış {yanlis} (%{100 * yanlis / max(1, dogru + yanlis):.2f}), eşlenmeyen {top - len(bulunan)}  [{time.time() - t0:.1f} sn]')
    for h, (d, y) in sorted(nasil.items(), key=lambda q: -sum(q[1])): print(f'    {h}: {d} doğru, {y} yanlış')
    if '-v' in sys.argv:
        for k in sorted(oran): print('      ', k[0], f'%{k[1] * 10}+', *oran[k])
        for e in ornek[:12]: print('      ', *e)
    return dogru / max(1, top), yanlis / max(1, dogru + yanlis)

with cf.ThreadPoolExecutor(2) as p: list(p.map(derle, CESIT))
kotu = 0
for b, (en_az, en_cok) in {'surum': (0.94, 0.005), 'satirici': (0.92, 0.01), 'kucuk': (0.92, 0.01)}.items():
    d, y = olc(b)
    if d < en_az or y > en_cok: kotu += 1; print('    SINIRIN ALTINDA')
print('sonuç:', 'iyi' if not kotu else f'{kotu} çeşit sınırın altında'); sys.exit(1 if kotu else 0)
