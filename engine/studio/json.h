// A small JSON value: parse, edit, write. Objects keep their order.
#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace qv {

class Json {
 public:
  enum Type { Null, Bool, Number, String, Array, Object };

  Json() = default;
  Json(bool b) : type_(Bool), num_(b) {}
  Json(double v) : type_(Number), num_(v) {}
  Json(int v) : type_(Number), num_(v) {}
  Json(int64_t v) : type_(Number), num_(double(v)) {}
  Json(uint64_t v) : type_(Number), num_(double(v)) {}
  Json(uint32_t v) : type_(Number), num_(v) {}
#ifdef __APPLE__
  Json(size_t v) : type_(Number), num_(double(v)) {}
#endif
  Json(const char* s) : type_(String), str_(s) {}
  Json(std::string s) : type_(String), str_(std::move(s)) {}
  static Json array() { Json j; j.type_ = Array; return j; }
  static Json object() { Json j; j.type_ = Object; return j; }

  Type type() const { return type_; }
  bool isNull() const { return type_ == Null; }
  bool isObject() const { return type_ == Object; }
  bool isArray() const { return type_ == Array; }
  bool isString() const { return type_ == String; }
  bool isNumber() const { return type_ == Number; }

  bool boolean(bool def = false) const { return type_ == Bool || type_ == Number ? num_ != 0 : def; }
  double number(double def = 0) const { return type_ == Number || type_ == Bool ? num_ : def; }
  int integer(int def = 0) const;
  const std::string& string() const { return str_; }
  std::string string(const std::string& def) const { return type_ == String ? str_ : def; }

  size_t size() const { return type_ == Object ? members_.size() : items_.size(); }
  const Json& operator[](size_t i) const;
  const Json& operator[](int i) const { return (*this)[size_t(i)]; }
  const Json& operator[](const char* key) const;
  const Json& operator[](const std::string& key) const { return (*this)[key.c_str()]; }
  bool has(const char* key) const { return !(*this)[key].isNull(); }
  Json& set(const std::string& key, Json v);  // returns this object
  Json& at(const std::string& key);           // creates the member when it is missing
  void erase(const std::string& key);
  Json& push(Json v);
  std::vector<Json>& items() { return items_; }
  const std::vector<Json>& items() const { return items_; }
  std::vector<std::pair<std::string, Json>>& members() { return members_; }
  const std::vector<std::pair<std::string, Json>>& members() const { return members_; }

  std::string dump(int indent = -1) const;
  static bool parse(const std::string& text, Json& out, std::string& err);

 private:
  void write(std::string& out, int indent, int depth) const;
  Type type_ = Null;
  double num_ = 0;
  std::string str_;
  std::vector<Json> items_;
  std::vector<std::pair<std::string, Json>> members_;
};

std::string jsonQuote(const std::string& s);

}  // namespace qv
