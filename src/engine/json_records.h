// Author: Ioannis Brant-Ioannidis

// Finding the records in a page and the values in each record.
//
// A page is parsed once with simdjson On-Demand. When every field the
// source names is a top-level field (the usual case), each record's fields
// are collected in the same pass. When some are nested ("/user/name"), the
// record's bytes are parsed again and the values found by JSON pointer.
//
// Everything handed out points into the page's own bytes, which stay alive
// while the page is read.

#ifndef FBMA_SRC_ENGINE_JSON_RECORDS_H_
#define FBMA_SRC_ENGINE_JSON_RECORDS_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "fbma/fbma.h"

namespace fbma::internal {

enum class JsonKind : uint8_t { kMissing, kNull, kString, kNumber, kBool,
                                kObject, kArray };

// True when `s` holds a backslash. Inline: most values are short, where a
// plain loop beats a call to memchr.
inline bool HasBackslash(std::string_view s) {
  for (char c : s) {
    if (c == '\\') return true;
  }
  return false;
}

// a == b, inline: keys are short, where a call to memcmp costs more than
// the compare.
inline bool SameText(std::string_view a, std::string_view b) {
  size_t n = a.size();
  if (n != b.size()) return false;
  const char* p = a.data();
  const char* q = b.data();
  while (n >= 8) {
    uint64_t x, y;
    __builtin_memcpy(&x, p, 8);
    __builtin_memcpy(&y, q, 8);
    if (x != y) return false;
    p += 8;
    q += 8;
    n -= 8;
  }
  uint8_t diff = 0;
  for (size_t i = 0; i < n; ++i) {
    diff |= static_cast<uint8_t>(p[i] ^ q[i]);
  }
  return diff == 0;
}

// One JSON value: raw is its JSON text (a string with its quotes).
struct JsonValue {
  JsonKind kind = JsonKind::kMissing;
  bool escaped = false;  // A string with escapes, to unescape.
  std::string_view raw;

  JsonValue() = default;
  JsonValue(JsonKind k, std::string_view r)
      : kind(k), escaped(k == JsonKind::kString && HasBackslash(r)), raw(r) {}

  bool present() const { return kind != JsonKind::kMissing; }
  // A string's content without the quotes (still escaped).
  std::string_view inner() const { return raw.substr(1, raw.size() - 2); }
};

struct JsonField {
  std::string_view key;  // Escaped JSON text, or a name from the spec.
  bool key_escaped = false;
  JsonValue value;
};

struct RecordView {
  std::string_view raw;  // The record's JSON text.
  const std::vector<JsonField>* fields = nullptr;
  JsonValue time, cursor, id;
};

// Decodes the inside of a JSON string (without quotes) into *out.
void JsonUnescape(std::string_view s, std::string* out);

// The text a value stands for: a string's content, unescaped into
// *scratch when needed; else the JSON text.
std::string_view JsonText(const JsonValue& v, std::string* scratch);

// Checks a JSON pointer: "" or "/a/b", with ~0 and ~1.
bool ValidPointer(std::string_view p);

// One per thread: it holds simdjson parsers.
class RecordReader {
 public:
  explicit RecordReader(const SourceSpec& spec);
  ~RecordReader();
  RecordReader(const RecordReader&) = delete;
  RecordReader& operator=(const RecordReader&) = delete;

  // Calls on_record for each record of a page, in order, until it returns
  // false. `data` must have SIMDJSON padding readable after `size`. False
  // with *error set when the page is not what the source describes.
  using OnRecord = std::function<bool(const RecordView&)>;
  bool Read(const char* data, size_t size, const OnRecord& on_record,
            std::string* error);

  // What paging needs from a page: how many records it holds (only with
  // `count`: it reads the whole array) and the text at the token pointer
  // ("" when missing or null).
  bool PageInfo(const char* data, size_t size, bool count, uint64_t* records,
                std::string* token, std::string* error);

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
};

}  // namespace fbma::internal

#endif  // FBMA_SRC_ENGINE_JSON_RECORDS_H_
