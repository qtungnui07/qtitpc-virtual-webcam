// qtitpcwebcam — minimal JSON parser/serializer implementation.
#include "Json.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace qtw {

// ---------------------------------------------------------------- serializer

void Json::AppendEscaped(const std::string& v, std::string* out) {
  out->push_back('"');
  for (unsigned char c : v) {
    switch (c) {
      case '"': *out += "\\\""; break;
      case '\\': *out += "\\\\"; break;
      case '\b': *out += "\\b"; break;
      case '\f': *out += "\\f"; break;
      case '\n': *out += "\\n"; break;
      case '\r': *out += "\\r"; break;
      case '\t': *out += "\\t"; break;
      default:
        if (c < 0x20) {
          char buf[8];
          snprintf(buf, sizeof(buf), "\\u%04x", c);
          *out += buf;
        } else {
          out->push_back(static_cast<char>(c));
        }
    }
  }
  out->push_back('"');
}

std::string Json::Dump() const {
  std::string out;
  switch (type) {
    case Type::Null: out += "null"; break;
    case Type::Bool: out += bool_value ? "true" : "false"; break;
    case Type::Number: {
      char buf[32];
      if (std::fabs(number_value - static_cast<long long>(number_value)) < 1e-9 &&
          std::fabs(number_value) < 1e15) {
        snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(number_value));
      } else {
        snprintf(buf, sizeof(buf), "%.3f", number_value);
      }
      out += buf;
      break;
    }
    case Type::String: AppendEscaped(string_value, &out); break;
    case Type::Array: {
      out.push_back('[');
      bool first = true;
      for (const auto& item : array) {
        if (!first) out.push_back(',');
        first = false;
        out += item.Dump();
      }
      out.push_back(']');
      break;
    }
    case Type::Object: {
      out.push_back('{');
      bool first = true;
      for (const auto& kv : object) {
        if (!first) out.push_back(',');
        first = false;
        AppendEscaped(kv.first, &out);
        out.push_back(':');
        out += kv.second.Dump();
      }
      out.push_back('}');
      break;
    }
  }
  return out;
}

Json Json::Object() { Json j; j.type = Type::Object; return j; }
Json Json::String(std::string v) { Json j; j.type = Type::String; j.string_value = std::move(v); return j; }
Json Json::Number(double v) { Json j; j.type = Type::Number; j.number_value = v; return j; }
Json Json::Bool(bool v) { Json j; j.type = Type::Bool; j.bool_value = v; return j; }

// ---------------------------------------------------------------- parser

void Json::SkipWs(const std::string& s, size_t& i) {
  while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\n' || s[i] == '\r')) ++i;
}

Json Json::Parse(const std::string& text, bool* ok) {
  Json out;
  size_t i = 0;
  const bool parsed = ParseValue(text, i, &out);
  if (ok) *ok = parsed;
  if (!parsed) return Json();
  return out;
}

bool Json::ParseValue(const std::string& s, size_t& i, Json* out) {
  SkipWs(s, i);
  if (i >= s.size()) return false;
  const char c = s[i];
  if (c == '{') {
    ++i;
    out->type = Type::Object;
    SkipWs(s, i);
    if (i < s.size() && s[i] == '}') { ++i; return true; }
    for (;;) {
      SkipWs(s, i);
      if (i >= s.size() || s[i] != '"') return false;
      std::string key;
      if (!ParseValue(s, i, &out->object[""])) return false;
      key = out->object[""].string_value;
      out->object.erase("");
      SkipWs(s, i);
      if (i >= s.size() || s[i] != ':') return false;
      ++i;
      Json value;
      if (!ParseValue(s, i, &value)) return false;
      out->object[key] = std::move(value);
      SkipWs(s, i);
      if (i < s.size() && s[i] == ',') { ++i; continue; }
      if (i < s.size() && s[i] == '}') { ++i; return true; }
      return false;
    }
  }
  if (c == '[') {
    ++i;
    out->type = Type::Array;
    SkipWs(s, i);
    if (i < s.size() && s[i] == ']') { ++i; return true; }
    for (;;) {
      Json item;
      if (!ParseValue(s, i, &item)) return false;
      out->array.push_back(std::move(item));
      SkipWs(s, i);
      if (i < s.size() && s[i] == ',') { ++i; continue; }
      if (i < s.size() && s[i] == ']') { ++i; return true; }
      return false;
    }
  }
  if (c == '"') {
    ++i;
    out->type = Type::String;
    std::string value;
    while (i < s.size() && s[i] != '"') {
      if (s[i] == '\\' && i + 1 < s.size()) {
        ++i;
        switch (s[i]) {
          case '"': value.push_back('"'); break;
          case '\\': value.push_back('\\'); break;
          case '/': value.push_back('/'); break;
          case 'b': value.push_back('\b'); break;
          case 'f': value.push_back('\f'); break;
          case 'n': value.push_back('\n'); break;
          case 'r': value.push_back('\r'); break;
          case 't': value.push_back('\t'); break;
          case 'u': {
            if (i + 4 >= s.size()) return false;
            unsigned code = 0;
            for (int k = 1; k <= 4; ++k) {
              const char h = s[i + k];
              code <<= 4;
              if (h >= '0' && h <= '9') code |= (h - '0');
              else if (h >= 'a' && h <= 'f') code |= (h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') code |= (h - 'A' + 10);
              else return false;
            }
            // UTF-8 encode (BMP only; surrogate pairs decoded as replacement).
            if (code < 0x80) {
              value.push_back(static_cast<char>(code));
            } else if (code < 0x800) {
              value.push_back(static_cast<char>(0xC0 | (code >> 6)));
              value.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            } else if (code >= 0xD800 && code <= 0xDBFF) {
              value += "\xEF\xBF\xBD";  // replacement char for lone high surrogate
            } else {
              value.push_back(static_cast<char>(0xE0 | (code >> 12)));
              value.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
              value.push_back(static_cast<char>(0x80 | (code & 0x3F)));
            }
            i += 4;
            break;
          }
          default: return false;
        }
        ++i;
      } else {
        value.push_back(s[i]);
        ++i;
      }
    }
    if (i >= s.size()) return false;
    ++i;  // closing quote
    out->string_value = std::move(value);
    return true;
  }
  if (c == 't') {
    if (s.compare(i, 4, "true") == 0) { i += 4; out->type = Type::Bool; out->bool_value = true; return true; }
    return false;
  }
  if (c == 'f') {
    if (s.compare(i, 5, "false") == 0) { i += 5; out->type = Type::Bool; out->bool_value = false; return true; }
    return false;
  }
  if (c == 'n') {
    if (s.compare(i, 4, "null") == 0) { i += 4; out->type = Type::Null; return true; }
    return false;
  }
  // Number.
  {
    const size_t start = i;
    if (i < s.size() && (s[i] == '-' || s[i] == '+')) ++i;
    bool digits = false, dot = false, exp = false;
    while (i < s.size()) {
      const char d = s[i];
      if (d >= '0' && d <= '9') { digits = true; ++i; }
      else if (d == '.' && !dot) { dot = true; ++i; }
      else if ((d == 'e' || d == 'E') && !exp && digits) { exp = true; ++i; if (i < s.size() && (s[i]=='+'||s[i]=='-')) ++i; }
      else break;
    }
    if (!digits) return false;
    out->type = Type::Number;
    out->number_value = strtod(s.c_str() + start, nullptr);
    return true;
  }
}

}  // namespace qtw
