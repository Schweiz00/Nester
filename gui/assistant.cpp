// Neşter arayüzü - Asistan: kullanıcının kendi yapay zekâ programıyla sohbet. İşi Neşter'in komutlarıyla o yapar (bridge.cpp),
// burada yazışma, yaptığı işler ve izin soruları görünür
#include "app.h"
#include "imgui_internal.h"

#include <windows.h>

#include <shellapi.h>

#include <algorithm>

#include "agent.h"
#include "bridge.h"
#include "debug.h"
#include "platform.h"
#include "rich.h"

using namespace ui;

namespace app {
namespace {

struct Item {
  enum Kind : u8 { User, Text, Tool, Note, Error } kind = Text;
  std::string id, text, result;  // Tool: çağrı no, komutlar, çıktı
  bool ok = true, done = false, open = false;
  double at = 0, seconds = 0;
  Rich rich, out;
};

struct Chat {
  std::vector<std::unique_ptr<Item>> items;
  std::string input, session, model;
  std::unique_ptr<AiRun> run;
  u64 in = 0, out = 0, cached = 0;
  double since = 0;
  size_t first = 0;  // son iletinin sırası: çağrı numaraları her iletide yeniden başlayabilir
  bool low = true, focus = true, unseen = false, stopped = false;  // low: en altta dur; unseen: başka sayfadayken yanıt geldi
};
Chat T;

std::vector<AiProgram> g_found;
bool g_looked = false, g_choose = false, g_outside = false;
double g_lookedAt = 0;

void look() { g_found = findAi(), g_looked = true, g_lookedAt = ImGui::GetTime(); }

// opencode'un tanıdığı modeller: bir iki saniyede okunur. Menü her açılışta tazeler, giriş yapınca yenileri gelir
struct {
  std::unique_ptr<AiRun> run;
  std::vector<std::string> names;
  std::string find, error;
} g_models;

// Neşter'i opencode'un kendi ayarına ekleme: sohbet orada sürer, araç bu pencerede çalışır
struct {
  std::unique_ptr<AiRun> run;
  std::string result;
} g_join;

// Claude Code'un bildiği modeller; opencode'unkiler programdan okunur, ötekilerde adı kullanıcı yazar
constexpr std::pair<const char*, const char*> kModels[] = {{"Opus 5.6", "claude-opus-5-6"}, {"Sonnet 5.6", "claude-sonnet-5-6"}, {"Haiku 5.5", "claude-haiku-5-5"}, {"Fable 5.2", "claude-fable-5-2"}};
constexpr std::pair<const char*, const char*> kEfforts[] = {{"Programın seçtiği", ""}, {"Düşük", "low"}, {"Orta", "medium"}, {"Yüksek", "high"}, {"Çok yüksek", "xhigh"}, {"Maksimum", "max"}};
bool hasEffort(const AiProgram& p) { return p.kind == AiProgram::Claude || p.kind == AiProgram::Codex; }
std::string effortName() {
  for (auto& [name, id] : kEfforts)
    if (cfg.aiEffort == id) return name;
  return cfg.aiEffort;
}
std::string modelName() {
  for (auto& [name, id] : kModels)
    if (cfg.aiModel == id) return name;
  return cfg.aiModel;
}
const AiProgram* chosen() {
  for (auto& p : g_found)
    if (p.id == cfg.ai) return &p;
  return nullptr;
}

Item& push(Item::Kind k, const std::string& text, bool done = true) {
  auto i = std::make_unique<Item>();
  i->kind = k, i->text = text, i->done = done, i->at = ImGui::GetTime();
  i->rich.set(text);
  T.items.push_back(std::move(i));
  return *T.items.back();
}

std::string count(u64 n) { return n < 1000 ? std::to_string(n) : n < 1000000 ? std::format("{:.1f} bin", (double)n / 1000) : std::format("{:.1f} milyon", (double)n / 1000000); }

// Yapay zekâ "şu fonksiyon" denince neyin kastedildiğini bilsin
std::string where() {
  if (!doc) return "açık dosya yok";
  std::string s = "açık dosya " + doc->name;
  if (here.va) s += ", imleç " + hex(here.va);
  if (const int f = curFunc(); f >= 0) s += " (" + funcTitle((u32)f) + ")";
  if (debugAlive()) s += ", program çalışıyor";
  return s;
}

void send(const std::string& text) {
  const AiProgram* p = chosen();
  const size_t a = text.find_first_not_of(" \t\r\n"), b = text.find_last_not_of(" \t\r\n");
  if (!p || T.run || a == text.npos) return;
  const std::string s = text.substr(a, b - a + 1);
  T.first = T.items.size();
  push(Item::User, s);
  AiRequest r;
  r.prompt = "[Neşter: " + where() + "]\n" + s;
  r.session = T.session, r.model = cfg.aiModel, r.effort = cfg.aiEffort, r.folder = dataDir() + L"\\asistan", r.window = GetCurrentProcessId();
  T.since = ImGui::GetTime(), T.low = true, T.stopped = false;
  T.run = std::make_unique<AiRun>(*p, r, [] { plat::wake(); });
}

void stopRun() {
  if (!T.run) return;
  T.stopped = true;
  T.run->stop();
}

// ---------------------------------------------------------------- son sohbet

std::wstring chatPath() { return dataDir() + L"\\asistan\\sohbet.json"; }

// Her yanıttan sonra yazılır; program yeniden açılınca kaldığı yerden sürdürülebilir
void keepChat() {
  if (hidden && !_wgetenv(L"NESTER_DENEME_AI")) return;
  Json v = Json::array();
  for (size_t i = T.items.size() > 300 ? T.items.size() - 300 : 0; i < T.items.size(); i++) {
    const Item& x = *T.items[i];
    Json o = Json::object({{"tur", (int)x.kind}, {"yazi", cleanUtf8(x.text)}});
    if (!x.result.empty()) o.set("cikti", cleanUtf8(x.result.substr(0, 20000)));
    if (!x.ok) o.set("olmadi", true);
    v.add(o);
  }
  Json o = Json::object({{"ai", cfg.ai}, {"sohbet", T.session}, {"model", T.model}, {"girdi", T.in}, {"cikti", T.out}, {"onbellek", T.cached}});
  makeFolder(dataDir() + L"\\asistan");
  writeFile(chatPath(), o.set("satirlar", v).dump());
}

struct Last {
  bool looked = false;
  Json chat;
  std::string head;  // ilk ileti
} g_last;

void lookLast() {
  if (std::exchange(g_last.looked, true)) return;
  std::vector<u8> d;
  std::string err;
  if (!readFile(chatPath(), d, err) || !Json::parse({(const char*)d.data(), d.size()}, g_last.chat)) return;
  for (auto& x : g_last.chat["satirlar"].items())
    if ((int)x["tur"].num(9) == (int)Item::User) { g_last.head = x["yazi"].str(); break; }
}

void resumeLast() {
  const Json c = g_last.chat;
  T = Chat{};
  if (c["ai"].str() != cfg.ai) cfg.ai = c["ai"].str(), cfg.aiModel.clear(), saveSettings();
  T.session = c["sohbet"].str(), T.model = c["model"].str();
  T.in = (u64)c["girdi"].num(), T.out = (u64)c["cikti"].num(), T.cached = (u64)c["onbellek"].num();
  for (auto& x : c["satirlar"].items()) {
    Item& i = push((Item::Kind)std::clamp((int)x["tur"].num(), 0, (int)Item::Error), x["yazi"].str());
    i.result = x["cikti"].str(), i.ok = !x["olmadi"].flag();
  }
}

void fresh() {  // yeni sohbet
  stopRun();
  T.run.reset();
  const std::string keep = T.input;
  T = Chat{};
  T.input = keep;
  g_last = {};
}

// Claude Code'da Opus 5.6 ile başlanır; menüden değiştirilir. Ötekiler kendi ayarlarındaki modeli kullanır
void connectTo(const AiProgram& p) {
  if (cfg.ai != p.id) fresh(), cfg.aiModel = p.kind == AiProgram::Claude ? kModels[0].second : "";
  cfg.ai = p.id, g_choose = false, saveSettings();
}

// AI programlarının İngilizce hataları: sık görülenler Türkçe anlatılır, aslı satırın altında açılır
enum class Trouble : u8 { Other, Blocked, Login, Free, Limit, Busy, Net, Model };
Trouble troubleOf(std::string s) {
  for (char& c : s) c = (char)tolower((u8)c);
  const auto any = [&](std::initializer_list<const char*> list) { return std::any_of(list.begin(), list.end(), [&](const char* k) { return s.find(k) != s.npos; }); };
  if (any({"safeguards flagged", "[cyber]", "usage policy", "legal/aup"})) return Trouble::Blocked;
  if (any({"free usage limit"})) return Trouble::Free;
  if (any({"usage limit", "limit reached", "hit your limit", "out of credits", "credit balance", "quota", "insufficient balance"})) return Trouble::Limit;
  if (any({"login", "log in", "logged", "api key", "apikey", "credential", "unauthorized", "401", "sign in", "authentication", "auth type"})) return Trouble::Login;
  if (any({"overloaded", "529", "rate limit", "rate_limit", "429", "too many requests", "503"})) return Trouble::Busy;
  if (any({"invalid model", "model unavailable", "model not found"})) return Trouble::Model;
  if (any({"enotfound", "econnrefused", "econnreset", "etimedout", "connection error", "fetch failed", "getaddrinfo", "network"})) return Trouble::Net;
  return Trouble::Other;
}
std::string troubleText(Trouble t, const std::string& own) {
  switch (t) {
    case Trouble::Blocked:
      return "Yapay zekânın güvenlik süzgeci bu iletiyi durdurdu. Süzgeç geniş tutuluyor, bazen zararsız incelemeleri de yakalıyor; Neşter'in hatası değil. "
             "Aynı içerik sohbette kaldığı için burada sürdürürsen büyük ihtimalle yine takılır: yeni sohbette neyi, neden incelediğini açıkça yaz ya da başka model seç.";
    case Trouble::Login: return "Bu programda oturum açık değil. Giriş yap, sonra iletini yeniden yolla.";
    case Trouble::Free:
      return "OpenCode bu ücretsiz modeli Neşter'in penceresinden gelen isteğe vermedi; ücretsiz modeller OpenCode'un kendi içinde çalışıyor. "
             "Neşter'i OpenCode'a ekle, sohbeti orada sürdür. Burada kalmak istersen başka bir model seç.";
    case Trouble::Limit: return "Hesabının kullanım hakkı dolmuş. Hak yenilenince ya da başka bir modelle sürdürebilirsin.";
    case Trouble::Busy: return "Yapay zekânın sunucusu şu an yoğun. Biraz bekleyip iletini yeniden yolla.";
    case Trouble::Net: return "Yapay zekânın sunucusuna ulaşılamadı. İnternet bağlantını denetleyip yeniden dene.";
    case Trouble::Model: return "Seçili model bu programda yok. Listeden başka bir model seç.";
    default: return own;
  }
}
void openLink(const wchar_t* url) { ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL); }

std::string folded(std::string_view s) {  // yalnız harf ve rakam: "DeepSeek V4.1" ile "deepseek-v4.1" aynı
  std::string r;
  for (const char c : s)
    if (isalnum((u8)c)) r += (char)tolower((u8)c);
  return r;
}

// Aranan sözcüklerin en çoğunu taşıyan modeller: programın listesinde görünen ad ("... 1214 Free") yazılınca da bulunsun
std::vector<const std::string*> foundModels() {
  std::vector<std::string> words;
  for (size_t i = 0, j; i < g_models.find.size(); i = j + 1) {
    j = std::min(g_models.find.find(' ', i), g_models.find.size());
    if (std::string w = folded(std::string_view(g_models.find).substr(i, j - i)); !w.empty()) words.push_back(std::move(w));
  }
  std::vector<const std::string*> v;
  size_t best = words.empty() ? 0 : 1;
  for (auto& name : g_models.names) {
    const std::string f = folded(name);
    const size_t n = (size_t)std::count_if(words.begin(), words.end(), [&](auto& w) { return f.find(w) != f.npos; });
    if (n > best) v.clear(), best = n;
    if (n == best) v.push_back(&name);
  }
  return v;
}

void modelList(const AiProgram& p) {
  if (ImGui::IsWindowAppearing()) {
    g_models.find.clear();
    if (!g_models.run) {
      AiRequest r;
      r.kind = AiRequest::Models, r.folder = dataDir() + L"\\asistan";
      g_models.run = std::make_unique<AiRun>(p, r, [] { plat::wake(); });
    }
    ImGui::SetKeyboardFocusHere();
  }
  const float w = px(400);
  const bool enter = input("##model", "ara: deepseek, claude, free...", g_models.find, w, Face::Text, ImGuiInputTextFlags_EnterReturnsTrue);
  const std::string& find = g_models.find;
  const auto found = foundModels();
  const auto pick = [](const std::string& id, const std::string& title, bool now = false) {
    if (ImGui::MenuItem(title.c_str(), nullptr, cfg.aiModel == id) || now) cfg.aiModel = id, saveSettings(), ImGui::CloseCurrentPopup();
  };
  ImGui::BeginChild("modeller", {w, px(300)}, 0, ImGuiWindowFlags_NoNav);
  if (find.empty()) pick("", p.name + "'un seçtiği");
  for (auto* s : found) pick(*s, *s, enter && found.size() == 1);
  // Listede olmayan bir yazım: "sağlayıcı/model#high" gibi
  if (find.find('/') != find.npos && std::none_of(found.begin(), found.end(), [&](auto* s) { return *s == find; })) pick(find, "Yazdığımı kullan: " + find);
  else if (g_models.run && g_models.names.empty()) dimText("Modeller okunuyor...");
  else if (!g_models.error.empty()) dimText(("Model listesi okunamadı: " + g_models.error).c_str(), true);
  else if (found.empty()) dimText("Eşleşen model yok");
  ImGui::EndChild();
}

void joinButton(const AiProgram& p) {
  if (button(g_join.run ? "Ekleniyor...##ekle" : "OpenCode'a ekle##ekle", Look::Primary, Ico::Link, 0, !g_join.run)) {
    AiRequest r;
    r.kind = AiRequest::Join, r.folder = dataDir() + L"\\asistan";
    g_join.result.clear(), g_join.run = std::make_unique<AiRun>(p, r, [] { plat::wake(); });
  }
  if (!g_join.run && g_join.result.empty()) tip("OpenCode'un kendi \"mcp add\" komutunu çalıştırır; ayarındaki öteki değerler olduğu gibi kalır.");
}

void modelItems(const AiProgram& p) {
  if (p.kind == AiProgram::Claude) {
    dimText("Model");
    if (ImGui::MenuItem("Claude Code'un seçtiği", nullptr, cfg.aiModel.empty())) cfg.aiModel.clear(), saveSettings();
    for (auto& [title, id] : kModels)
      if (ImGui::MenuItem(title, nullptr, cfg.aiModel == id)) cfg.aiModel = id, saveSettings();
  } else if (p.kind == AiProgram::OpenCode) {
    dimText("Model");
    modelList(p);
  } else {
    dimText("Model (boşsa programın kendi seçtiği)");
    input("##model", "model adı", cfg.aiModel, px(260), Face::Mono);
    if (ImGui::IsItemDeactivatedAfterEdit()) saveSettings();
  }
}

// ---------------------------------------------------------------- yazışma

float cardText(Item& i, float x, float w) {  // kullanıcının iletisi: sağda, kendi eninde
  const float pad = px(12), most = w * 0.78f - pad * 2;
  float tw = 0;
  for (size_t a = 0, b; a <= i.text.size(); a = b + 1) b = std::min(i.text.find('\n', a), i.text.size()), tw = std::max(tw, ui::width(std::string_view(i.text).substr(a, b - a), Face::Text, 15.5f));
  tw = std::min(most, tw + px(2));
  const float h = i.rich.height(tw);
  const ImVec2 p{x + w - tw - pad * 2, ImGui::GetCursorScreenPos().y};
  ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + tw + pad * 2, p.y + h + px(14)}, C.select, px(12));
  i.rich.draw({p.x + pad, p.y + px(7)});
  return h + px(14);
}

void toolRow(Item& i, float x, float w) {
  const ImVec2 p{x, ImGui::GetCursorScreenPos().y};
  const float h = px(30);
  ImDrawList* d = ImGui::GetWindowDrawList();
  if (ImGui::InvisibleButton("satir", {w, h})) i.open = !i.open;
  const bool hov = ImGui::IsItemHovered();
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  if (hov || i.open) d->AddRectFilled(p, {p.x + w, p.y + h}, C.hover, px(7));
  const ImVec2 c{p.x + px(15), p.y + h / 2};
  if (!i.done) spinner(d, c, px(6), C.accent);
  else icon(d, i.ok ? Ico::Check : Ico::Warning, c, 16, i.ok ? C.good : C.warn);
  const size_t lines = (size_t)std::count(i.text.begin(), i.text.end(), '\n');
  const std::string more = std::format("{}{}", lines ? std::format("+{} komut   ", lines) : "", i.done && i.seconds >= 1 ? std::format("{:.0f} sn", i.seconds) : "");
  const float mw = ui::width(more, Face::Text, 13.5f);
  textClip(d, {p.x + px(32), p.y + (h - lineOf(Face::Mono, 14)) / 2}, w - px(32 + 38) - mw, C.dim, i.text.substr(0, i.text.find('\n')), Face::Mono, 14);
  ui::text(d, {p.x + w - px(30) - mw, p.y + (h - lineOf(Face::Text, 13.5f)) / 2}, C.off, more, Face::Text, 13.5f);
  icon(d, i.open ? Ico::Down : Ico::Right, {p.x + w - px(15), p.y + h / 2}, 15, C.off);
  if (!i.open) return;
  std::string all = i.result;
  if (lines) all = i.text + "\n\n" + all;
  if (all.empty()) all = i.done ? "çıktı yok" : "sürüyor";
  i.out.set(all, true);
  const float in = w - px(24), th = i.out.height(in - px(14));
  ImGui::SetCursorScreenPos({x, p.y + h + px(4)});
  ImGui::PushStyleColor(ImGuiCol_ChildBg, C.key);
  ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, px(8));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(12), px(9)});
  ImGui::BeginChild("cikti", {w, std::min(th + px(18), px(340))}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  i.out.draw(ImGui::GetCursorScreenPos());
  if (ImGui::IsWindowHovered() && ImGui::IsMouseClicked(1)) plat::copyText(all), toast("Kopyalandı", Ico::Copy);
  ImGui::EndChild();
  ImGui::PopStyleVar(2);
  ImGui::PopStyleColor();
}

bool again = false;  // yeni sohbet, son ileti yazı kutusunda

void item(Item& i, float x, float w, bool last) {
  const float y = ImGui::GetCursorScreenPos().y;
  ImDrawList* d = ImGui::GetWindowDrawList();
  ImGui::SetCursorScreenPos({x, y});
  switch (i.kind) {
    case Item::User: cardText(i, x, w), gap(8); break;
    case Item::Tool: toolRow(i, x, w); break;
    case Item::Text: {
      const float h = i.rich.height(w);
      // Üstüne gelince kopyalama düğmesi
      if (i.done && ImGui::IsMouseHoveringRect({x, y}, {x + w + px(34), y + h + px(10)})) {
        ImGui::SetCursorScreenPos({x + w + px(4), y});
        if (iconButton("kopya", Ico::Copy, "Yanıtı kopyala")) plat::copyText(i.text), toast("Kopyalandı", Ico::Copy);
      }
      i.rich.draw({x, y + px(4)});
      gap(4);
      break;
    }
    case Item::Note: case Item::Error: {
      const bool bad = i.kind == Item::Error;
      const Trouble t = bad ? troubleOf(i.text) : Trouble::Other;
      icon(d, bad ? Ico::Warning : Ico::Info, {x + px(10), y + px(12)}, 16, bad ? C.bad : C.off);
      ImGui::SetCursorScreenPos({x + px(26), y + px(2)});
      ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - px(26));
      ImGui::PushStyleColor(ImGuiCol_Text, bad ? C.bad : C.dim);
      ImGui::TextUnformatted(troubleText(t, i.text).c_str());
      ImGui::PopStyleColor();
      if (t != Trouble::Other && i.open) {
        ImGui::SetCursorScreenPos({x + px(26), ImGui::GetCursorScreenPos().y});
        dimText(i.text.c_str());
      }
      ImGui::PopTextWrapPos();
      if (t != Trouble::Other) {
        ImGui::SetCursorScreenPos({x + px(26), ImGui::GetCursorScreenPos().y + px(4)});
        if (last && t == Trouble::Login && chosen()) {
          if (button("Giriş yap", Look::Outline, Ico::Lock) && !openLogin(*chosen())) toast("Giriş penceresi açılamadı", Ico::Warning);
          tip("Programın kendi giriş komutunu ayrı bir pencerede başlatır. Hesabın yalnız o programda durur; Neşter görmez.");
          ImGui::SameLine();
        }
        if (last && t == Trouble::Blocked) {
          if (button("Yeni sohbet##hata", Look::Outline, Ico::Plus)) again = true;
          tip("Son iletin yazı kutusunda kalır; neyi, neden incelediğini ekleyip yollayabilirsin");
          ImGui::SameLine();
        }
        const bool join = last && t == Trouble::Free && chosen() && chosen()->kind == AiProgram::OpenCode;
        if (join) joinButton(*chosen()), ImGui::SameLine();
        if (last && (t == Trouble::Blocked || t == Trouble::Free || t == Trouble::Limit || t == Trouble::Model) && chosen()) {
          if (button("Model değiştir", Look::Outline, Ico::Down)) ImGui::OpenPopup("hatamodel");
          if (beginMenu("hatamodel")) modelItems(*chosen()), endMenu();
          ImGui::SameLine();
        }
        if (last && t == Trouble::Blocked && chosen() && chosen()->kind == AiProgram::Claude) {
          if (button("Doğrulama programı", Look::Plain, Ico::Shield)) openLink(L"https://portal.anthropic.com/programs");
          tip("Anthropic, güvenlik işi yapanlara doğrulamadan sonra bu süzgeci gevşetiyor. Başvuru sayfasını tarayıcıda açar.");
          ImGui::SameLine();
        }
        if (button(i.open ? "Özgün yazıyı gizle" : "Özgün yazı", Look::Plain)) i.open = !i.open;
        if (join && !g_join.result.empty()) {
          ImGui::SetCursorScreenPos({x + px(26), ImGui::GetCursorScreenPos().y + px(4)});
          ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + w - px(26));
          dimText(g_join.result.c_str());
          ImGui::PopTextWrapPos();
        }
      }
      gap(4);
      break;
    }
  }
}

void suggestions(float x, float w) {
  // Düğmenin yazısı ve yollanan ileti; boşsa yazının kendisi
  static const std::pair<const char*, const char*> with[] = {
      {"Baştan sona kendin incele", "Bu programı baştan sona kendin incele: özetten başla, önemli fonksiyonları sırayla aç, emin olduklarına anlamlı ad ve kısa yorum yaz, durağan bakışla anlaşılmayan yer kalırsa çalıştırıp değerlere bak. Sonunda programın ne yaptığını, nasıl çalıştığını ve dikkat çeken yerleri adresleriyle özetle."},
      {"Bu program ne yapıyor?", ""}, {"Açık olan fonksiyonu açıkla", ""}, {"Şüpheli bir şey var mı?", ""}, {"Çalıştırıp ne yaptığını anlat", ""}, {"Önemli fonksiyonlara anlamlı adlar ver", ""}};
  const ImVec2 z = ImGui::GetContentRegionAvail();
  const float cx = x + w / 2, y = ImGui::GetCursorScreenPos().y + std::max(px(20), z.y * 0.28f);
  ImDrawList* d = ImGui::GetWindowDrawList();
  icon(d, Ico::Spark, {cx, y}, 40, C.off, 1.2f);
  const char* head = doc ? "Ne yapmamı istersin?" : "Önce bir dosya aç ya da yolunu yaz";
  ui::text(d, {cx - ui::width(head, Face::Bold, 18) / 2, y + px(32)}, C.text, head, Face::Bold, 18);
  const char* body = "İsteğini yaz; adımları kendi yapar. Programı çalıştırmadan ve dosyaya yazmadan önce sana sorar.";
  ui::text(d, {cx - ui::width(body) / 2, y + px(60)}, C.dim, body);
  if (!doc) {
    ImGui::SetCursorScreenPos({x, y + px(84)});
    ImGui::Dummy({1, 1});
    return;
  }
  float line = 0, yy = y + px(100);
  std::vector<std::pair<float, std::vector<const std::pair<const char*, const char*>*>>> rows(1);
  for (auto& s : with) {
    const bool main = &s == with;
    const float sw = ui::width(s.first, main ? Face::Bold : Face::Text, 15.5f) + px(24);
    if (line + sw > w * 0.9f && line > 0) rows.push_back({}), line = 0;
    rows.back().second.push_back(&s), rows.back().first = line += sw + px(8);
  }
  for (auto& [rw, r] : rows) {
    ImGui::SetCursorScreenPos({cx - (rw - px(8)) / 2, yy});
    for (size_t i = 0; i < r.size(); i++) {
      if (i) ImGui::SameLine(0, px(8));
      if (button(r[i]->first, r[i] == with ? Look::Primary : Look::Outline)) send(*r[i]->second ? r[i]->second : r[i]->first);
    }
    yy += px(40);
  }
}

void lastChat(float x, float w) {  // önerilerin altında
  lookLast();
  if (g_last.head.empty() || std::none_of(g_found.begin(), g_found.end(), [](const AiProgram& p) { return p.id == g_last.chat["ai"].str(); })) return;
  std::string s = g_last.head.substr(0, g_last.head.find('\n'));
  s = "Son sohbeti sürdür: " + (s.size() > 60 ? s.substr(0, fitting(s, px(340))) + "..." : s);
  const float bw = ui::width(s, Face::Text, 15.5f) + px(48);
  gap(14);
  ImGui::SetCursorScreenPos({x + (w - bw) / 2, ImGui::GetCursorScreenPos().y});
  if (button((s + "##son").c_str(), Look::Plain, Ico::Clock, bw)) resumeLast();
}

void thread(ImVec2 z) {
  ImGui::BeginChild("sohbet", z, 0, ImGuiWindowFlags_NoNav);
  const float full = ImGui::GetContentRegionAvail().x, w = std::min(px(840), full - px(76)), x = ImGui::GetCursorScreenPos().x + (full - w) / 2;
  if (T.items.empty()) {
    suggestions(x, w), lastChat(x, w);
  } else {
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(8), px(4)});
    gap(10);
    for (size_t i = 0; i < T.items.size(); i++) {
      ImGui::PushID((int)i);
      item(*T.items[i], x, w, i + 1 == T.items.size());
      ImGui::PopID();
    }
    if (const auto a = bridgeAsk()) {
      gap(4);
      ImGui::SetCursorScreenPos({x, ImGui::GetCursorScreenPos().y});
      ImGui::BeginChild("izinyeri", {w, 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
      ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, {px(8), px(6)});
      askCard(*a);
      ImGui::PopStyleVar();
      ImGui::EndChild();
    } else if (T.run) {
      const ImVec2 p{x, ImGui::GetCursorScreenPos().y + px(4)};
      const std::string now = bridgeNow();
      const double t = ImGui::GetTime() - T.since;
      spinner(ImGui::GetWindowDrawList(), {p.x + px(15), p.y + px(12)}, px(6), C.dim);
      textClip(ImGui::GetWindowDrawList(), {p.x + px(32), p.y + px(2)}, w - px(40), C.dim, (now.empty() ? "Düşünüyor" : "Şu an: " + now) + (t > 5 ? std::format("   {:.0f} sn", t) : ""));
      gap(30);
    }
    gap(10);
    ImGui::PopStyleVar();
  }
  // Kullanıcı yukarı kaydırmadıkça son satır görünür kalır
  const float most = ImGui::GetScrollMaxY();
  const bool wheel = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem) && ImGui::GetIO().MouseWheel > 0;
  if (wheel || ImGui::GetActiveID() == ImGui::GetWindowScrollbarID(ImGui::GetCurrentWindow(), ImGuiAxis_Y)) T.low = false;
  else if (ImGui::GetScrollY() >= most - px(4)) T.low = true;
  if (T.low) ImGui::SetScrollY(most + px(200));
  ImGui::EndChild();
}

void writeBox(ImVec2 z) {
  const AiProgram* p = chosen();
  const float full = z.x, w = std::min(px(860), full - px(48)), bw = px(40);
  const ImVec2 at = ImGui::GetCursorScreenPos();
  const float x = at.x + (full - w) / 2, h = z.y - px(34);
  ImDrawList* d = ImGui::GetWindowDrawList();
  d->AddRectFilled({x, at.y}, {x + w, at.y + h}, C.panel, px(12));
  ImGui::SetCursorScreenPos({x + px(4), at.y + px(3)});
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0);
  ImGui::PushStyleColor(ImGuiCol_FrameBg, 0);
  const bool enter = message("##ileti", doc ? "Ne istiyorsun? Örnek: bu fonksiyon hangi dosyaları okuyor" : "Ne istiyorsun? Örnek: şu dosyayı aç ve özetle: C:\\...", T.input, {w - bw - px(12), h - px(6)}, std::exchange(T.focus, false));
  const bool active = ImGui::IsItemActive();
  ImGui::PopStyleColor();
  ImGui::PopStyleVar();
  d->AddRect({x, at.y}, {x + w, at.y + h}, active ? alpha(C.accent, 0.8f) : C.border, px(12), px(1));
  const bool ready = T.input.find_first_not_of(" \t\r\n") != T.input.npos;
  const ImVec2 b{x + w - bw - px(2), at.y + h - bw - px(1)}, c{b.x + bw / 2, b.y + bw / 2};
  ImGui::SetCursorScreenPos(b);
  const bool hit = ImGui::InvisibleButton("yolla", {bw, bw}), hov = ImGui::IsItemHovered();
  if (hov) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
  tip(T.run ? "Durdur" : "Gönder (Enter)");
  const bool on = T.run || ready;
  d->AddCircleFilled(c, px(15), T.run ? (hov ? C.text : C.dim) : on ? (hov ? mix(C.accent, C.text, 0.15f) : C.accent) : C.key);
  if (T.run) d->AddRectFilled({c.x - px(4), c.y - px(4)}, {c.x + px(5), c.y + px(5)}, C.bg, px(1.5f));
  else icon(d, Ico::Up, {c.x, c.y - px(1)}, 19, on ? C.onAccent : C.off, 2.2f);
  if (hit && T.run) stopRun();
  else if ((hit || enter) && ready && !T.run) {
    const std::string s = std::exchange(T.input, {});
    send(s), T.focus = true;
  } else if (enter) {
    T.focus = true;
  }
  std::string s = p ? p->name : "";
  if (!T.model.empty()) s += " · " + T.model;
  if (p && hasEffort(*p) && !cfg.aiEffort.empty()) s += " · düşünme: " + effortName();
  if (T.in + T.out) s += std::format(" · {} girdi, {} çıktı", count(T.in), count(T.out)) + (T.cached ? std::format(" ({} önbellekten)", count(T.cached)) : "") + " token";
  textClip(d, {x + px(12), at.y + h + px(7)}, w - px(24), C.off, s, Face::Text, 13.5f);
  ImGui::SetCursorScreenPos(at);
  ImGui::Dummy(z);
}

// ---------------------------------------------------------------- bağlanma

void copyRow(const char* id, const std::string& s) {
  ImGui::PushID(id);
  const float w = ImGui::GetContentRegionAvail().x;
  const ImVec2 p = ImGui::GetCursorScreenPos();
  Rich r;
  r.set(s, true);
  const float h = r.height(w - px(24) - px(34));
  ImGui::GetWindowDrawList()->AddRectFilled(p, {p.x + w, p.y + h + px(18)}, C.key, px(8));
  r.draw({p.x + px(12), p.y + px(9)});
  const ImVec2 next{p.x, p.y + h + px(24)};
  ImGui::SetCursorScreenPos({p.x + w - px(34), p.y + px(5)});
  if (iconButton("k", Ico::Copy, "Kopyala")) plat::copyText(s), toast("Kopyalandı", Ico::Copy);
  ImGui::SetCursorScreenPos(next);
  ImGui::Dummy({1, 0});
  ImGui::PopID();
}

void outside() {
  const std::string cli = toUtf8(moduleDir() + L"\\nester-cli.exe");
  beginCard("dis", {0, 0}, 16, ImGuiChildFlags_AutoResizeY);
  title("Başka bir AI programından bağlan");
  dimText("MCP destekleyen her program (Claude masaüstü, Antigravity, Cursor ve benzerleri) açık olan Neşter penceresini kullanabilir. Onun ayarına aşağıdakini ekle; sohbet o programda sürer, izinleri yine burada sen verirsin.", true);
  gap(4);
  for (auto& p : g_found)
    if (p.kind == AiProgram::OpenCode) {
      joinButton(p);
      if (!g_join.result.empty()) dimText(g_join.result.c_str(), true);
      gap(4);
    }
  caption("AYAR DOSYASINA");
  copyRow("json", "{\n  \"mcpServers\": {\n    \"nester\": {\n      \"command\": \"" + jsonEscape(cli) + "\",\n      \"args\": [\"mcp\"]\n    }\n  }\n}");
  caption("YA DA KOMUTLA");
  copyRow("claude", "claude mcp add nester -- \"" + cli + "\" mcp");
  copyRow("codex", "codex mcp add nester -- \"" + cli + "\" mcp");
  endCard();
}

void chooser() {
  if (ImGui::GetTime() - g_lookedAt > 3) look();  // bu sırada kurulan program kendiliğinden listeye girer
  plat::every(3000);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(14)});
  ImGui::BeginChild("baglan", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  ImGui::BeginChild("kol", {std::min(ImGui::GetContentRegionAvail().x, px(820)), 0}, ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  dimText("Bilgisayarında kurulu bir AI programını seç, sonra ne istediğini buraya yaz: dosyayı Neşter'in araçlarıyla o inceler, adlandırır, yamalar, istersen çalıştırır.", true);
  gap(6);
  for (auto& p : g_found) {
    ImGui::PushID(p.id.c_str());
    beginCard("ai", {0, 0}, 14, ImGuiChildFlags_AutoResizeY);
    const ImVec2 q = ImGui::GetCursorScreenPos();
    const float w = ImGui::GetContentRegionAvail().x;
    title(p.name.c_str());
    textClip(ImGui::GetWindowDrawList(), ImGui::GetCursorScreenPos(), w - px(150), C.off, toUtf8(p.first.empty() ? p.exe : p.first[0]), Face::Text, 14);
    gap(16);
    const ImVec2 next = ImGui::GetCursorScreenPos();
    ImGui::SetCursorScreenPos({q.x + w - px(120), q.y + px(4)});
    if (button("Bağlan", Look::Primary, Ico::Link, px(120))) connectTo(p);
    ImGui::SetCursorScreenPos(next);
    ImGui::Dummy({1, 0});
    endCard();
    ImGui::PopID();
  }
  if (g_found.empty()) {
    beginCard("yok", {0, 0}, 16, ImGuiChildFlags_AutoResizeY);
    title("Kurulu bir AI programı bulunamadı");
    dimText("Claude Code, Codex, Qwen Code ve opencode doğrudan bağlanır. Birini kurup giriş yapınca burada görünür.", true);
    endCard();
  }
  gap(2);
  dimText("Yazdıkların ve yapay zekânın istediği bölümler (kod, metinler, çalışma sonuçları) seçtiğin programın sunucusuna, kendi hesabınla gider. Neşter hesabını ve anahtarını görmez.", true);
  gap(8);
  outside();
  ImGui::EndChild();
  gap(10);
  ImGui::EndChild();
}

// Dışarıdan bağlanan programların yaptıkları
void outsideStrip() {
  const auto rows = bridgeRows();
  const auto who = bridgeClients();
  const BridgeRow* last = rows.empty() ? nullptr : &rows.back();
  if (!last && who.empty()) return;
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {px(18), px(6)});
  ImGui::BeginChild("dista", {0, 0}, ImGuiChildFlags_AlwaysUseWindowPadding | ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoNav);
  ImGui::PopStyleVar();
  const std::string name = who.empty() ? last->who : who.back();
  if (navItem("bas", Ico::Link, ((who.empty() ? "Bağlıydı: " : "Dışarıdan bağlı: ") + name + (last ? "   " + last->command.substr(0, last->command.find('\n')).substr(0, 120) : "")).c_str(), g_outside, true, last ? g_outside ? "gizle" : "yaptıkları" : "")) g_outside = !g_outside;
  if (last && !last->done && button("Durdur", Look::Outline, Ico::Stop)) bridgeCancel();
  if (g_outside) {
    size_t n = 0;
    for (auto r = rows.rbegin(); r != rows.rend() && n < 8; ++r) {
      n++;
      const ImVec2 p = ImGui::GetCursorScreenPos();
      ImDrawList* d = ImGui::GetWindowDrawList();
      const float w = ImGui::GetContentRegionAvail().x;
      if (!r->done) spinner(d, {p.x + px(18), p.y + px(11)}, px(5), C.accent);
      else icon(d, r->ok ? Ico::Check : Ico::Warning, {p.x + px(18), p.y + px(11)}, 15, r->ok ? C.good : C.warn);
      textClip(d, {p.x + px(34), p.y + px(2)}, w - px(40), C.dim, r->command.substr(0, r->command.find('\n')), Face::Mono, 14);
      ImGui::Dummy({w, px(22)});
      tip((r->command + "\n\n" + r->text.substr(0, 700)).c_str());
    }
  }
  line();
  ImGui::EndChild();
}

void head() {
  const AiProgram* p = chosen();
  const bool trust = doc && std::count(cfg.trusted.begin(), cfg.trusted.end(), doc->img().sha256);
  pageHead("Asistan", trust ? "bu dosya için hep izinli" : "", [&] {
    if (!p) return ImGui::Dummy({1, 1});
    auto wide = [](const char* s) { return ui::width(s, Face::Text, 15.5f) + px(24) + px(24); };
    const std::string name = p->name + (cfg.aiModel.empty() ? "" : " · " + modelName().substr(0, 40));
    const float all = wide(name.c_str()) + (T.items.empty() ? 0 : wide("Yeni sohbet") + px(8));
    ImGui::SetCursorScreenPos({ImGui::GetWindowPos().x + ImGui::GetWindowSize().x - px(18) - all, ImGui::GetCursorScreenPos().y});
    if (!T.items.empty()) {
      if (button("Yeni sohbet", Look::Outline, Ico::Plus)) fresh();
      ImGui::SameLine();
    }
    if (button((name + "##ai").c_str(), Look::Outline, Ico::Down)) ImGui::OpenPopup("aimenu");
    if (!beginMenu("aimenu")) return;
    for (auto& q : g_found)
      if (ImGui::MenuItem(q.name.c_str(), nullptr, q.id == cfg.ai) && q.id != cfg.ai) connectTo(q);
    ImGui::Separator();
    modelItems(*p);
    if (hasEffort(*p) && ImGui::BeginMenu(("Düşünme: " + effortName() + "###dusunme").c_str())) {
      for (auto& [title, id] : kEfforts)
        if (ImGui::MenuItem(title, nullptr, cfg.aiEffort == id)) cfg.aiEffort = id, saveSettings();
      ImGui::EndMenu();
    }
    ImGui::Separator();
    if (ImGui::MenuItem("Giriş yap / hesap değiştir...") && !openLogin(*p)) toast("Giriş penceresi açılamadı", Ico::Warning);
    if (ImGui::MenuItem("Bağlantıyı değiştir...")) g_choose = true, look();
    if (ImGui::MenuItem("Bu dosya için verilen izni geri al", nullptr, false, trust)) bridgeRevoke(doc->img().sha256), toast("Artık yeniden sorulacak", Ico::Lock);
    endMenu();
  });
}

}  // namespace

void pumpAssistant() {
  if (g_models.run && !g_models.run->running()) {
    std::vector<std::string> v;
    g_models.error.clear();
    for (auto& e : g_models.run->take())
      if (e.kind == AiEvent::Error) g_models.error = e.text;
      else if (e.text.find('/') != e.text.npos && e.text.find(' ') == e.text.npos) v.push_back(cleanUtf8(e.text));
    if (g_models.error.empty()) g_models.names = std::move(v);
    g_models.run.reset();
  }
  if (g_join.run && !g_join.run->running()) {
    g_join.result = "Eklendi. OpenCode'u aç, modeli orada seç ve isteğini oraya yaz; örneğin: Neşter'de açık olan programı incele. Neşter açık kalsın: adlar ve yorumlar burada görünür, izinler burada sorulur.";
    for (auto& e : g_join.run->take())
      if (e.kind == AiEvent::Error) g_join.result = "Eklenemedi: " + e.text.substr(0, e.text.find('\n'));
    g_join.run.reset();
  }
  if (!T.run) return;
  const bool over = !T.run->running();  // önce: son olaylar da alınmış olsun
  for (auto& e : T.run->take()) {
    Item* last = T.items.empty() ? nullptr : T.items.back().get();
    auto call = [&]() -> Item* {
      for (size_t i = T.items.size(); i-- > T.first;)
        if (T.items[i]->kind == Item::Tool && T.items[i]->id == e.id) return T.items[i].get();
      return nullptr;
    };
    switch (e.kind) {
      case AiEvent::Session:
        if (!e.id.empty()) T.session = e.id;
        if (!e.text.empty()) T.model = e.text;
        break;
      case AiEvent::Text:
        if (!last || last->kind != Item::Text || last->done) last = &push(Item::Text, "", false);
        last->text += e.text, last->rich.set(last->text);
        break;
      case AiEvent::TextEnd:
        if (last && last->kind == Item::Text) last->done = true;
        break;
      case AiEvent::Tool:
        if (Item* i = call()) i->text = e.text;
        else push(Item::Tool, e.text, false).id = e.id;
        break;
      case AiEvent::Result:
        if (Item* i = call()) i->result = e.text, i->ok = e.ok, i->done = true, i->seconds = ImGui::GetTime() - i->at;
        break;
      case AiEvent::Usage: T.in += e.in, T.out += e.out, T.cached += e.cached; break;
      case AiEvent::Note: case AiEvent::Error: {  // "yeniden deneniyor 1/5, 2/5...": sonuncusu öncekinin yerine geçer
        const std::string s = e.text.size() > 700 ? e.text.substr(0, 700 - 1) + "..." : e.text;
        // Program hatayı bir de yanıt gibi yazmışsa iki kez görünmesin
        if (last && (last->kind == Item::Note || (e.kind == AiEvent::Error && last->kind == Item::Text && last->text == e.text))) last->text = cleanUtf8(s);
        else last = &push(Item::Note, cleanUtf8(s));
        if (e.kind == AiEvent::Error) last->kind = Item::Error;
        break;
      }
    }
  }
  if (!over) return;
  for (auto& i : T.items)
    if (!i->done) i->done = true, i->ok = i->kind != Item::Tool;
  if (T.stopped) push(Item::Note, "Durduruldu");
  else if (T.items.back()->kind == Item::User) push(Item::Error, "Yapay zekâ programı yanıt vermeden kapandı");
  T.run.reset();
  keepChat();
  if (here.page != Page::Assistant) T.unseen = true, toast(T.items.back()->kind == Item::Error ? "Asistan bir sorunla karşılaştı" : "Asistan yanıtladı", T.items.back()->kind == Item::Error ? Ico::Warning : Ico::Spark);
}

bool assistantBusy() { return T.run != nullptr; }
void assistantSend(const std::string& text) {
  if (!g_looked) look();
  send(text);
}
void askAssistant(u64 va) {
  const int f = doc->p().functionContaining(va);
  const std::string name = f < 0 ? doc->p().label(va) : funcTitle((u32)f), at = hex(va);
  std::string s = f < 0 ? at + (name.empty() || name == at ? "" : " (" + name + ")") : va == doc->fn((u32)f).va ? name + " (" + at + ")" : name + " içinde " + at;
  T.input += (T.input.empty() || T.input.back() == ' ' ? "" : " ") + s + " ne yapıyor?";
  T.focus = true;
  go(Page::Assistant);
}
std::string assistantBadge() { return bridgeAsk() ? "izin bekliyor" : T.run || (bridgeBusy() && scriptOver()) ? "çalışıyor" : T.unseen ? "yanıt" : ""; }
void assistantStop() {
  if (T.run) T.run->stop();
  T.run.reset(), g_models.run.reset(), g_join.run.reset();
}

void drawAssistant() {
  T.unseen = false;
  if (std::exchange(again, false)) {
    std::string s;
    for (auto& i : T.items)
      if (i->kind == Item::User) s = i->text;
    fresh(), T.input = s, T.focus = true;
  }
  if (!g_looked) look();
  head();
  outsideStrip();
  if (!chosen() || g_choose) return chooser();
  const ImVec2 z = ImGui::GetContentRegionAvail();
  const float w = std::min(px(860), z.x - px(48)) - px(52);
  const float box = std::clamp(messageHeight(T.input, w), px(40), px(200)) + px(6 + 34);
  thread({z.x, z.y - box - px(6)});
  gap(6);
  writeBox({z.x, box});
}

}  // namespace app
