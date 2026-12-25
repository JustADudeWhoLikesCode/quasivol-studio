// Reads and writes JSON. Damaged or endlessly nested text gives an error, never a crash.
#include "json.h"

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace qv {

static const Json kNull;

int Json::integer(int def) const {
  if (type_ != Number && type_ != Bool) return def;
  if (!std::isfinite(num_)) return def;
  return num_ > 2147483647.0 ? 2147483647 : num_ < -2147483648.0 ? int(-2147483647 - 1) : int(std::lround(num_));
}
const Json& Json::operator[](size_t i) const { return type_ == Array && i < items_.size() ? items_[i] : kNull; }
const Json& Json::operator[](const char* key) const {
  for (const auto& m : members_)
    if (m.first == key) return m.second;
  return kNull;
}
Json& Json::at(const std::string& key) {
  if (type_ != Object) *this = object();
  for (auto& m : members_)
    if (m.first == key) return m.second;
  members_.emplace_back(key, Json());
  return members_.back().second;
}
Json& Json::set(const std::string& key, Json v) {
  at(key) = std::move(v);
  return *this;
}
void Json::erase(const std::string& key) {
  std::erase_if(members_, [&](const auto& m) { return m.first == key; });
}
Json& Json::push(Json v) {
  if (type_ != Array) *this = array();
  items_.push_back(std::move(v));
  return *this;
}

// A text with quotation marks, and signs that need it written as codes.
std::string jsonQuote(const std::string& s) {
  std::string o = "\"";
  for (unsigned char c : s) {
    switch (c) {
      case '"': o += "\\\""; break;
      case '\\': o += "\\\\"; break;
      case '\n': o += "\\n"; break;
      case '\r': o += "\\r"; break;
      case '\t': o += "\\t"; break;
      default:
        if (c < 0x20) {
          char b[8];
          std::snprintf(b, sizeof b, "\\u%04x", c);
          o += b;
        } else {
          o += char(c);
        }
    }
  }
  return o + "\"";
}

// Writes a value with everything in it.
void Json::write(std::string& out, int indent, int depth) const {
  auto line = [&](int d) {
    if (indent >= 0) out += '\n', out.append(size_t(indent * d), ' ');
  };
  switch (type_) {
    case Null: out += "null"; break;
    case Bool: out += num_ != 0 ? "true" : "false"; break;
    case Number: {
      if (!std::isfinite(num_)) { out += "null"; break; }
      char b[40];
      const auto r = std::to_chars(b, b + sizeof b, num_);
      out.append(b, r.ptr);
      break;
    }
    case String: out += jsonQuote(str_); break;
    case Array: {
      // Short lists of numbers (vectors) stay on one line.
      bool flat = items_.size() <= 16;
      for (const auto& i : items_) flat &= i.type_ == Number;
      out += '[';
      for (size_t i = 0; i < items_.size(); i++) {
        if (i) out += flat && indent >= 0 ? ", " : ",";
        if (!flat) line(depth + 1);
        items_[i].write(out, indent, depth + 1);
      }
      if (!flat && !items_.empty()) line(depth);
      out += ']';
      break;
    }
    case Object:
      out += '{';
      for (size_t i = 0; i < members_.size(); i++) {
        if (i) out += ',';
        line(depth + 1);
        out += jsonQuote(members_[i].first);
        out += indent >= 0 ? ": " : ":";
        members_[i].second.write(out, indent, depth + 1);
      }
      if (!members_.empty()) line(depth);
      out += '}';
      break;
  }
}
std::string Json::dump(int indent) const {
  std::string s;
  write(s, indent, 0);
  return s;
}

namespace {
// Reads one value after another; deeper than 200 levels is refused.
struct Parser {
  const char* p;
  const char* end;
  const char* begin;
  std::string err;

  bool fail(const char* what) {
    if (err.empty()) {
      int line = 1;
      for (const char* q = begin; q < p; q++) line += *q == '\n';
      err = std::string(what) + " on line " + std::to_string(line);
    }
    return false;
  }
  void space() {
    while (p < end && (*p == ' ' || *p == '\n' || *p == '\r' || *p == '\t')) p++;
  }
  bool word(const char* w) {
    const size_t n = std::strlen(w);
    if (size_t(end - p) < n || std::memcmp(p, w, n) != 0) return fail("Unexpected text");
    p += n;
    return true;
  }
  bool hex4(unsigned& v) {
    v = 0;
    if (end - p < 4) return fail("Bad character code");
    for (int i = 0; i < 4; i++, p++) {
      const char c = *p;
      const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
      if (d < 0) return fail("Bad character code");
      v = v * 16 + unsigned(d);
    }
    return true;
  }
  static void utf8(std::string& s, unsigned c) {
    if (c < 0x80) s += char(c);
    else if (c < 0x800) s += char(0xc0 | (c >> 6)), s += char(0x80 | (c & 63));
    else if (c < 0x10000) s += char(0xe0 | (c >> 12)), s += char(0x80 | ((c >> 6) & 63)), s += char(0x80 | (c & 63));
    else s += char(0xf0 | (c >> 18)), s += char(0x80 | ((c >> 12) & 63)), s += char(0x80 | ((c >> 6) & 63)), s += char(0x80 | (c & 63));
  }
  // A text, with its codes turned back into signs.
  bool text(std::string& s) {
    p++;
    while (p < end && *p != '"') {
      if (*p != '\\') { s += *p++; continue; }
      if (++p >= end) break;
      switch (*p++) {
        case 'n': s += '\n'; break;
        case 't': s += '\t'; break;
        case 'r': s += '\r'; break;
        case 'b': s += '\b'; break;
        case 'f': s += '\f'; break;
        case '/': s += '/'; break;
        case '\\': s += '\\'; break;
        case '"': s += '"'; break;
        case 'u': {
          unsigned a, b;
          if (!hex4(a)) return false;
          if (a >= 0xd800 && a < 0xdc00 && end - p > 6 && p[0] == '\\' && p[1] == 'u') {
            p += 2;
            if (!hex4(b)) return false;
            a = 0x10000 + ((a - 0xd800) << 10) + (b - 0xdc00);
          }
          utf8(s, a);
          break;
        }
        default: return fail("Bad escape in text");
      }
    }
    if (p >= end) return fail("Unfinished text");
    p++;
    return true;
  }
  // Any value, decided by its first sign.
  bool value(Json& out, int depth) {
    if (depth > 200) return fail("Nested too deeply");
    space();
    if (p >= end) return fail("Unexpected end");
    switch (*p) {
      case '{': {
        out = Json::object();
        p++;
        space();
        if (p < end && *p == '}') { p++; return true; }
        for (;;) {
          space();
          std::string key;
          if (p >= end || *p != '"') return fail("Expected a name in quotes");
          if (!text(key)) return false;
          space();
          if (p >= end || *p != ':') return fail("Expected ':'");
          p++;
          Json v;
          if (!value(v, depth + 1)) return false;
          out.members().emplace_back(std::move(key), std::move(v));
          space();
          if (p < end && *p == ',') { p++; continue; }
          if (p < end && *p == '}') { p++; return true; }
          return fail("Expected ',' or '}'");
        }
      }
      case '[': {
        out = Json::array();
        p++;
        space();
        if (p < end && *p == ']') { p++; return true; }
        for (;;) {
          Json v;
          if (!value(v, depth + 1)) return false;
          out.items().push_back(std::move(v));
          space();
          if (p < end && *p == ',') { p++; continue; }
          if (p < end && *p == ']') { p++; return true; }
          return fail("Expected ',' or ']'");
        }
      }
      case '"': {
        std::string s;
        if (!text(s)) return false;
        out = Json(std::move(s));
        return true;
      }
      case 't': out = Json(true); return word("true");
      case 'f': out = Json(false); return word("false");
      case 'n': out = Json(); return word("null");
      default: {
        const char* q = p;
        while (q < end && (std::strchr("+-.eE", *q) || (*q >= '0' && *q <= '9'))) q++;
        const std::string n(p, q);
        char* e = nullptr;
        const double v = n.empty() ? 0 : std::strtod(n.c_str(), &e);
        if (n.empty() || *e) return fail("Unexpected character");
        p = q;
        out = Json(v);
        return true;
      }
    }
  }
};
}  // namespace

bool Json::parse(const std::string& text, Json& out, std::string& err) {
  Parser q{text.data(), text.data() + text.size(), text.data(), {}};
  if (text.size() >= 3 && text.compare(0, 3, "\xef\xbb\xbf") == 0) q.p += 3;
  Json v;
  bool ok = q.value(v, 0);
  if (ok) {
    q.space();
    if (q.p != q.end) ok = q.fail("Unexpected text after the end");
  }
  err = q.err;
  if (ok) out = std::move(v);
  return ok;
}

}  // namespace qv
