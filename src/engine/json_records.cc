// Author: Ioannis Brant-Ioannidis

#include "src/engine/json_records.h"

#include <cstring>
#include <string>
#include <utility>

#include "simdjson.h"

namespace fbma::internal {

namespace od = simdjson::ondemand;

namespace {

void AppendUtf8(uint32_t cp, std::string* out) {
  if (cp < 0x80) {
    out->push_back(static_cast<char>(cp));
  } else if (cp < 0x800) {
    out->push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp < 0x10000) {
    out->push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out->push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out->push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

int Hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

bool Hex4(std::string_view s, size_t i, uint32_t* out) {
  if (i + 4 > s.size()) return false;
  uint32_t v = 0;
  for (size_t k = 0; k < 4; ++k) {
    const int h = Hex(s[i + k]);
    if (h < 0) return false;
    v = (v << 4) | static_cast<uint32_t>(h);
  }
  *out = v;
  return true;
}

bool IsSpace(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

std::string_view TrimRight(std::string_view v) {
  while (!v.empty() && IsSpace(v.back())) v.remove_suffix(1);
  return v;
}

std::string_view Trim(std::string_view v) {
  while (!v.empty() && IsSpace(v.front())) v.remove_prefix(1);
  return TrimRight(v);
}

bool KindOf(od::json_type t, JsonKind* out) {
  switch (t) {
    case od::json_type::array:
      *out = JsonKind::kArray;
      return true;
    case od::json_type::object:
      *out = JsonKind::kObject;
      return true;
    case od::json_type::number:
      *out = JsonKind::kNumber;
      return true;
    case od::json_type::string:
      *out = JsonKind::kString;
      return true;
    case od::json_type::boolean:
      *out = JsonKind::kBool;
      return true;
    case od::json_type::null:
      *out = JsonKind::kNull;
      return true;
    default:
      return false;
  }
}

// The pointer's segments, decoded ("/a~1b/c" -> "a/b", "c").
std::vector<std::string> Segments(std::string_view p) {
  std::vector<std::string> out;
  size_t i = 1;
  while (i <= p.size()) {
    size_t next = p.find('/', i);
    if (next == std::string_view::npos) next = p.size();
    std::string seg;
    for (size_t k = i; k < next; ++k) {
      if (p[k] == '~' && k + 1 < next) {
        seg.push_back(p[k + 1] == '1' ? '/' : '~');
        ++k;
      } else {
        seg.push_back(p[k]);
      }
    }
    out.push_back(std::move(seg));
    i = next + 1;
  }
  return out;
}

bool TopLevel(std::string_view p) {
  return p.empty() || Segments(p).size() == 1;
}

std::string Message(simdjson::error_code e) {
  return simdjson::error_message(e);
}

}  // namespace

void JsonUnescape(std::string_view s, std::string* out) {
  out->clear();
  out->reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    const char c = s[i];
    if (c != '\\' || i + 1 >= s.size()) {
      out->push_back(c);
      continue;
    }
    const char e = s[++i];
    switch (e) {
      case 'n':
        out->push_back('\n');
        break;
      case 't':
        out->push_back('\t');
        break;
      case 'r':
        out->push_back('\r');
        break;
      case 'b':
        out->push_back('\b');
        break;
      case 'f':
        out->push_back('\f');
        break;
      case 'u': {
        uint32_t cp = 0;
        if (!Hex4(s, i + 1, &cp)) {
          out->push_back('u');
          break;
        }
        i += 4;
        if (cp >= 0xD800 && cp < 0xDC00 && i + 6 < s.size() &&
            s[i + 1] == '\\' && s[i + 2] == 'u') {
          uint32_t lo = 0;
          if (Hex4(s, i + 3, &lo) && lo >= 0xDC00 && lo < 0xE000) {
            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
            i += 6;
          }
        }
        AppendUtf8(cp, out);
        break;
      }
      default:
        out->push_back(e);
        break;  // '"', '\\', '/'.
    }
  }
}

std::string_view JsonText(const JsonValue& v, std::string* scratch) {
  if (v.kind != JsonKind::kString) return v.raw;
  if (!v.escaped) return v.inner();
  JsonUnescape(v.inner(), scratch);
  return *scratch;
}

bool ValidPointer(std::string_view p) {
  if (p.empty()) return true;
  if (p.front() != '/') return false;
  for (size_t i = 0; i < p.size(); ++i) {
    if (p[i] == '~' && (i + 1 >= p.size() || (p[i + 1] != '0' &&
                                               p[i + 1] != '1'))) {
      return false;
    }
  }
  return true;
}

struct RecordReader::Impl {
  const SourceSpec& spec;
  od::parser page_parser;
  od::parser record_parser;
  // True when every pointer names a top-level field: the fields are then
  // collected while the page is read.
  bool fast = true;
  std::string time_key, cursor_key, id_key;
  std::vector<std::string> field_keys;  // With spec.fields.
  std::vector<JsonValue> field_values;
  std::vector<JsonField> fields;
  std::string key_scratch;

  explicit Impl(const SourceSpec& s) : spec(s) {
    auto top = [this](const std::string& p, std::string* key) {
      if (p.empty()) return;
      if (!TopLevel(p)) {
        fast = false;
        return;
      }
      *key = Segments(p)[0];
    };
    top(s.time_field, &time_key);
    top(s.cursor_field, &cursor_key);
    top(s.id_field, &id_key);
    for (const NameValue& f : s.fields) {
      std::string k;
      top(f.value, &k);
      field_keys.push_back(std::move(k));
    }
    field_values.resize(s.fields.size());
  }

  void Begin(RecordView* rv) {
    fields.clear();
    for (JsonValue& v : field_values) v = JsonValue{};
    rv->fields = &fields;
  }

  // With spec.fields: the values found, in the spec's order.
  void FinishFields() {
    if (spec.fields.empty()) return;
    for (size_t k = 0; k < spec.fields.size(); ++k) {
      if (field_values[k].present()) {
        fields.push_back({spec.fields[k].name, false, field_values[k]});
      }
    }
  }

  // Collects an object's fields (fast path). *end is set past the last
  // value.
  simdjson::error_code Collect(od::object obj, RecordView* rv,
                               const char** end) {
    for (auto f : obj) {
      od::field field;
      if (auto e = std::move(f).get(field)) return e;
      const std::string_view key = field.escaped_key();
      od::value val = field.value();
      od::json_type t;
      if (auto e = val.type().get(t)) return e;
      JsonKind kind;
      if (!KindOf(t, &kind)) return simdjson::INCORRECT_TYPE;
      std::string_view raw;
      if (auto e = val.raw_json().get(raw)) return e;
      const JsonValue jv(kind, TrimRight(raw));
      *end = jv.raw.data() + jv.raw.size();
      const bool esc = HasBackslash(key);
      std::string_view name = key;
      if (esc) {
        JsonUnescape(key, &key_scratch);
        name = key_scratch;
      }
      if (!time_key.empty() && !rv->time.present() && SameText(name, time_key)) {
        rv->time = jv;
      }
      if (!cursor_key.empty() && !rv->cursor.present() && SameText(name, cursor_key)) {
        rv->cursor = jv;
      }
      if (!id_key.empty() && !rv->id.present() && SameText(name, id_key)) {
        rv->id = jv;
      }
      if (spec.fields.empty()) {
        fields.push_back({key, esc, jv});
      } else {
        for (size_t k = 0; k < field_keys.size(); ++k) {
          if (!field_values[k].present() && SameText(name, field_keys[k])) {
            field_values[k] = jv;
          }
        }
      }
    }
    return simdjson::SUCCESS;
  }

  // Finds a value by pointer in a parsed record. Missing is not an error.
  static simdjson::error_code At(od::document& doc, const std::string& p,
                                 JsonValue* out) {
    *out = JsonValue{};
    if (p.empty()) return simdjson::SUCCESS;
    od::value v;
    auto e = doc.at_pointer(p).get(v);
    if (e == simdjson::NO_SUCH_FIELD || e == simdjson::INDEX_OUT_OF_BOUNDS ||
        e == simdjson::INCORRECT_TYPE) {
      return simdjson::SUCCESS;
    }
    if (e) return e;
    od::json_type t;
    if ((e = v.type().get(t))) return e;
    JsonKind kind;
    if (!KindOf(t, &kind)) return simdjson::INCORRECT_TYPE;
    std::string_view raw;
    if ((e = v.raw_json().get(raw))) return e;
    *out = JsonValue(kind, TrimRight(raw));
    return simdjson::SUCCESS;
  }

  // Parses one record's bytes on their own (NDJSON lines, and records with
  // nested pointers). The bytes must have padding readable after them.
  simdjson::error_code Record(std::string_view raw, RecordView* rv) {
    od::document doc;
    if (auto e = record_parser
                     .iterate(simdjson::padded_string_view(
                         raw.data(), raw.size(),
                         raw.size() + simdjson::SIMDJSON_PADDING))
                     .get(doc)) {
      return e;
    }
    od::json_type t;
    if (auto e = doc.type().get(t)) return e;
    if (fast) {
      if (t == od::json_type::object) {
        od::object obj;
        if (auto e = doc.get_object().get(obj)) return e;
        const char* end = nullptr;
        if (auto e = Collect(obj, rv, &end)) return e;
        if (!doc.at_end()) return simdjson::TRAILING_CONTENT;
      }
      FinishFields();
      return simdjson::SUCCESS;
    }
    if (t == od::json_type::object && spec.fields.empty()) {
      od::object obj;
      if (auto e = doc.get_object().get(obj)) return e;
      for (auto f : obj) {
        od::field field;
        if (auto e = std::move(f).get(field)) return e;
        const std::string_view key = field.escaped_key();
        od::value val = field.value();
        od::json_type vt;
        if (auto e = val.type().get(vt)) return e;
        JsonKind kind;
        if (!KindOf(vt, &kind)) return simdjson::INCORRECT_TYPE;
        std::string_view raw;
        if (auto e = val.raw_json().get(raw)) return e;
        fields.push_back({key, HasBackslash(key), JsonValue(kind, TrimRight(raw))});
      }
    }
    if (auto e = At(doc, spec.time_field, &rv->time)) return e;
    if (auto e = At(doc, spec.cursor_field, &rv->cursor)) return e;
    if (auto e = At(doc, spec.id_field, &rv->id)) return e;
    for (size_t k = 0; k < spec.fields.size(); ++k) {
      if (auto e = At(doc, spec.fields[k].value, &field_values[k])) return e;
    }
    FinishFields();
    return simdjson::SUCCESS;
  }

  // The array of records in a page, or null (no records).
  simdjson::error_code Records(od::document& doc, od::array* arr,
                               bool* none) {
    *none = false;
    od::value v;
    simdjson::error_code e;
    if (spec.records.empty()) {
      od::json_type t;
      if ((e = doc.type().get(t))) return e;
      if (t != od::json_type::array) return simdjson::INCORRECT_TYPE;
      return doc.get_array().get(*arr);
    }
    if ((e = doc.at_pointer(spec.records).get(v))) return e;
    od::json_type t;
    if ((e = v.type().get(t))) return e;
    if (t == od::json_type::null) {
      *none = true;
      return simdjson::SUCCESS;
    }
    if (t != od::json_type::array) return simdjson::INCORRECT_TYPE;
    return v.get_array().get(*arr);
  }

  std::string RecordsError(simdjson::error_code e) const {
    if (e == simdjson::NO_SUCH_FIELD || e == simdjson::INCORRECT_TYPE ||
        e == simdjson::INDEX_OUT_OF_BOUNDS) {
      return spec.records.empty()
                 ? std::string("the page is not a JSON array of records")
                 : "the page has no array of records at " + spec.records;
    }
    return "the page is not valid JSON: " + Message(e);
  }
};

RecordReader::RecordReader(const SourceSpec& spec)
    : impl_(std::make_unique<Impl>(spec)) {}
RecordReader::~RecordReader() = default;

bool RecordReader::Read(const char* data, size_t size,
                        const OnRecord& on_record, std::string* error) {
  Impl& s = *impl_;
  if (s.spec.format == BodyFormat::kNdjson) {
    size_t pos = 0;
    uint64_t line = 0;
    while (pos < size) {
      const char* nl =
          static_cast<const char*>(std::memchr(data + pos, '\n', size - pos));
      const size_t end = nl != nullptr ? static_cast<size_t>(nl - data) : size;
      const std::string_view text = Trim(std::string_view(data + pos,
                                                          end - pos));
      pos = end + 1;
      ++line;
      if (text.empty()) continue;
      RecordView rv;
      s.Begin(&rv);
      rv.raw = text;
      if (auto e = s.Record(text, &rv)) {
        *error = "line " + std::to_string(line) +
                 " of the page is not valid JSON: " + Message(e);
        return false;
      }
      if (!on_record(rv)) return true;
    }
    return true;
  }

  od::document doc;
  simdjson::error_code e =
      s.page_parser
          .iterate(simdjson::padded_string_view(
              data, size, size + simdjson::SIMDJSON_PADDING))
          .get(doc);
  if (e) {
    *error = "the page is not valid JSON: " + Message(e);
    return false;
  }
  od::array arr;
  bool none = false;
  if ((e = s.Records(doc, &arr, &none))) {
    *error = s.RecordsError(e);
    return false;
  }
  if (none) return true;
  for (auto el : arr) {
    od::value v;
    if ((e = std::move(el).get(v))) break;
    RecordView rv;
    s.Begin(&rv);
    od::json_type t;
    if ((e = v.type().get(t))) break;
    if (s.fast && t == od::json_type::object) {
      const std::string_view open = v.raw_json_token();
      const char* start = open.data();
      od::object obj;
      if ((e = v.get_object().get(obj))) break;
      const char* end = start + 1;
      if ((e = s.Collect(obj, &rv, &end))) break;
      const char* limit = data + size;
      while (end < limit && IsSpace(*end)) ++end;
      if (end >= limit || *end != '}') {
        e = simdjson::TAPE_ERROR;
        break;
      }
      rv.raw = std::string_view(start, static_cast<size_t>(end + 1 - start));
      s.FinishFields();
    } else {
      if ((e = v.raw_json().get(rv.raw))) break;
      rv.raw = TrimRight(rv.raw);
      if (!s.fast && (e = s.Record(rv.raw, &rv))) break;
    }
    if (!on_record(rv)) return true;
  }
  if (!e && s.spec.records.empty() && !doc.at_end()) {
    e = simdjson::TRAILING_CONTENT;
  }
  if (e) {
    *error = "the page is not valid JSON: " + Message(e);
    return false;
  }
  return true;
}

bool RecordReader::PageInfo(const char* data, size_t size, bool count,
                            uint64_t* records, std::string* token,
                            std::string* error) {
  Impl& s = *impl_;
  *records = 0;
  token->clear();
  if (s.spec.format == BodyFormat::kNdjson) {
    size_t pos = 0;
    while (pos < size) {
      const char* nl =
          static_cast<const char*>(std::memchr(data + pos, '\n', size - pos));
      const size_t end = nl != nullptr ? static_cast<size_t>(nl - data) : size;
      if (!Trim(std::string_view(data + pos, end - pos)).empty()) ++*records;
      pos = end + 1;
    }
    return true;
  }
  od::document doc;
  simdjson::error_code e =
      s.page_parser
          .iterate(simdjson::padded_string_view(
              data, size, size + simdjson::SIMDJSON_PADDING))
          .get(doc);
  if (e) {
    *error = "the page is not valid JSON: " + Message(e);
    return false;
  }
  const std::string& tp = s.spec.paging.token_pointer;
  if (!tp.empty()) {
    od::value v;
    e = doc.at_pointer(tp).get(v);
    if (!e) {
      od::json_type t;
      std::string_view raw;
      if (!(e = v.type().get(t))) {
        if (t == od::json_type::string || t == od::json_type::number) {
          if (!(e = v.raw_json().get(raw))) {
            const JsonValue jv(t == od::json_type::string ? JsonKind::kString
                                                          : JsonKind::kNumber,
                               TrimRight(raw));
            std::string scratch;
            token->assign(JsonText(jv, &scratch));
          }
        } else if (t != od::json_type::null) {
          *error = "the next page value at " + tp + " is not text";
          return false;
        }
      }
    } else if (e == simdjson::NO_SUCH_FIELD ||
               e == simdjson::INDEX_OUT_OF_BOUNDS) {
      e = simdjson::SUCCESS;
    }
    if (e) {
      *error = "the page is not valid JSON: " + Message(e);
      return false;
    }
    doc.rewind();
  }
  if (!count) return true;
  od::array arr;
  bool none = false;
  if ((e = s.Records(doc, &arr, &none))) {
    *error = s.RecordsError(e);
    return false;
  }
  if (none) return true;
  size_t n = 0;
  if ((e = arr.count_elements().get(n))) {
    *error = "the page is not valid JSON: " + Message(e);
    return false;
  }
  *records = n;
  return true;
}

}  // namespace fbma::internal
