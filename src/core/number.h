// Author: Ioannis Brant-Ioannidis

// Reading a real number from text, the same in every locale.

#ifndef FBMA_SRC_CORE_NUMBER_H_
#define FBMA_SRC_CORE_NUMBER_H_

#include <cstdint>
#include <locale>
#include <sstream>
#include <string>
#include <string_view>

namespace fbma::internal {

// True when all of `text` is one number ("10.5", "-1e-3", "42"). Not on a
// hot path: once per read, for the cursor.
inline bool ParseReal(std::string_view text, double* out) {
  if (text.empty() || text.front() == ' ' || text.front() == '+') return false;
  std::istringstream in{std::string(text)};
  in.imbue(std::locale::classic());
  double d = 0;
  in >> d;
  if (in.fail() || in.peek() != std::char_traits<char>::eof()) return false;
  *out = d;
  return true;
}

// A fast reader for plain decimal text ("1700000000.25", "-1e3"), for
// values read on every record. It may be one unit in the last place away from
// the exact double, which is far below a nanosecond for an epoch time.
// False for anything else (NaN, Infinity, hex).
inline bool ParseDecimal(std::string_view s, double* out) {
  size_t i = 0;
  const bool neg = i < s.size() && s[i] == '-';
  if (neg) ++i;
  uint64_t mant = 0;
  int digits = 0, exp10 = 0;
  bool any = false;
  for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i, any = true) {
    if (digits < 19) {
      mant = mant * 10 + static_cast<uint64_t>(s[i] - '0');
      if (mant != 0) ++digits;
    } else {
      ++exp10;
    }
  }
  if (i < s.size() && s[i] == '.') {
    for (++i; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i, any = true) {
      if (digits < 19) {
        mant = mant * 10 + static_cast<uint64_t>(s[i] - '0');
        if (mant != 0) ++digits;
        --exp10;
      }
    }
  }
  if (!any) return false;
  if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
    ++i;
    bool eneg = false;
    if (i < s.size() && (s[i] == '+' || s[i] == '-')) eneg = s[i++] == '-';
    int e = 0;
    bool edig = false;
    for (; i < s.size() && s[i] >= '0' && s[i] <= '9'; ++i, edig = true) {
      if (e < 100000) e = e * 10 + (s[i] - '0');
    }
    if (!edig) return false;
    exp10 += eneg ? -e : e;
  }
  if (i != s.size()) return false;
  long double v = static_cast<long double>(mant);
  long double p = 1;
  long double base = 10;
  for (int e = exp10 < 0 ? -exp10 : exp10; e > 0; e >>= 1, base *= base) {
    if ((e & 1) != 0) p *= base;
  }
  v = exp10 < 0 ? v / p : v * p;
  *out = static_cast<double>(neg ? -v : v);
  return true;
}

}  // namespace fbma::internal

#endif  // FBMA_SRC_CORE_NUMBER_H_
