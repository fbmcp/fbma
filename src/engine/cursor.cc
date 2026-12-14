// Author: Ioannis Brant-Ioannidis

#include "src/engine/cursor.h"

#include <algorithm>
#include <charconv>
#include <cstdio>

#include "src/core/number.h"
#include "src/core/time.h"

namespace fbma::internal {

namespace {

void AppendJsonString(std::string_view s, std::string* out) {
  out->push_back('"');
  for (char c : s) {
    const auto u = static_cast<unsigned char>(c);
    if (c == '"' || c == '\\') {
      out->push_back('\\');
      out->push_back(c);
    } else if (u < 0x20) {
      char buf[8];
      std::snprintf(buf, sizeof(buf), "\\u%04x", u);
      out->append(buf);
    } else {
      out->push_back(c);
    }
  }
  out->push_back('"');
}

int HexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// Reads one JSON string at s[*pos] (as EncodeCursor writes them: escapes
// \" \\ and \u00XX only).
bool ReadJsonString(std::string_view s, size_t* pos, std::string* out) {
  size_t i = *pos;
  if (i >= s.size() || s[i] != '"') return false;
  ++i;
  out->clear();
  while (i < s.size() && s[i] != '"') {
    if (s[i] != '\\') {
      out->push_back(s[i++]);
      continue;
    }
    if (++i >= s.size()) return false;
    if (s[i] == '"' || s[i] == '\\') {
      out->push_back(s[i++]);
    } else if (s[i] == 'u' && i + 4 < s.size() && s[i + 1] == '0' &&
               s[i + 2] == '0' && HexDigit(s[i + 3]) >= 0 &&
               HexDigit(s[i + 4]) >= 0) {
      out->push_back(
          static_cast<char>(HexDigit(s[i + 3]) * 16 + HexDigit(s[i + 4])));
      i += 5;
    } else {
      return false;
    }
  }
  if (i >= s.size()) return false;
  *pos = i + 1;
  return true;
}

bool IsInteger(std::string_view t, int64_t* out) {
  const auto [ptr, ec] = std::from_chars(t.data(), t.data() + t.size(), *out);
  return ec == std::errc() && ptr == t.data() + t.size();
}

double AsReal(const CursorValue& v) {
  return v.kind == 'i' ? static_cast<double>(v.integer) : v.real;
}

}  // namespace

CursorValue ClassifyCursor(bool is_number, std::string_view text,
                           int offset_minutes) {
  CursorValue v;
  v.text.assign(text);
  if (is_number) {
    if (IsInteger(text, &v.integer)) {
      v.kind = 'i';
    } else {
      v.kind = 'r';
      ParseDecimal(text, &v.real);
    }
    return v;
  }
  uint16_t flags = 0;
  // A date-time in text. Digits alone (with a sign) are not one here: the
  // time reader would take them as an epoch, so they stay text.
  std::string_view body = text;
  if (!body.empty() && (body.front() == '-' || body.front() == '+')) {
    body.remove_prefix(1);
  }
  const bool digits = !body.empty() &&
      body.find_first_not_of("0123456789") == std::string_view::npos;
  if (!digits && ParseTimeText(text, offset_minutes, TimeUnit::kSeconds,
                               &v.ns, &flags)) {
    v.kind = 'd';
    return v;
  }
  v.kind = 't';
  return v;
}

int CompareCursor(const CursorValue& a, const CursorValue& b) {
  auto sign = [](auto x, auto y) { return x < y ? -1 : (y < x ? 1 : 0); };
  if (a.kind == b.kind) {
    switch (a.kind) {
      case 'i':
        return sign(a.integer, b.integer);
      case 'r':
        return sign(a.real, b.real);
      case 'd':
        return sign(a.ns, b.ns);
      default:
        return a.text.compare(b.text) < 0 ? -1 : (a.text == b.text ? 0 : 1);
    }
  }
  const bool an = a.kind == 'i' || a.kind == 'r';
  const bool bn = b.kind == 'i' || b.kind == 'r';
  if (an && bn) return sign(AsReal(a), AsReal(b));
  return a.text.compare(b.text) < 0 ? -1 : (a.text == b.text ? 0 : 1);
}

std::string EncodeCursor(const CursorToken& token) {
  std::string out(1, token.value.kind);
  out += ":[";
  AppendJsonString(token.value.text, &out);
  std::vector<std::string> ids(token.ids.begin(), token.ids.end());
  std::sort(ids.begin(), ids.end());
  for (const std::string& id : ids) {
    out.push_back(',');
    AppendJsonString(id, &out);
  }
  out.push_back(']');
  return out;
}

bool DecodeCursor(std::string_view text, int offset_minutes,
                  CursorToken* out) {
  if (text.size() < 5 || text[1] != ':' || text[2] != '[' ||
      text.back() != ']') {
    return false;
  }
  const char kind = text[0];
  if (kind != 'i' && kind != 'r' && kind != 'd' && kind != 't') return false;
  size_t pos = 3;
  std::string s;
  if (!ReadJsonString(text, &pos, &s)) return false;
  CursorValue v = ClassifyCursor(kind == 'i' || kind == 'r', s, offset_minutes);
  if (v.kind != kind) return false;  // Not what fbma would have written.
  out->value = std::move(v);
  out->ids.clear();
  while (pos < text.size() - 1) {
    if (text[pos] != ',') return false;
    ++pos;
    if (!ReadJsonString(text, &pos, &s)) return false;
    out->ids.insert(s);
  }
  return pos == text.size() - 1;
}

bool CursorTracker::Old(const CursorValue& v, const std::string& id) const {
  if (after_ == nullptr) return false;
  const int c = CompareCursor(v, after_->value);
  return c < 0 || (c == 0 && after_->ids.count(id) != 0);
}

void CursorTracker::See(CursorValue v, std::string_view id) {
  if (!any_) {
    any_ = true;
    best_ = std::move(v);
    best_ids_.emplace(id);
    return;
  }
  const int c = CompareCursor(v, best_);
  if (c > 0) {
    best_ = std::move(v);
    best_ids_.clear();
    best_ids_.emplace(id);
  } else if (c == 0) {
    best_ids_.emplace(id);
  }
}

std::optional<std::string> CursorTracker::Next(uint32_t max_ids,
                                               bool* too_many) const {
  *too_many = false;
  if (!any_) {
    // No record had a cursor value: keep the token the read started
    // after, so the next read starts at the same place.
    if (after_ != nullptr) return EncodeCursor(*after_);
    return std::nullopt;
  }
  CursorToken next;
  const int c = after_ != nullptr ? CompareCursor(best_, after_->value) : 1;
  if (c < 0) {
    next = *after_;  // Nothing newer: the same token.
  } else if (c == 0) {
    // The same value: the ids already dropped and the new ones.
    next = *after_;
    next.ids.insert(best_ids_.begin(), best_ids_.end());
  } else {
    next.value = best_;
    next.ids = best_ids_;
  }
  if (next.ids.size() > max_ids) {
    *too_many = true;
    return std::nullopt;
  }
  return EncodeCursor(next);
}

}  // namespace fbma::internal
