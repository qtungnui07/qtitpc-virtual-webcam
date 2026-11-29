// qtitpcwebcam — minimal JSON parser/serializer (no external dependencies).
#ifndef QTITPCWEBCAM_JSON_H
#define QTITPCWEBCAM_JSON_H

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace qtw {

class Json {
 public:
  enum class Type { Null, Bool, Number, String, Array, Object };

  Type type = Type::Null;
  bool bool_value = false;
  double number_value = 0;
  std::string string_value;
  std::vector<Json> array;
  std::map<std::string, Json> object;

  static Json Parse(const std::string& text, bool* ok = nullptr);
  static Json Object();
  static Json String(std::string v);
  static Json Number(double v);
  static Json Bool(bool v);

  bool IsNull() const { return type == Type::Null; }
  bool IsObject() const { return type == Type::Object; }
  bool IsString() const { return type == Type::String; }
  bool IsNumber() const { return type == Type::Number; }
  bool IsBool() const { return type == Type::Bool; }
  bool IsArray() const { return type == Type::Array; }

  const Json* Find(const char* key) const {
    if (type != Type::Object) return nullptr;
    auto it = object.find(key);
    return it == object.end() ? nullptr : &it->second;
  }
  std::string GetString(const char* key, const std::string& def = "") const {
    const Json* v = Find(key);
    return v && v->IsString() ? v->string_value : def;
  }
  double GetNumber(const char* key, double def = 0) const {
    const Json* v = Find(key);
    return v && v->IsNumber() ? v->number_value : def;
  }
  bool GetBool(const char* key, bool def = false) const {
    const Json* v = Find(key);
    return v && v->IsBool() ? v->bool_value : def;
  }

  Json& Set(const char* key, Json value) {
    type = Type::Object;
    object[key] = std::move(value);
    return *this;
  }

  std::string Dump() const;

 private:
  static void SkipWs(const std::string& s, size_t& i);
  static bool ParseValue(const std::string& s, size_t& i, Json* out);
  static void AppendEscaped(const std::string& v, std::string* out);
};

}  // namespace qtw

#endif  // QTITPCWEBCAM_JSON_H
