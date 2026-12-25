// İkinci motor: Ghidra'nın C++ çözücüsünü (third_party/ghidra, Apache 2.0) Neşter'in analizine bağlar.
// Fonksiyon sınırları, imzalar, API ve yapı tipleri, metinler ve adlar bizim analizden gelir; motor bunları gerektikçe sorar.
// Bir çözücü örneği aynı anda tek fonksiyon işler, bu yüzden her iş parçacığına ayrı örnek verilir.
#include <windows.h>
#undef LoadImage  // Ghidra'nın sınıfının adı

#include <malloc.h>

#include <chrono>
#include <fstream>
#include <mutex>
#include <sstream>

#include "helpers.h"
#include "nester/engine.h"
#include "polish.h"

#include "flow.hh"
#include "funcdata.hh"
#include "inject_sleigh.hh"
#include "printc.hh"
#include "sleigh_arch.hh"

namespace gh = ghidra;

namespace nester {
namespace {

using gh::Address;
using gh::int4;
using gh::uint4;
using gh::uintb;

// ---------------------------------------------------------------- süre sınırı

thread_local std::chrono::steady_clock::time_point t_end;
thread_local const std::atomic<bool>* t_cancel = nullptr;
thread_local u32 t_tick = 0;

void check() {
  if (++t_tick & 255) return;
  if (t_cancel && *t_cancel) throw gh::LowlevelError("durduruldu");
  if (std::chrono::steady_clock::now() > t_end) throw gh::LowlevelError("süre sınırı aşıldı");
}

// ---------------------------------------------------------------- işlemci tanımları

std::string slurp(const std::wstring& path) {
  std::ifstream f(path.c_str(), std::ios::binary);
  std::ostringstream s;
  s << f.rdbuf();
  return s.str();
}

struct Language {
  gh::LanguageDescription d;
  std::wstring dir;
};

const std::vector<Language>& languages() {
  static const std::vector<Language> all = [] {
    std::vector<Language> r;
    gh::AttributeId::initialize();
    gh::ElementId::initialize();
    gh::CapabilityPoint::initializeAll();
    gh::ArchitectureCapability::sortCapabilities();
    gh::nesterCheck = check;
    const std::wstring root = moduleDir() + L"\\data\\islemci\\";
    WIN32_FIND_DATAW w, q;
    const HANDLE h = FindFirstFileW((root + L"*").c_str(), &w);
    if (h == INVALID_HANDLE_VALUE) return r;
    do {
      if (!(w.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || w.cFileName[0] == L'.') continue;
      const std::wstring dir = root + w.cFileName + L"\\";
      const HANDLE k = FindFirstFileW((dir + L"*.ldefs").c_str(), &q);
      if (k == INVALID_HANDLE_VALUE) continue;
      do {
        std::istringstream s(slurp(dir + q.cFileName));
        try {
          gh::XmlDecode x(nullptr);
          x.ingestStream(s);
          const uint4 el = x.openElement(gh::ELEM_LANGUAGE_DEFINITIONS);
          while (const uint4 sub = x.peekElement()) {
            if (sub == gh::ELEM_LANGUAGE) {
              r.emplace_back();
              r.back().d.decode(x), r.back().dir = dir;
            } else {
              x.openElement(), x.closeElementSkipping(sub);
            }
          }
          x.closeElement(el);
        } catch (gh::DecoderError&) {
        } catch (gh::LowlevelError&) {
        }
      } while (FindNextFileW(k, &q));
      FindClose(k);
    } while (FindNextFileW(h, &w));
    FindClose(h);
    return r;
  }();
  return all;
}

// ---------------------------------------------------------------- görüntü

class Loader : public gh::LoadImage {
  const Image& I_;

 public:
  gh::AddrSpace* space = nullptr;
  explicit Loader(const Image& i) : gh::LoadImage(i.name), I_(i) {}
  void loadFill(gh::uint1* p, int4 n, const Address& a) override {
    const u64 va = a.getOffset();
    const size_t k = a.getSpace() == space ? std::min((size_t)n, I_.available(va)) : 0;
    if (!k) throw gh::DataUnavailError("adres dosyada yok");
    memcpy(p, I_.at(va, k), k);
    memset(p + k, 0, (size_t)n - k);
  }
  void getReadonly(gh::RangeList& l) const override {
    for (auto& s : I_.sections)
      if (!s.write() && s.vsize) l.insertRange(space, I_.base + s.rva, I_.base + s.rva + s.vsize - 1);
  }
  std::string getArchType() const override { return "nester"; }
  void adjustVma(long) override {}
};

// ---------------------------------------------------------------- uyarılar Türkçe

class Comments : public gh::CommentDatabaseInternal {
  static std::string translate(const std::string& s) {
    static const std::pair<const char*, const char*> t[] = {
        {"Subroutine does not return", "bu çağrıdan dönülmez"},
        {"Does not return", "bu çağrıdan dönülmez"},
        {"Control flow encountered bad instruction data", "akış geçersiz komutlara giriyor"},
        {"Control flow encountered unimplemented instructions", "tanımı eksik komutlar var"},
        {"Control flow ignored unimplemented instructions", "tanımı eksik komutlar atlandı"},
        {"Unimplemented instruction - Truncating control flow here", "komutun tanımı eksik, akış burada kesildi"},
        {"Bad instruction - Truncating control flow here", "geçersiz komut, akış burada kesildi"},
        {"Could not recover jumptable at", "atlama tablosu çözülemedi:"},
        {"Too many branches", ""},
        {"Treating indirect jump as call", "dolaylı atlama çağrı sayıldı"},
        {"Treating indirect jump as return", "dolaylı atlama dönüş sayıldı"},
        {"Function flows out of bounds", "akış fonksiyonun dışına çıkıyor"},
        {"Removing unreachable block", "ulaşılamayan blok çıkarıldı"},
        {"Do nothing block with infinite loop", "boş sonsuz döngü"},
        {"Could not reconcile some variable overlaps", "bazı değişkenler üst üste biniyor"},
        {"Type propagation algorithm not settling", "tipler tam oturmadı"},
        {"Exceeded maximum allowable instructions: Some flow is truncated", "çok uzun, akışın bir bölümü kesildi"},
        {"Too many instructions -- Truncating flow here", "çok uzun, akış burada kesildi"},
        {"Call to offcut address within same function", "aynı fonksiyonun içine çağrı"},
        {"Switch with 1 destination removed at", "tek hedefli switch çıkarıldı:"},
        {"Bad switch case", "switch durumu çözülemedi"},
        {"Could not find normalized switch variable to match jumptable", "switch değişkeni bulunamadı"},
        {"This code block may not be properly labeled as switch case", "bu blok switch durumu olmayabilir"},
        {"Sanity check requires truncation of jumptable", "atlama tablosu kısaltıldı"},
        {"Store size is inaccurate", "yazılan boy kesin değil"},
        {"Load size is inaccurate", "okunan boy kesin değil"},
        {"Exceeded maximum restarts with more pending", "çözüm tam oturmadı"},
    };
    std::string r = s;
    for (const char* p : {"WARNING: ", "WARNING (jumptable): "})
      if (r.starts_with(p)) r.erase(0, strlen(p));
    for (auto& [a, b] : t)
      if (const size_t k = r.find(a); k != r.npos) r.replace(k, strlen(a), b);
    while (!r.empty() && (r.back() == ' ' || r.back() == '.')) r.pop_back();
    return r;
  }
  static bool noise(const std::string& s) {
    for (const char* p : {"Globals starting with '_'", "This function may have set the stack pointer", "Unable to track spacebase fully", "replaced with injection", "Inlined function", "This is an inlined function"})
      if (s.find(p) != s.npos) return true;
    return false;
  }

 public:
  void addComment(uint4 tp, const Address& f, const Address& a, const std::string& t) override {
    if (!noise(t)) gh::CommentDatabaseInternal::addComment(tp, f, a, translate(t));
  }
  bool addCommentNoDuplicate(uint4 tp, const Address& f, const Address& a, const std::string& t) override {
    return !noise(t) && gh::CommentDatabaseInternal::addCommentNoDuplicate(tp, f, a, translate(t));
  }
};

// ---------------------------------------------------------------- tipler

class Arch;

class TypeMap {
  gh::TypeFactory* T_ = nullptr;
  bool x64_ = true;
  std::unordered_map<std::string, gh::TypeStruct*> done_;

  gh::Datatype* named(gh::Datatype* t, const std::string& n) {
    static const std::unordered_set<std::string> plain = {"int", "unsigned int", "unsigned", "long", "short", "signed", "__int64", "unsigned __int64", "long long", "unsigned long long",
                                                          "unsigned long", "unsigned short", "unsigned char", "signed char", "char", "wchar_t", "INT", "CHAR", "WCHAR", "bool", "float", "double", "size_t"};
    if (n.empty() || plain.count(n) || n.find_first_of("*[(<: ") != n.npos) return t;
    if (gh::Datatype* k = T_->findByName(n)) return k->getSize() == t->getSize() ? k : t;
    return T_->getTypedef(t, n, 0, 0);
  }

 public:
  void begin(gh::TypeFactory* t, bool x64) { T_ = t, x64_ = x64, done_.clear(); }

  gh::Datatype* unknown(int size) { return size == 1 || size == 2 || size == 4 || size == 8 || size == 16 ? T_->getBase(size, gh::TYPE_UNKNOWN) : (gh::Datatype*)T_->getTypeArray(size, T_->getBase(1, gh::TYPE_UNKNOWN)); }
  gh::Datatype* pointer(gh::Datatype* to) { return T_->getTypePointer(x64_ ? 8 : 4, to, 1); }

  // Windows yapısı, alanlarıyla
  gh::TypeStruct* structure(const ApiStruct& s, const std::string& name) {
    auto& slot = done_[name];
    if (slot) return slot;
    const int w = x64_ ? 0 : 1;
    gh::TypeStruct* t = T_->getTypeStruct(name);
    slot = t;
    if (!t->isIncomplete() || !s.size[w]) return t;
    std::vector<gh::TypeField> f;
    int4 at = 0;
    std::vector<const ApiField*> v;
    for (auto& q : s.f)
      if (q.off[w] >= 0 && q.size[w]) v.push_back(&q);
    std::stable_sort(v.begin(), v.end(), [&](const ApiField* a, const ApiField* b) { return a->off[w] < b->off[w]; });
    for (const ApiField* q : v) {
      if (q->off[w] < at || (u32)q->off[w] + q->size[w] > s.size[w]) continue;  // birleşimin öteki üyeleri
      gh::Datatype* e = nullptr;
      const int z = (int)q->size[w];
      if (q->code == "z") {
        const ApiStruct* k = findStruct(q->type);
        e = k && k->size[w] && k->name != s.name ? (gh::Datatype*)structure(*k, k->name) : nullptr;
        if (e && e->getSize() != z) e = e->getSize() > 0 && z % e->getSize() == 0 ? T_->getTypeArray(z / e->getSize(), e) : nullptr;
      } else {
        e = of(q->code, q->type, 0);
        if (q->array && e->getSize() > 0 && z % e->getSize() == 0) e = T_->getTypeArray(z / e->getSize(), e);
      }
      if (!e || e->getSize() != z) e = unknown(z);
      f.emplace_back((int4)f.size(), q->off[w], q->name, e);
      at = q->off[w] + z;
    }
    if (f.empty()) f.emplace_back(0, 0, "bayt", unknown((int)s.size[w]));
    static const std::vector<gh::TypeBitField> none;
    T_->setFields(f, none, t, (int4)s.size[w], 1, 0);
    return t;
  }
  // Bizim tip kodumuz (api.h) -> Ghidra tipi. size: kod boşsa bilinen boy
  gh::Datatype* of(const std::string& code, const std::string& name, int size) {
    if (code.empty()) return size ? unknown(size) : (gh::Datatype*)T_->getTypeVoid();
    const int z = ApiParam::sizeOfCode(code, x64_);
    switch (code[0]) {
      case 'v': return T_->getTypeVoid();
      case 'i': return named(T_->getBase(z, gh::TYPE_INT), name);
      case 'u': return named(T_->getBase(z, gh::TYPE_UINT), name);
      case 'c': return T_->getTypeChar(1);
      case 'w': return T_->getTypeChar(2);
      case 'b': return z == 1 ? T_->getBase(1, gh::TYPE_BOOL) : named(T_->getBase(z, gh::TYPE_INT), name.empty() ? "BOOL" : name);
      case 'f': return T_->getBase(z, gh::TYPE_FLOAT);
      case 'h': return named(pointer(T_->getTypeVoid()), name.empty() ? "HANDLE" : name);
      case 'z': {
        const ApiStruct* s = findStruct(name);
        return s && (int)s->size[x64_ ? 0 : 1] == z ? (gh::Datatype*)structure(*s, structName(name)) : unknown(std::max(z, 1));
      }
      case 'p': {
        if (code == "pv") return pointer(T_->getTypeVoid());
        if (code == "pf") return pointer(T_->getTypeCode());
        if (code == "pz") {
          if (name.find('@') != name.npos) return pointer(T_->getTypeVoid());
          if (const ApiStruct* s = findStruct(name)) return pointer(structure(*s, structName(name)));
          std::string n = name;
          while (!n.empty() && (n.back() == '*' || n.back() == ' ')) n.pop_back();
          if (n.starts_with("const ")) n.erase(0, 6);
          if (n.empty() || n == name) return pointer(T_->getTypeVoid());
          return pointer(T_->getTypeStruct(n));  // sınıf: alanları bilinmiyor
        }
        std::string n = name;
        if (!n.empty() && n.back() == '*') n.pop_back();
        else n.clear();
        while (!n.empty() && n.back() == ' ') n.pop_back();
        if (n.starts_with("const ")) n.erase(0, 6);
        return pointer(of(code.substr(1), n, 0));
      }
      default: return unknown(std::max(size, 1));
    }
  }
};

// ---------------------------------------------------------------- simgeler: sorulunca bizim analizden getirilir

class Globals : public gh::Scope {
  Arch* A_;
  gh::ScopeInternal* cache_;
  mutable gh::RangeList holes_;
  gh::partmap<Address, uint4> flags0_;
  mutable bool dirty_ = false;

  gh::Symbol* ask(const Address& a) const;
  gh::Symbol* function(const Address& a, const std::string& name, const Signature& g, Helper h) const;
  bool within(const Address& a) const { return cache_->findContainer(a, 1, Address()) != nullptr; }
  [[noreturn]] static void no(const char* w) { throw gh::LowlevelError(std::string("desteklenmiyor: ") + w); }

 public:
  explicit Globals(Arch* a);
  ~Globals() override { delete cache_; }
  void lock();
  void clear() override;

  gh::MapEntry* findAddr(const Address& a, const Address& u) const override {
    if (gh::MapEntry* e = cache_->findAddr(a, u)) return e;
    if (within(a)) return nullptr;
    gh::Symbol* s = ask(a);
    gh::MapEntry* e = s ? s->getMapEntry(a) : nullptr;
    return e && e->getAddr() == a ? e : nullptr;
  }
  gh::MapEntry* findContainer(const Address& a, int4 n, const Address& u) const override {
    gh::MapEntry* e = cache_->findClosestFit(a, n, u);
    if (!e)
      if (gh::Symbol* s = ask(a)) e = s->getMapEntry(a);
    return e && e->getAddr().getOffset() + (uintb)e->getSize() - 1 >= a.getOffset() + (uintb)n - 1 ? e : nullptr;
  }
  gh::Funcdata* findFunction(const Address& a) const override {
    if (gh::Funcdata* f = cache_->findFunction(a)) return f;
    if (within(a)) return nullptr;
    auto* s = dynamic_cast<gh::FunctionSymbol*>(ask(a));
    return s ? s->getFunction() : nullptr;
  }
  gh::ExternRefSymbol* findExternalRef(const Address& a) const override {
    if (gh::ExternRefSymbol* s = cache_->findExternalRef(a)) return s;
    return within(a) ? nullptr : dynamic_cast<gh::ExternRefSymbol*>(ask(a));
  }
  gh::LabSymbol* findCodeLabel(const Address& a) const override { return cache_->findCodeLabel(a); }
  gh::Funcdata* resolveExternalRefFunction(gh::ExternRefSymbol* s) const override { return findFunction(s->getRefAddr()); }
  gh::MapEntry* findSymbolBefore(const Address&, const Address&) const override { return nullptr; }
  gh::MapEntry* findSymbolAfter(const Address&, const Address&) const override { return nullptr; }
  gh::MapEntry* addSymbol(const std::string& n, gh::Datatype* t, const Address& a, const Address& u) override { return cache_->addSymbol(n, t, a, u); }
  std::string buildVariableName(const Address& a, const Address& pc, gh::Datatype* t, int4& i, uint4 fl) const override;
  std::string buildUndefinedName() const override { return cache_->buildUndefinedName(); }
  void setAttribute(gh::Symbol* s, uint4 v) override { cache_->setAttribute(s, v); }
  void clearAttribute(gh::Symbol* s, uint4 v) override { cache_->clearAttribute(s, v); }
  void setDisplayFormat(gh::Symbol* s, uint4 v) override { cache_->setDisplayFormat(s, v); }
  void adjustCaches() override { cache_->adjustCaches(); }

  gh::Scope* buildSubScope(gh::uint8 id, const std::string& n) override;
  void addSymbolInternal(gh::Symbol*) override { no("addSymbolInternal"); }
  void addMapInternal(gh::Symbol*, gh::MapEntry*) override { no("addMapInternal"); }
  void addDynamicMapInternal(gh::Symbol*, gh::DynamicEntry*) override { no("addDynamicMapInternal"); }
  gh::MapEntry* findClosestFit(const Address&, int4, const Address&) const override { no("findClosestFit"); }
  gh::MapEntry* findOverlap(const Address&, int4) const override { no("findOverlap"); }
  void findByName(const std::string&, std::vector<gh::Symbol*>&) const override {}
  bool isNameUsed(const std::string&, const gh::Scope*) const override { return false; }
  gh::MapIterator begin() const override { return cache_->begin(); }
  gh::MapIterator end() const override { return cache_->end(); }
  std::list<gh::DynamicEntry*>::const_iterator beginDynamic() const override { return ((const gh::ScopeInternal*)cache_)->beginDynamic(); }
  std::list<gh::DynamicEntry*>::const_iterator endDynamic() const override { return ((const gh::ScopeInternal*)cache_)->endDynamic(); }
  std::list<gh::DynamicEntry*>::iterator beginDynamic() override { return cache_->beginDynamic(); }
  std::list<gh::DynamicEntry*>::iterator endDynamic() override { return cache_->endDynamic(); }
  void clearCategory(int4) override {}
  void clearUnlockedCategory(int4) override {}
  void clearUnlocked() override {}
  void removeSymbolMappings(gh::Symbol* s) override { cache_->removeSymbolMappings(s); }
  void removeSymbol(gh::Symbol* s) override { cache_->removeSymbol(s); }
  void renameSymbol(gh::Symbol* s, const std::string& n) override { cache_->renameSymbol(s, n); }
  void retypeSymbol(gh::Symbol* s, gh::Datatype* t) override { cache_->retypeSymbol(s, t); }
  std::string makeNameUnique(const std::string& n) const override { return n; }
  void encode(gh::Encoder&) const override { no("encode"); }
  void decode(gh::Decoder&) override { no("decode"); }
  void printEntries(std::ostream&) const override {}
  int4 getCategorySize(int4) const override { return 0; }
  gh::Symbol* getCategorySymbol(int4, int4) const override { return nullptr; }
  void setCategory(gh::Symbol*, int4, int4) override {}
};

// ---------------------------------------------------------------- mimari

struct Source {
  const Program& P;
  const Signatures& S;
  const ClassMap* C;
  const Language& lang;
  std::string compiler;  // cspec kimliği
};

class Arch : public gh::SleighArchitecture {
  std::ostringstream log_;
  Loader* load_ = nullptr;

 public:
  const Source& src;
  gh::Sleigh* sla = nullptr;  // taban sınıf silmez; örnek yok edildikten sonra Slot siler
  gh::AddrSpace* ram = nullptr;
  Globals* globals = nullptr;
  TypeMap types2;
  u64 external = 0;  // içe aktarılan fonksiyonlara verilen yapay adreslerin başı

  explicit Arch(const Source& s) : gh::SleighArchitecture(s.P.img->name, s.lang.d.getId() + ":" + s.compiler, &log_), src(s) {}

  // Yeni fonksiyondan önce: önceki fonksiyondan kalan simge, tip ve yorumlar atılır
  void fresh() {
    globals->clear();  // önce simgeler: fonksiyonlar kendi kapsamlarını siler
    symboltab->deleteSubScopes(globals);
    types->clearNoncore();
    commentdb->clear();
    stringManager->clear();
    cpool->clear();
    types2.begin(types, src.P.img->x64);
  }
  void ready() {
    ram = getDefaultCodeSpace();
    external = (src.P.img->end() + 0xFFFFF) & ~0xFFFFull;
    types2.begin(types, src.P.img->x64);
    globals->lock();
  }

 protected:
  void buildLoader(gh::DocumentStorage&) override { loader = load_ = new Loader(*src.P.img); }
  void resolveArchitecture() override { archid = getTarget(); }
  void buildSpecFile(gh::DocumentStorage& st) override {
    auto parse = [&](const std::string& text) {
      std::istringstream s(text);
      st.registerTag(st.parseDocument(s)->getRoot());
    };
    parse(slurp(src.lang.dir + toWide(src.lang.d.getProcessorSpec())));
    parse(slurp(src.lang.dir + toWide(src.lang.d.getCompiler(src.compiler).getSpec())));
    parse("<sleigh>" + toUtf8(src.lang.dir) + src.lang.d.getSlaFile() + "</sleigh>");
  }
  gh::Translate* buildTranslator(gh::DocumentStorage&) override { return sla = new gh::Sleigh(loader, context); }
  void modifySpaces(gh::Translate* t) override {
    for (int4 i = 0; i < src.lang.d.numTruncations(); i++) t->truncateSpace(src.lang.d.getTruncation(i));
  }
  gh::Scope* buildDatabase(gh::DocumentStorage&) override {
    symboltab = new gh::Database(this, false);
    globals = new Globals(this);
    symboltab->attachScope(globals, nullptr);
    return globals;
  }
  void buildCommentDB(gh::DocumentStorage&) override { commentdb = new Comments(); }
  void buildSymbols(gh::DocumentStorage&) override {}
  void postSpecFile() override {
    Architecture::postSpecFile();
    load_->space = getDefaultCodeSpace();
  }
  void buildCoreTypes(gh::DocumentStorage&) override {
    auto add = [&](const char* n, int4 z, gh::type_metatype m, bool ch = false) { types->setCoreType(n, z, m, ch); };
    add("void", 1, gh::TYPE_VOID), add("bool", 1, gh::TYPE_BOOL);
    add("uint8_t", 1, gh::TYPE_UINT), add("uint16_t", 2, gh::TYPE_UINT), add("uint32_t", 4, gh::TYPE_UINT), add("uint64_t", 8, gh::TYPE_UINT);
    add("int8_t", 1, gh::TYPE_INT), add("int16_t", 2, gh::TYPE_INT), add("int", 4, gh::TYPE_INT), add("int64_t", 8, gh::TYPE_INT);
    add("float", 4, gh::TYPE_FLOAT), add("double", 8, gh::TYPE_FLOAT), add("float10", 10, gh::TYPE_FLOAT), add("float16", 16, gh::TYPE_FLOAT);
    add("undefined", 1, gh::TYPE_UNKNOWN), add("undefined2", 2, gh::TYPE_UNKNOWN), add("undefined4", 4, gh::TYPE_UNKNOWN), add("undefined8", 8, gh::TYPE_UNKNOWN);
    add("code", 1, gh::TYPE_CODE), add("char", 1, gh::TYPE_INT, true), add("wchar_t", 2, gh::TYPE_INT, true), add("char32_t", 4, gh::TYPE_INT, true);
    types->cacheCoreTypes();
  }
};

Globals::Globals(Arch* a) : gh::Scope(0, "", a, this), A_(a) { cache_ = new gh::ScopeInternal(0, "", a, this); }
void Globals::lock() { flags0_ = A_->symboltab->getProperties(), dirty_ = false; }
void Globals::clear() {
  cache_->clear();
  holes_.clear();
  if (dirty_) A_->symboltab->setProperties(flags0_), dirty_ = false;
}
gh::Scope* Globals::buildSubScope(gh::uint8 id, const std::string& n) { return new gh::ScopeInternal(id, n, A_); }

std::string Globals::buildVariableName(const Address& a, const Address& pc, gh::Datatype* t, int4& i, uint4 fl) const {
  if ((fl & gh::Varnode::persist) && a.getSpace() == A_->ram)
    if (const std::string s = A_->src.P.label(a.getOffset()); !s.empty() && s[0] != '"' && !s.starts_with("L\"")) return s;
  return cache_->buildVariableName(a, pc, t, i, fl);
}

// İmza: kesin bilinen de, bizim program çapında çıkardığımız da verilir. Tipi bilinmeyen parametrenin yalnız boyu kilitlenir.
gh::Symbol* Globals::function(const Address& a, const std::string& name, const Signature& g, Helper h) const {
  gh::FunctionSymbol* s = cache_->addFunction(a, name);
  gh::FuncProto& p = s->getFunction()->getFuncProto();
  if (g.noreturn) p.setNoReturn(true);
  const char* fix = h == Helper::Chkstk ? "alloca_probe" : h == Helper::GuardDispatch ? "guard_dispatch_icall" : h == Helper::Nop ? "security_check_cookie" : nullptr;
  if (fix)
    if (const int4 id = A_->pcodeinjectlib->getPayloadId(gh::InjectPayload::CALLFIXUP_TYPE, fix); id >= 0) return p.setInject(id, A_->pcodeinjectlib->getPayload(id)), s;
  if (g.guessed || g.conv == 'u' || g.inXmm) return s;
  const char* model = g.conv == 'x' ? "__fastcall" : g.conv == 's' ? "__stdcall" : g.conv == 't' ? "__thiscall" : g.conv == 'f' ? "__fastcall" : "__cdecl";
  if (!A_->hasModel(model)) return s;
  gh::PrototypePieces q;
  q.model = A_->getModel(model), q.name = name, q.firstVarArgSlot = -1;
  q.outtype = g.retSize ? g.retCode.empty() && g.retFloat ? A_->types2.of(g.retSize == 4 ? "f4" : "f8", "", 0) : A_->types2.of(g.retCode, g.retType, g.retSize) : A_->types2.of("v", "", 0);
  if (g.retSize && q.outtype->getSize() != g.retSize) q.outtype = A_->types2.unknown(g.retSize);
  for (auto& x : g.params) {
    gh::Datatype* t = x.code.empty() && x.isFloat ? A_->types2.of(x.size == 4 ? "f4" : "f8", "", 0) : A_->types2.of(x.code, x.type, x.size);
    if (t->getSize() != x.size) t = A_->types2.unknown(x.size);
    q.intypes.push_back(t), q.innames.push_back(x.name);
  }
  if (g.varargs) q.firstVarArgSlot = (int4)q.intypes.size();
  p.setPieces(q);
  return s;
}

gh::Symbol* Globals::ask(const Address& a) const {
  if (a.getSpace() != A_->ram || holes_.inRange(a, 1)) return nullptr;
  const Program& P = A_->src.P;
  const Image& I = *P.img;
  const u64 va = a.getOffset();
  auto name = [&](const Import& i) { return demangle(i.name); };
  if (va >= A_->external && va < A_->external + I.imports.size() * 16 && !(va & 15)) {
    const u32 k = (u32)((va - A_->external) / 16);
    return function(a, name(I.imports[k]), A_->src.S.forImport(k), Helper::None);
  }
  if (const int k = P.importIndex(va); k >= 0) return cache_->addExternalRef(a, Address(A_->ram, A_->external + (u64)k * 16), name(I.imports[(size_t)k]));
  if (const int k = P.functionIndex(va); k >= 0) {
    const Function& f = P.funcs[(size_t)k];
    if (f.thunkImport >= 0) return function(a, name(I.imports[(size_t)f.thunkImport]), A_->src.S.forImport((u32)f.thunkImport), Helper::None);
    Signature g = A_->src.S.of(va);
    g.noreturn |= f.noreturn;
    return function(a, P.functionName(f), g, (Helper)f.helper);
  }
  if (const StringItem* t = P.stringAt(va)) {
    const Section* s = I.sectionAt(va);
    const auto refs = P.xrefsTo(va);
    if (s && (!s->write() || std::none_of(refs.begin(), refs.end(), [](const Xref& x) { return x.kind == XrefKind::Write; }))) {
      const int z = t->wide ? 2 : 1;
      gh::MapEntry* e = cache_->addSymbol(std::format("s_{:X}", va), A_->types->getTypeArray((int4)t->bytes / z + 1, A_->types->getTypeChar(z)), a, Address());
      cache_->setAttribute(e->getSymbol(), gh::Varnode::readonly | gh::Varnode::typelock | gh::Varnode::namelock);
      if (s->write()) A_->symboltab->setPropertyRange(gh::Varnode::readonly, gh::Range(A_->ram, va, va + t->bytes + (u32)z - 1)), dirty_ = true;
      return e->getSymbol();
    }
  }
  // Veri: koddan başvurulan yerlere ad verilir; boyu, orayı doğrudan okuyup yazan komutlardan anlaşılır
  const auto refs = P.xrefsTo(va);
  if (!refs.empty() && !I.isCode(va) && I.contains(va)) {
    int z = 0;
    for (size_t i = 0; i < refs.size() && i < 16; i++) {
      if (refs[i].kind != XrefKind::Read && refs[i].kind != XrefKind::Write) continue;
      x86::Insn in;
      if (P.decode(refs[i].from, in))
        for (int k = 0; k < in.nops; k++)
          if (in.op[k].absMem() && (u64)in.op[k].imm == va) z = std::max(z, (int)in.op[k].size);
    }
    const auto next = std::upper_bound(P.xrefs.begin(), P.xrefs.end(), va, [](u64 v, const Xref& x) { return v < x.to; });
    const u64 gap = std::min(next == P.xrefs.end() ? ~0ull : next->to - va, I.end() - va);
    if (z != 1 && z != 2 && z != 4 && z != 8 && z != 16) z = 1;
    while ((u64)z > gap) z /= 2;
    std::string n = P.label(va);
    if (n.empty() || n[0] == '"' || n[0] == 'L') n = std::format("data_{:X}", va);
    gh::MapEntry* e = cache_->addSymbol(n, A_->types2.unknown(std::max(z, 1)), a, Address());
    const Section* s = I.sectionAt(va);
    cache_->setAttribute(e->getSymbol(), gh::Varnode::namelock | (s && !s->write() ? gh::Varnode::readonly : 0));
    return e->getSymbol();
  }
  holes_.insertRange(A_->ram, va, va);
  return nullptr;
}

// ---------------------------------------------------------------- C metni, bizim parçalarımızla

class Writer : public gh::Emit {
  const Source& S_;
  const Arch& A_;
  std::vector<CodeLine>& out_;
  CodeLine cur_;
  bool open_ = false;
  std::unordered_map<std::string, std::pair<std::string, int>> vars_;  // motorun adı -> bizim ad, numara
  std::unordered_set<std::string> taken_;
  int next_ = 0;
  std::ostream* os_ = nullptr;

  bool star_ = false;  // son yazılan, tipe bitişik yıldız
  void put(const std::string& t, Tok k, u64 ref = 0, int var = -1, u64 at = 0) {
    if (t.empty()) return;
    open_ = true;
    std::string& s = cur_.text;
    if (k != Tok::Comment) {
      if (t[0] == '*' && t.find_first_not_of('*') == t.npos && !cur_.tokens.empty()) {  // "char *p" -> "char* p"
        const CodeToken& y = cur_.tokens.back();
        const size_t e = s.find_last_not_of(' ') + 1;
        if (star_ || (y.kind == Tok::Type && y.pos + y.len == e)) {
          s.resize(e);
          s += t, star_ = true;
          return;
        }
      }
      if (star_ && t.find_first_not_of(' ') == t.npos) return;
      if (star_ && (k == Tok::Var || k == Tok::Func || k == Tok::Global)) s += ' ';
      if (!s.empty() && s.back() == ',' && t[0] != ' ') s += ' ';
      if (t[0] == '[' && !s.empty() && s.back() == ' ') s.pop_back();
      star_ = false;
    }
    if (k != Tok::Text) {
      if (k == Tok::Comment && !cur_.tokens.empty() && cur_.tokens.back().kind == Tok::Comment) {  // sözcükler tek parça
        cur_.text += t;
        cur_.tokens.back().len = (u32)cur_.text.size() - cur_.tokens.back().pos;
        return;
      }
      CodeToken c;
      c.pos = (u32)cur_.text.size(), c.len = (u32)t.size(), c.kind = k, c.ref = ref, c.var = var, c.at = at;
      cur_.tokens.push_back(c);
    }
    cur_.text += t;
  }
  void line(int4 ind) {
    flushLine();
    cur_.text.assign((size_t)std::max(ind, 0), ' ');
    open_ = true, star_ = false;
  }
  void at(const gh::PcodeOp* op) {
    if (op && !cur_.va && op->getAddr().getSpace() == A_.ram) cur_.va = op->getAddr().getOffset();
  }
  u64 where(const gh::PcodeOp* op) const { return op && op->getAddr().getSpace() == A_.ram ? op->getAddr().getOffset() : 0; }
  // param_1 -> a1, iVar3 -> v3, local_28 -> v4; API'den gelen adlar kalır
  std::pair<std::string, int> variable(const std::string& n) {
    if (auto it = vars_.find(n); it != vars_.end()) return it->second;
    auto digits = [](std::string_view s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return isdigit((u8)c); }); };
    auto hex = [](std::string_view s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return isxdigit((u8)c); }); };
    std::string s = n;
    const size_t v = n.rfind("Var");
    const size_t st = n.rfind("Stack_");
    if (n.starts_with("param_") && digits(std::string_view(n).substr(6))) s = "a" + n.substr(6);
    else if ((v != n.npos && digits(std::string_view(n).substr(v + 3))) || (n.starts_with("local_") && hex(std::string_view(n).substr(6))) || (st != n.npos && hex(std::string_view(n).substr(st + 6)))) s.clear();
    else if (n.starts_with("in_") || n.starts_with("unaff_") || n.starts_with("extraout_"))
      for (char& c : s) c = (char)tolower((u8)c);
    while (s.empty() || taken_.count(s)) s = s.empty() || (s[0] == 'v' && digits(std::string_view(s).substr(1))) ? std::format("v{}", ++next_) : s + "_";
    taken_.insert(s);
    return vars_[n] = {s, (int)vars_.size()};
  }
  static std::string typeName(const std::string& n) {
    static const std::unordered_map<std::string, const char*> m = {{"undefined", "uint8_t"}, {"undefined1", "uint8_t"}, {"undefined2", "uint16_t"}, {"undefined4", "uint32_t"}, {"undefined8", "uint64_t"}};
    auto it = m.find(n);
    return it == m.end() ? n : it->second;
  }
  static std::string upperHex(std::string s) {
    if (s.size() > 2 && (s.starts_with("0x") || s.starts_with("-0x")))
      for (size_t i = s.find('x') + 1; i < s.size() && isxdigit((u8)s[i]); i++) s[i] = (char)toupper((u8)s[i]);
    return s;
  }
  static Tok plain(syntax_highlight h) { return h == keyword_color ? Tok::Keyword : h == comment_color ? Tok::Comment : h == type_color ? Tok::Type : h == const_color ? Tok::Number : Tok::Text; }

 public:
  Writer(const Source& s, const Arch& a, std::vector<CodeLine>& out) : S_(s), A_(a), out_(out) {}
  void flushLine() {
    if (open_) {
      while (!cur_.text.empty() && cur_.text.back() == ' ') cur_.text.pop_back();
      out_.push_back(std::move(cur_));
    }
    cur_ = {}, open_ = false;
  }
  int4 beginDocument() override { return 0; }
  void endDocument(int4) override {}
  int4 beginFunction(const gh::Funcdata*) override { return 0; }
  void endFunction(int4) override {}
  int4 beginBlock(const gh::FlowBlock*) override { return 0; }
  void endBlock(int4) override {}
  void tagLine() override { line(indentlevel); }
  void tagLine(int4 n) override { line(n); }
  int4 beginReturnType(const gh::Varnode*) override { return 0; }
  void endReturnType(int4) override {}
  int4 beginVarDecl(const gh::Symbol*) override { return 0; }
  void endVarDecl(int4) override {}
  int4 beginStatement(const gh::PcodeOp* op) override { return at(op), 0; }
  void endStatement(int4) override {}
  int4 beginFuncProto() override { return 0; }
  void endFuncProto(int4) override {}
  void tagVariable(const std::string& n, syntax_highlight h, const gh::Varnode* v, const gh::PcodeOp* op) override {
    at(op);
    if (h == const_color) {
      const bool text = n.find('"') != n.npos;
      return put(upperHex(n), text ? Tok::String : isdigit((u8)n[0]) || n[0] == '-' ? Tok::Number : Tok::Keyword, v && v->isConstant() ? v->getOffset() : 0);
    }
    if (h == global_color) {
      u64 va = 0;
      if (v && v->getSpace() == A_.ram) va = v->getOffset();
      else if (v && v->isConstant()) va = v->getOffset();
      if (!va) S_.P.find(n, va);
      return put(n, Tok::Global, va);
    }
    const auto [s, id] = variable(n);
    put(s, Tok::Var, 0, id);
  }
  void tagOp(const std::string& n, syntax_highlight h, const gh::PcodeOp* op) override { at(op), put(n, plain(h)); }
  void tagFuncName(const std::string& n, syntax_highlight, const gh::Funcdata* fd, const gh::PcodeOp* op) override {
    at(op);
    u64 va = fd ? fd->getAddress().getOffset() : 0;
    if (!va && op && op->code() == gh::CPUI_CALL && op->getIn(0)->getSpace()->getType() == gh::IPTR_FSPEC) va = gh::FuncCallSpecs::getFspecFromConst(op->getIn(0)->getAddr())->getEntryAddress().getOffset();
    const auto& im = S_.P.img->imports;
    if (va >= A_.external && va < A_.external + im.size() * 16) va = im[(size_t)(va - A_.external) / 16].iat;
    if (!va) S_.P.find(n, va);
    put(n, Tok::Func, va, -1, where(op));
  }
  void tagType(const std::string& n, syntax_highlight, const gh::Datatype*) override { put(typeName(n), Tok::Type); }
  void tagField(const std::string& n, syntax_highlight, const gh::Datatype*, int4, const gh::PcodeOp* op) override { at(op), put(n, Tok::Field); }
  void tagBitField(const std::string& n, syntax_highlight, const gh::Datatype*, int4, const gh::PcodeOp* op) override { at(op), put(n, Tok::Field); }
  void tagComment(const std::string& n, syntax_highlight, const gh::AddrSpace*, uintb) override { put(n, Tok::Comment); }
  void tagLabel(const std::string& n, syntax_highlight, const gh::AddrSpace*, uintb off) override { put(n.starts_with("code_") ? std::format("loc_{:X}", off) : n, Tok::Label, off); }
  void tagCaseLabel(const std::string& n, syntax_highlight, const gh::PcodeOp* op, uintb v) override { at(op), put(upperHex(n), Tok::Number, v); }
  void print(const std::string& t, syntax_highlight h = no_color) override {
    const bool blank = t.find_first_not_of(' ') == t.npos, inComment = !cur_.tokens.empty() && cur_.tokens.back().kind == Tok::Comment && cur_.tokens.back().pos + cur_.tokens.back().len == cur_.text.size();
    put(t, blank ? (inComment ? Tok::Comment : Tok::Text) : plain(h));
  }
  int4 openParen(const std::string& p, int4 id = 0) override { return put(p, Tok::Text), parenlevel++, id; }
  void closeParen(const std::string& p, int4) override { put(p, Tok::Text), parenlevel--; }
  void setOutputStream(std::ostream* s) override { os_ = s; }
  std::ostream* getOutputStream() const override { return os_; }
  bool emitsMarkup() const override { return true; }
};

// ---------------------------------------------------------------- motor

struct Slot {
  Arch* arch = nullptr;
  ~Slot() {
    if (!arch) return;
    gh::Sleigh* s = arch->sla;
    delete arch;
    delete s;
  }
};

unsigned long guarded(void (*fn)(void*), void* a) {
  __try {
    fn(a);
    return 0;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    const unsigned long c = GetExceptionCode();
    if (c == EXCEPTION_STACK_OVERFLOW) _resetstkoflw();
    return c;
  }
}

class GhidraEngine : public Engine {
  Source src_;
  std::mutex m_;
  std::vector<std::unique_ptr<Slot>> free_;

 public:
  GhidraEngine(const Program& p, const Signatures& s, const ClassMap* c, const Language& l, std::string comp) : src_{p, s, c, l, std::move(comp)} {}

  std::unique_ptr<Slot> take() {
    {
      std::lock_guard g(m_);
      if (!free_.empty()) {
        auto s = std::move(free_.back());
        free_.pop_back();
        return s;
      }
    }
    // Tanımları okuyan ayrıştırıcılar ortak değişken kullanır: örnekler sırayla kurulur
    static std::mutex one;
    std::lock_guard g(one);
    t_end = std::chrono::steady_clock::now() + std::chrono::seconds(60), t_cancel = nullptr;
    auto s = std::make_unique<Slot>();
    s->arch = new Arch(src_);
    gh::DocumentStorage store;
    s->arch->init(store);
    Arch& a = *s->arch;
    a.ready();
    a.readonlypropagate = true;
    a.max_instructions = 200000;
    a.print->setCommentStyle("cplusplus");
    a.print->setMaxLineSize(2000);  // satırlar bölünmez
    a.print->setInstructionComment(gh::Comment::user2 | gh::Comment::warning);
    a.print->setHeaderComment(gh::Comment::warningheader);
    a.print->setLineCommentIndent(0);
    if (auto* c = dynamic_cast<gh::PrintC*>(a.print)) {
      c->setBraceFormatFunction(gh::Emit::same_line);
      c->setConvention(false);
      c->setNULLPrinting(true);
      c->setInplaceOps(true);
    }
    return s;
  }
  void give(std::unique_ptr<Slot> s) {
    std::lock_guard g(m_);
    free_.push_back(std::move(s));
  }

  void work(Arch& a, const Function& f, Decompiled& d) {
    const Program& P = src_.P;
    const auto ov = P.overrides();
    const TypeScope scope(ov->types.get());
    a.fresh();
    const Address start(a.ram, f.va);
    for (auto& b : f.blocks)
      for (auto& r : P.remarks(b.start, b.end)) a.commentdb->addComment(gh::Comment::user2, start, Address(a.ram, r.va), r.text);
    gh::Funcdata* fd = a.globals->findFunction(start);
    if (!fd) throw gh::LowlevelError("fonksiyon bulunamadı");
    fd->getFuncProto().cancelInjectId();
    // int 29h (__fastfail) dönmez; motor bunu dolaylı çağrı sayar
    if (P.img->machine == 0x8664 || P.img->machine == 0x14C)
      for (auto& b : f.blocks) {
        x86::Insn in;
        u64 last = 0;
        for (u64 x = b.start; x < b.end && P.decode(x, in); x = in.next()) last = x;
        if (last && P.decode(last, in) && in.flow == x86::Flow::Halt) fd->getOverride().insertFlowOverride(Address(a.ram, last), "callreturn");
      }
    gh::Action* act = a.allacts.getCurrent();
    act->reset(*fd);
    act->perform(*fd);
    if (!fd->isProcComplete()) throw gh::LowlevelError("çözüm tamamlanmadı");
    auto* pretty = dynamic_cast<gh::EmitPrettyPrint*>(a.print->getEmit());
    auto* w = new Writer(src_, a, d.lines);
    pretty->setLowLevel(w);
    a.print->docFunction(fd);
    w->flushLine();
    motor::polish(d.lines, P.img->securityCookie);
    calls(a, *fd, d);
    while (!d.lines.empty() && d.lines.front().text.empty()) d.lines.erase(d.lines.begin());
    while (!d.lines.empty() && d.lines.back().text.empty()) d.lines.pop_back();
    for (auto& l : d.lines)
      for (auto& t : l.tokens) d.gotos += t.kind == Tok::Keyword && l.text.compare(t.pos, t.len, "goto") == 0;
    d.sig = src_.S.of(f.va);
    d.second = d.ok = true;
  }

  // Çağrılar, sabit argümanlarıyla: görev çıkarma ve arama bunlara bakar
  void calls(const Arch& a, gh::Funcdata& fd, Decompiled& d) const {
    const auto& im = src_.P.img->imports;
    for (int4 i = 0; i < fd.numCalls(); i++) {
      const gh::FuncCallSpecs* c = fd.getCallSpecs(i);
      const gh::PcodeOp* op = c->getOp();
      if (!op || op->isDead() || op->getAddr().getSpace() != a.ram) continue;
      CallUse u;
      u.at = op->getAddr().getOffset();
      const u64 to = c->getEntryAddress().isInvalid() ? 0 : c->getEntryAddress().getOffset();
      if (to >= a.external && to < a.external + im.size() * 16) u.import = (i32)((to - a.external) / 16), u.name = demangle(im[(size_t)u.import].name);
      else if (to && src_.P.functionIndex(to) >= 0) {
        const Function& f = *src_.P.functionAt(to);
        if (f.thunkImport >= 0) u.import = f.thunkImport, u.name = demangle(im[(size_t)u.import].name);
        else u.func = to, u.name = src_.P.functionName(f);
      }
      for (int4 k = 1; k < op->numInput(); k++) {
        const gh::Varnode* v = op->getIn(k);
        for (int g = 0; g < 8 && !v->isConstant() && v->isWritten(); g++) {  // kopya, dönüşüm ve &simge
          const gh::PcodeOp* x = v->getDef();
          const gh::OpCode q = x->code();
          if (q == gh::CPUI_COPY || q == gh::CPUI_CAST || q == gh::CPUI_INT_ZEXT || q == gh::CPUI_INT_SEXT) v = x->getIn(0);
          else if (q == gh::CPUI_PTRSUB && x->getIn(0)->isConstant() && !x->getIn(0)->getOffset()) v = x->getIn(1);
          else break;
        }
        CallUse::Arg r;
        r.known = v->isConstant(), r.value = r.known ? v->getOffset() : 0;
        if (r.known) {
          const StringItem* s = src_.P.stringAt(r.value);
          r.text = s ? std::string(s->wide ? "L\"" : "\"") + cEscape(s->text) + "\"" : r.value > 9 ? std::format("0x{:X}", r.value) : std::to_string(r.value);
        } else {
          r.text = "?";
        }
        u.args.push_back(std::move(r));
      }
      d.calls.push_back(std::move(u));
    }
    std::sort(d.calls.begin(), d.calls.end(), [](const CallUse& x, const CallUse& y) { return x.at < y.at; });
  }

  Decompiled decompile(const Function& f, const EngineOptions& o) override {
    struct Args {
      GhidraEngine* e;
      const Function& f;
      const EngineOptions& o;
      Decompiled d;
      std::unique_ptr<Slot> s;
    } a{this, f, o, {}, nullptr};
    if (f.blocks.empty()) return a.d.error = "fonksiyonun kodu yok", std::move(a.d);
    const unsigned long c = guarded(
        [](void* q) {
          Args& x = *(Args*)q;
          auto fail = [&](const std::string& t) { x.d = {}, x.d.error = "ikinci motor: " + t; };
          try {
            x.s = x.e->take();
            t_end = std::chrono::steady_clock::now() + std::chrono::milliseconds(x.o.limitMs), t_cancel = x.o.cancel, t_tick = 0;
            x.e->work(*x.s->arch, x.f, x.d);
          } catch (gh::LowlevelError& e) {
            fail(e.explain);
          } catch (gh::DecoderError& e) {
            fail(e.explain);
          } catch (std::exception& e) {
            fail(e.what());
          }
        },
        &a);
    if (c) {  // örneğin durumu belirsiz: bir daha kullanılmaz
      (void)a.s.release();
      a.d = {}, a.d.crash = c, a.d.error = std::format("ikinci motor: iç hata {:08X}", c);
    } else if (a.s && a.s->arch) {
      give(std::move(a.s));
    }
    return std::move(a.d);
  }
};

}  // namespace
}  // namespace nester

extern "C" __declspec(dllexport) nester::Engine* nesterOpenEngine(const nester::Program* p, const nester::Signatures* s, const nester::ClassMap* c, std::string* err) {
  using namespace nester;
  static std::mutex m;
  std::lock_guard g(m);
  const auto& all = languages();
  const std::string id = p->img->x64 ? "x86:LE:64:default" : "x86:LE:32:default";
  for (auto& l : all)
    if (l.d.getId() == id) return new GhidraEngine(*p, *s, c, l, "windows");
  return *err = all.empty() ? "data\\islemci klasörü bulunamadı" : "bu işlemcinin tanımı yok: " + id, nullptr;
}
