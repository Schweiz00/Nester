# Neşter

Windows programlarını inceleyen tersine mühendislik aracı. `exe`, `dll`, `sys`, `obj`, `lib` ve ham kod açar; makine kodunu C'ye çevirir, şifreli metinleri çözer, istenirse programı hata ayıklayıcıda çalıştırıp ne yaptığını gerçek değerleriyle yazar. Arayüzü ve açıklamaları Türkçedir.

Zararlı yazılım analizi, kendi programını inceleme ve öğrenme içindir. İnceleme yetkin olan dosyalarda kullan.

## İndirme

[Releases](../../releases) sayfasından `Nester-Kur.exe`. Windows 10 ya da 11, 64 bit; yönetici hakkı istemez, başka bir şey kurmak gerekmez. Kurulumsuz kullanmak için `Nester.zip`.

## Neler yapar

**Kodu okuma**
- x86 ve x64 (AVX-512 dahil): fonksiyonlar, çapraz başvurular, switch tabloları, C++ sınıfları ve istisna blokları kendiliğinden bulunur.
- C'ye çevirme. Çıktı yeniden derlenip aslıyla karşılaştırılarak sınanır. Ghidra'nın çözücüsü ikinci motor olarak içindedir.
- Her fonksiyonun ne yaptığını Türkçe anlatır. Kitaplık fonksiyonlarını, şifreleme algoritmalarını, COM ve GUID adlarını tanır.
- Go, Rust ve MinGW ile derlenmiş Windows programlarındaki adları çözer.
- Derleyiciyi, paketleyiciyi ve koruyucuyu tanır (Detect It Easy'nin PE kuralları).

**Paketli dosyalar**
- VMProtect ile korunmuş dosyayı çalıştırmadan, emülatörde açar; içe aktarma tablosunu onarır, sanallaştırılmış fonksiyonları C'ye çevirir.

**Çalıştırıp izleme**
- x64dbg'nin motoruyla 32 ve 64 bit hata ayıklama: adımlama, koşullu durma noktaları, komut kaydı, canlı yama, "buraya kim yazıyor".
- Otomatik çalıştırma: çağrılan API'ler değerleriyle, çözülen metinler, yürüyen fonksiyonlar. Değerler C kodunun yanına yazılır.
- Programın istenen fonksiyonunu seçilen değerlerle çağırma.
- Bellek denetimi: program kapanırken belleği diskteki dosyasıyla karşılaştırılır; dosyası olmayan DLL'ler, kabuk kodları, kancalar ve değiştirilmiş kod yazılır. Bilgisayarda çalışan bütün programlar da denetlenebilir.
- Uzaktan hata ayıklama: program başka bilgisayarda ya da sanal makinede çalışır, Neşter burada kalır.

**Düzenleme ve çıktı**
- Ad, yorum, tip, yapı ve fonksiyon imzası; geri alma; eski sürümde verilen adları yenisine taşıma.
- Yama: bayt ya da komut. Özgün dosyaya dokunulmaz, kopyası yazılır.
- İki dosyayı karşılaştırma; ASM, C, HTML, JSON, LST, MAP çıktısı.
- Döngülü ve koşullu betikler, x64dbg betikleri ve eklentileri. Sekiz eklenti birlikte gelir (listesi `third_party/KAYNAKLAR.txt` içinde); TitanHide ayrıca kendi sürücüsünü ister.
- Yapay zekâ bağlantısı: MCP destekleyen her program Neşter'i kullanabilir.

## Kullanım

Dosyayı pencereye bırak; analiz kendiliğinden başlar, dosya çalıştırılmaz.

Komut satırı:

```
nester-cli program.exe                  özet
nester-cli program.exe betik -          komutları klavyeden okur ("yardim" hepsini listeler)
nester-cli program.exe betik iş.txt     betik dosyasını çalıştırır
nester-cli mcp program.exe              yapay zekâ bağlantısı
```

En çok kullanılan komutlar: `ozet`, `fonksiyonlar`, `incele F`, `kod F`, `calistir`, `bellek-denetle hepsi`.

Uzaktan hata ayıklama için `nester-uzak.exe` öteki bilgisayarda açılır, gösterdiği adres ve şifre Neşter'e yazılır. Şifreyi bilen o bilgisayarda program çalıştırabilir; iş bitince kapatılmalıdır.

## Derleme

Visual Studio ("C++ ile masaüstü geliştirme" iş yükü; CMake ve Ninja onunla gelir) yeter. Visual Studio 2026 ile sınandı.

```
build.bat       derler: build\bin\Nester.exe
paket.bat       derler, kurulum dosyasını hazırlar: build\paket\Nester-Kur.exe
```

`third_party\vmp-araclari\derle.bat` isteğe bağlıdır: `vmp-*` komutlarının kullandığı dış araçları kaynaklarından derler (git ve internet ister).

| Klasör | İçindeki |
|---|---|
| `core/` | analiz motoru (`nester_core.dll`) |
| `gui/`, `cli/` | pencere ve komut satırı |
| `ayikla/`, `uzak/` | hata ayıklayıcının yardımcı programı, uzak bilgisayardaki ucu |
| `suzgec/` | bellek denetimi |
| `motor/`, `kural/` | Ghidra ve Detect It Easy bağlantıları |
| `data/` | API, tip ve imza verileri |
| `kur/` | kurulum programı ve paketleme |
| `tools/` | `data/` dosyalarını üreten betikler |
| `tests/` | testler |
| `third_party/` | dışarıdan alınan kaynaklar |

Testler Python 3 ister ve kendi örneklerini derler; kullanım her betiğin başında yazılıdır:

```
python tests\ayikla\ayikla_test.py build\bin\nester-cli.exe C:\deneme
```

## Sınırlar

- Yalnız Windows'un x86 ve x64 dosyaları. .NET programlarının yalnız başlığı okunur, C#'a çevrilmez.
- VMProtect açma, 3.9.4 ile korunmuş 64 bit bir DLL'de sınandı: 18 sanal fonksiyonun 16'sı doğru çözüldü. 32 bit korumalı dosyalarda sınanmadı.
- Themida ve öteki sanallaştırıcılar yalnız tanınır, çözülmez.
- Windows'un izin vermediği süreçlerin belleği, Neşter yönetici olarak açılmadan denetlenemez.

## Lisans

GPLv3 (`LICENSE`). İçindeki açık kaynak parçalar, sürümleri, lisansları ve yapılan değişiklikler: [third_party/KAYNAKLAR.txt](third_party/KAYNAKLAR.txt).
