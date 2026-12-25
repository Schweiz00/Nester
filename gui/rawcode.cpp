// Neşter arayüzü - ham kod: başlığı olmayan dosyanın ya da seçilen baytların kaç bit ve hangi adreste olduğu sorulur
#include <filesystem>

#include "app.h"
#include "nester/x86.h"
#include "platform.h"

using namespace ui;

namespace app {
namespace {

struct RawDialog {
  std::wstring path;      // boşsa bytes
  std::vector<u8> bytes;
  std::string name, at, err;
  Image::RawGuess guess;
  int bits = 0;           // 0: 64, 1: 32
};

// Seçilen okunuşla ilk komutlar: hangisinin anlamlı olduğu gözle görülür
void preview(const RawDialog& s, u64 at) {
  Use u(Face::Mono, 13.5f);
  x86::Insn in;
  size_t k = 0;
  for (int n = 0; n < 9; n++) {
    if (k >= s.bytes.size()) {
      ImGui::TextUnformatted(" ");
      continue;
    }
    const bool ok = x86::decode(s.bytes.data() + k, std::min<size_t>(s.bytes.size() - k, 15), at + k, !s.bits, in);
    const size_t len = ok ? in.len : 1;
    std::string b;
    for (size_t i = 0; i < len; i++) b += std::format("{:02X} ", s.bytes[k + i]);
    ImGui::PushStyleColor(ImGuiCol_Text, ok ? C.text : C.bad);
    ImGui::TextUnformatted(std::format("{:X}  {:<31}{}", at + k, b.substr(0, 30), ok ? x86::format(in) : "geçersiz").c_str());
    ImGui::PopStyleColor();
    k += len;
  }
}

void ask(std::shared_ptr<RawDialog> s) {
  openDialog("hamkod", 720, [s](bool opening) {
    title("Ham kod olarak aç");
    dimText((s->name + "  " + human(s->bytes.size())).c_str());
    gap(2);
    dimText("Bu dosyanın program başlığı yok. Kaç bitlik kod olduğunu ve bellekte hangi adreste duracağını seç; aşağıda anlamlı komutlar görünüyorsa doğrudur.", true);
    gap(8);
    segmented("bit", s->bits, {"64 bit", "32 bit"});
    ImGui::SameLine(0, px(14));
    ImGui::AlignTextToFramePadding();
    dimText("Adres");
    ImGui::SameLine(0, px(8));
    if (opening) ImGui::SetKeyboardFocusHere();
    bool ok = input("##adres", "10000", s->at, px(190), Face::Mono, ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CharsHexadecimal);
    if (std::max(s->guess.sure, s->guess.other) >= 50) {
      ImGui::SameLine(0, px(14)), ImGui::AlignTextToFramePadding();
      dimText(std::format("tahmin: {} bit", s->guess.code.x64 ? 64 : 32).c_str());
    }
    gap(8);
    const u64 at = strtoull(s->at.c_str(), nullptr, 16);
    preview(*s, at);
    gap(8);
    if (!s->err.empty()) {
      ImGui::PushStyleColor(ImGuiCol_Text, C.bad);
      ImGui::TextWrapped("%s", s->err.c_str());
      ImGui::PopStyleColor();
      gap(4);
    }
    ok |= button("Aç", Look::Primary);
    ImGui::SameLine();
    if (button("Vazgeç", Look::Plain)) closeDialog();
    if (!ok) return;
    const Image::RawCode code{!s->bits, at};
    const auto img = Image::parse(s->bytes, s->name, s->err, &code);
    if (!img) return;
    closeDialog();
    if (s->path.empty()) later([img] { openImage(img); });
    else later([path = s->path, code] { openFile(path, code); });
  });
}

}  // namespace

void askRaw(const std::wstring& path) {
  auto s = std::make_shared<RawDialog>();
  std::string err;
  if (!readFile(path, s->bytes, err)) return toast(err, Ico::Warning);
  s->path = path, s->name = toUtf8(std::filesystem::path(path).filename().wstring());
  s->guess = Image::guessRaw(s->bytes), s->bits = !s->guess.code.x64;
  Image::RawCode code = s->guess.code;
  if (doc && doc->path == path && doc->img().kind == Image::Raw) code = doc->img().raw, s->bits = !code.x64;
  s->at = hex(code.at);
  if (const auto img = Image::parse(s->bytes, s->name, err, &code)) s->bytes = img->file;  // yazıyla verilmiş baytlar çözülür
  err.clear(), ask(std::move(s));
}

void askRaw(u64 va, u64 end) {
  if (!doc || end <= va) return;
  const u8* p = doc->img().at(va, (size_t)(end - va));
  if (!p) return;
  auto s = std::make_shared<RawDialog>();
  s->bytes.assign(p, p + (end - va));
  s->name = std::format("{}-{:X}", doc->name, va), s->at = hex(va);
  s->guess = Image::guessRaw(s->bytes);
  s->bits = s->guess.sure >= 50 ? !s->guess.code.x64 : !doc->img().x64;
  ask(std::move(s));
}

}  // namespace app
