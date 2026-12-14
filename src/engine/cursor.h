// Author: Ioannis Brant-Ioannidis

// The incremental cursor of an API read.
//
// APIs return records in no promised order, so the cursor is the largest
// cursor value seen, not the last one. Records can share that value (many
// records updated in the same second), and most "since" filters include
// it, so the token also keeps the ids of the records that have it: the
// next read drops exactly those and keeps everything else at that value.
//
// The token is "<kind>:" and a JSON array of strings, the value first and
// then the ids: d:["2026-11-29T10:00:00Z","a1","a7"]. Kinds: i an integer,
// r another number, d a date-time (compared as a time, so offsets do not
// matter), t other text (compared byte by byte).

#ifndef FBMA_SRC_ENGINE_CURSOR_H_
#define FBMA_SRC_ENGINE_CURSOR_H_

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace fbma::internal {

struct CursorValue {
  char kind = 't';
  std::string text;  // As the API wrote it; sent as the cursor parameter.
  int64_t integer = 0;
  double real = 0;
  int64_t ns = 0;
};

// A cursor value from a JSON value: is_number for a JSON number (text is
// its JSON text), else text is the string's content. False when it is
// neither a number nor text.
CursorValue ClassifyCursor(bool is_number, std::string_view text,
                           int offset_minutes);

// <0, 0 or >0. Values of different kinds compare as numbers when both are
// numbers, else as text.
int CompareCursor(const CursorValue& a, const CursorValue& b);

struct CursorToken {
  CursorValue value;
  std::unordered_set<std::string> ids;
};

std::string EncodeCursor(const CursorToken& token);
// False when `text` is not a token fbma made.
bool DecodeCursor(std::string_view text, int offset_minutes,
                  CursorToken* out);

// Tracks one read: what to drop, and the next token.
class CursorTracker {
 public:
  explicit CursorTracker(const CursorToken* after) : after_(after) {}

  // True when a record with this value and id is not newer than the
  // token the read started after, so it is dropped.
  bool Old(const CursorValue& v, const std::string& id) const;
  // Every record that has a cursor value and an id, kept or dropped.
  void See(CursorValue v, std::string_view id);
  // The token for the next read, or none when no record had a cursor
  // value. *too_many when it would hold more than max_ids ids.
  std::optional<std::string> Next(uint32_t max_ids, bool* too_many) const;

 private:
  const CursorToken* after_;
  bool any_ = false;
  CursorValue best_;
  std::unordered_set<std::string> best_ids_;
};

}  // namespace fbma::internal

#endif  // FBMA_SRC_ENGINE_CURSOR_H_
