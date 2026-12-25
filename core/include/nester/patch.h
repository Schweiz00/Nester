// Neşter - yama: dosyanın baytlarını değiştirme. Dosyanın kendisine dokunulmaz; liste notlarla saklanır, istenirse
// yamalı bir kopya yazılır.
#pragma once
#include "nester/program.h"

namespace nester {

struct Patch {
  u32 rva = 0;
  std::vector<u8> before, after;  // aynı boyda; before her zaman özgün dosyadaki baytlar
  u32 end() const { return rva + (u32)after.size(); }
  bool operator==(const Patch&) const = default;
};
using Patches = std::vector<Patch>;  // rva'ya göre sıralı, üst üste binmez

// va'dan başlayarak yeni baytları listeye ekler. Üst üste binen yamalar birleşir, özgün hâline dönenler düşer.
NESTER_API bool addPatch(const Image& original, Patches& list, u64 va, std::span<const u8> bytes, std::string& err);
// Aralıktaki baytları özgün hâline döndürür
NESTER_API void revertPatch(const Image& original, Patches& list, u64 va, size_t n);
// va'yı kapsayan yama, yoksa nullptr
NESTER_API const Patch* patchAt(const Patches& list, u32 rva);

// Yamalı dosyanın baytları: sağlama toplamı yenilenir, üstüne yazılan adres kayıtları (relocation) kapatılır
NESTER_API std::vector<u8> patchedFile(const Image& original, const Patches& list, size_t* closedRelocs = nullptr);
// Yamalı görüntü; adı, yolu ve özetleri özgün dosyanınki kalır
NESTER_API std::shared_ptr<Image> patchedImage(const Image& original, const Patches& list, std::string& err);

// x64dbg'nin .1337 biçimi: ">ad" ve "RVA:ESKİ->YENİ" satırları
NESTER_API std::string patchesToText(const Image& original, const Patches& list);
NESTER_API bool patchesFromText(const Image& original, std::string_view text, Patches& list, std::string& err);

// Yazılmadan önce gösterilecek plan
struct PatchPlan {
  u64 va = 0;
  std::vector<u8> bytes;            // yazılacaklar; artan yer nop ile doldurulmuş
  size_t used = 0;                  // bunun kaçı yeni komut
  std::vector<std::string> notes;   // bilinmesi gerekenler
  std::string err;                  // doluysa yapılamaz
  bool ok() const { return err.empty() && !bytes.empty(); }
};
// Yazılan komut(lar)ı va'ya yerleştirir. Uzun gelirse sonraki komutların üstüne yazar ve bunu söyler.
NESTER_API PatchPlan planCode(const Program& p, u64 va, std::string_view text);
NESTER_API PatchPlan planNop(const Program& p, u64 begin, u64 end);
// jcc / setcc / cmovcc koşulunu tersine çevirir
NESTER_API PatchPlan planInvert(const Program& p, u64 va);
// Koşullu dal: her zaman atla ya da hiç atlama
NESTER_API PatchPlan planBranch(const Program& p, u64 va, bool taken);
// Fonksiyon hiçbir şey yapmadan dönsün; değer verilmişse onu döndürsün
NESTER_API PatchPlan planReturn(const Program& p, const Function& f, std::optional<u32> value);
// Yazıyla verilen istek: "mov eax, 1; ret", baytlar ("90 90") ya da :nop :ters :atla :atlama :don :don=1
NESTER_API PatchPlan planText(const Program& p, u64 va, const std::string& what);

// Komutun yeniden derlenebilecek yazısı: adlar yalnız geri çözülebiliyorsa kullanılır
NESTER_API std::string editableText(const Program& p, u64 va);

}  // namespace nester
