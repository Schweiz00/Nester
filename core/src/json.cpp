#include "nester/json.h"

#include <charconv>
#include <cmath>

namespace nester {

struct JsonReader {
  std::string_view s;
  size_t i = 0;
  std::string err;

  bool fail(const char* why) {
    if (err.empty()) err = std::format("{}. bayt: {}", i + 1, why);
    return false;
  }
  void space() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) i++;
  }
  bool word(std::string_view w) {
    if (s.substr(i, w.size()) != w) return fail("beklenmeyen yazı");
    return i += w.size(), true;
  }
  static void put(std::string& r, u32 c) {
    if (c < 0x80) r += (char)c;
    else if (c < 0x800) r += (char)(0xC0 | c >> 6), r += (char)(0x80 | (c & 63));
    else if (c < 0x10000) r += (char)(0xE0 | c >> 12), r += (char)(0x80 | (c >> 6 & 63)), r += (char)(0x80 | (c & 63));
    else r += (char)(0xF0 | c >> 18), r += (char)(0x80 | (c >> 12 & 63)), r += (char)(0x80 | (c >> 6 & 63)), r += (char)(0x80 | (c & 63));
  }
  bool four(u32& c) {
    if (i + 4 > s.size()) return fail("yarım \\u");
    const auto r = std::from_chars(s.data() + i, s.data() + i + 4, c, 16);
    if (r.ec != std::errc() || r.ptr != s.data() + i + 4) return fail("yanlış \\u");
    return i += 4, true;
  }
  bool text(std::string& r) {
    for (i++; i < s.size();) {
      const char c = s[i];
      if (c == '"') return i++, true;
      if ((u8)c < 0x20) return fail("metnin içinde denetim karakteri");
      if (c != '\\') {
        const size_t n = utf8Length(s, i);
        if (n) r.append(s, i, n), i += n;
        else put(r, 0xFFFD), i++;
        continue;
      }
      if (++i >= s.size()) break;
      const char e = s[i++];
      switch (e) {
        case '"': case '\\': case '/': r += e; break;
        case 'b': r += '\b'; break;
        case 'f': r += '\f'; break;
        case 'n': r += '\n'; break;
        case 'r': r += '\r'; break;
        case 't': r += '\t'; break;
        case 'u': {
          u32 a = 0, b = 0;
          if (!four(a)) return false;
          if (a >= 0xD800 && a < 0xDC00 && s.substr(i, 2) == "\\u") {
            const size_t keep = i;
            i += 2;
            if (!four(b)) return false;
            if (b >= 0xDC00 && b < 0xE000) a = 0x10000 + ((a - 0xD800) << 10) + (b - 0xDC00);
            else i = keep;  // çift değil: ikincisi kendi başına okunur
          }
          put(r, a >= 0xD800 && a < 0xE000 ? 0xFFFD : a);
          break;
        }
        default: return fail("yanlış kaçış");
      }
    }
    return fail("metin kapanmadı");
  }
  bool number(std::string& r) {
    const size_t from = i;
    auto digits = [&] {
      const size_t k = i;
      while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
      return i > k;
    };
    if (s[i] == '-') i++;
    if (i < s.size() && s[i] == '0') i++;
    else if (!digits()) return fail("sayı bekleniyordu");
    if (i < s.size() && s[i] == '.' && (i++, !digits())) return fail("yarım sayı");
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      i++;
      if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
      if (!digits()) return fail("yarım sayı");
    }
    return r = s.substr(from, i - from), true;
  }
  bool value(Json& v, int depth) {
    if (depth > 64) return fail("çok derin");
    space();
    if (i >= s.size()) return fail("değer bekleniyordu");
    const char c = s[i];
    if (c == '"') return v.kind_ = Json::Text, text(v.text_);
    if (c == 't') return v = Json(true), word("true");
    if (c == 'f') return v = Json(false), word("false");
    if (c == 'n') return word("null");
    if (c == '[') {
      v.kind_ = Json::Array, i++, space();
      if (i < s.size() && s[i] == ']') return i++, true;
      for (;;) {
        if (!value(v.items_.emplace_back(), depth + 1)) return false;
        space();
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == ']') return i++, true;
        return fail("dizi kapanmadı");
      }
    }
    if (c == '{') {
      v.kind_ = Json::Object, i++, space();
      if (i < s.size() && s[i] == '}') return i++, true;
      for (;;) {
        space();
        if (i >= s.size() || s[i] != '"') return fail("alan adı bekleniyordu");
        auto& f = v.fields_.emplace_back();
        if (!text(f.first)) return false;
        space();
        if (i >= s.size() || s[i] != ':') return fail("':' bekleniyordu");
        i++;
        if (!value(f.second, depth + 1)) return false;
        space();
        if (i < s.size() && s[i] == ',') { i++; continue; }
        if (i < s.size() && s[i] == '}') return i++, true;
        return fail("nesne kapanmadı");
      }
    }
    return v.kind_ = Json::Number, number(v.text_);
  }
};

Json::Json(double n) : kind_(Number) {
  if (!std::isfinite(n)) kind_ = Null;
  else text_ = std::format("{}", n);
}
Json Json::object(std::vector<Field> f) {
  Json j;
  return j.kind_ = Object, j.fields_ = std::move(f), j;
}
Json Json::array(std::vector<Json> v) {
  Json j;
  return j.kind_ = Array, j.items_ = std::move(v), j;
}

bool Json::parse(std::string_view s, Json& out, std::string* err) {
  JsonReader r{s};
  out = Json();
  bool ok = r.value(out, 0);
  if (ok && (r.space(), r.i < s.size())) ok = r.fail("sonunda fazla yazı var");
  if (!ok && err) *err = r.err;
  return ok;
}

void Json::write(std::string& s) const {
  switch (kind_) {
    case Null: s += "null"; break;
    case Bool: s += flag_ ? "true" : "false"; break;
    case Number: s += text_; break;
    case Text: s += '"', s += jsonEscape(text_), s += '"'; break;
    case Array: {
      s += '[';
      for (size_t i = 0; i < items_.size(); i++) s += i ? "," : "", items_[i].write(s);
      s += ']';
      break;
    }
    case Object: {
      s += '{';
      for (size_t i = 0; i < fields_.size(); i++) s += i ? ",\"" : "\"", s += jsonEscape(fields_[i].first), s += "\":", fields_[i].second.write(s);
      s += '}';
      break;
    }
  }
}
std::string Json::dump() const {
  std::string s;
  return write(s), s;
}

const Json& Json::operator[](std::string_view key) const {
  static const Json none;
  for (size_t i = fields_.size(); i-- > 0;)
    if (fields_[i].first == key) return fields_[i].second;
  return none;
}
bool Json::has(std::string_view key) const {
  return std::any_of(fields_.begin(), fields_.end(), [&](const Field& f) { return f.first == key; });
}
const std::string& Json::str() const {
  static const std::string none;
  return kind_ == Text ? text_ : none;
}
double Json::num(double otherwise) const { return kind_ == Number ? strtod(text_.c_str(), nullptr) : otherwise; }

Json& Json::set(std::string key, Json v) {
  kind_ = Object;
  for (auto& f : fields_)
    if (f.first == key) return f.second = std::move(v), *this;
  return fields_.emplace_back(std::move(key), std::move(v)), *this;
}
Json& Json::add(Json v) {
  kind_ = Array;
  return items_.push_back(std::move(v)), *this;
}

}  // namespace nester
