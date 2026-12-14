// Author: Ioannis Brant-Ioannidis

#include "src/core/time.h"

#include <cmath>
#include <limits>

namespace fbma::internal {

namespace {

int64_t UnitNs(TimeUnit unit) {
  switch (unit) {
    case TimeUnit::kSeconds:
      return 1'000'000'000;
    case TimeUnit::kMilliseconds:
      return 1'000'000;
    case TimeUnit::kMicroseconds:
      return 1'000;
    case TimeUnit::kNanoseconds:
      return 1;
  }
  return 1;
}

// Days since 1970-01-01 of a civil date (proleptic Gregorian).
int64_t DaysFromCivil(int64_t y, int64_t m, int64_t d) {
  y -= m <= 2 ? 1 : 0;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

// Reads exactly n digits.
bool Digits(std::string_view s, size_t* pos, size_t n, int64_t* out) {
  if (*pos + n > s.size()) return false;
  int64_t v = 0;
  for (size_t i = 0; i < n; ++i) {
    const char c = s[*pos + i];
    if (!IsDigit(c)) return false;
    v = v * 10 + (c - '0');
  }
  *pos += n;
  *out = v;
  return true;
}

int DaysInMonth(int64_t y, int64_t m) {
  static constexpr int kDays[] = {31, 28, 31, 30, 31, 30,
                                  31, 31, 30, 31, 30, 31};
  if (m == 2 && ((y % 4 == 0 && y % 100 != 0) || y % 400 == 0)) return 29;
  return kDays[m - 1];
}

bool ParseNumber(std::string_view s, int64_t* out) {
  size_t i = 0;
  bool neg = false;
  if (i < s.size() && (s[i] == '-' || s[i] == '+')) {
    neg = s[i] == '-';
    ++i;
  }
  if (i == s.size()) return false;
  int64_t v = 0;
  for (; i < s.size(); ++i) {
    if (!IsDigit(s[i])) return false;
    const int d = s[i] - '0';
    if (v > (std::numeric_limits<int64_t>::max() - d) / 10) return false;
    v = v * 10 + d;
  }
  *out = neg ? -v : v;
  return true;
}

}  // namespace

bool EpochToNs(int64_t value, TimeUnit unit, int64_t* ns) {
  const int64_t mul = UnitNs(unit);
  if (value > std::numeric_limits<int64_t>::max() / mul ||
      value < std::numeric_limits<int64_t>::min() / mul) {
    return false;
  }
  *ns = value * mul;
  return true;
}

bool EpochToNs(double value, TimeUnit unit, int64_t* ns) {
  const auto per = static_cast<double>(UnitNs(unit));
  if (!std::isfinite(value) || std::fabs(value * per) >= 9.2e18) return false;
  // Whole units and the fraction apart: a double has 53 bits, too few for
  // today's epoch in nanoseconds, but plenty for each part.
  const double whole = std::trunc(value);
  *ns = static_cast<int64_t>(whole) * UnitNs(unit) +
        static_cast<int64_t>(std::llround((value - whole) * per));
  return true;
}

bool ParseTimeText(std::string_view s, int offset_minutes, TimeUnit unit,
                   int64_t* ns, uint16_t* flags) {
  while (!s.empty() && s.front() == ' ') s.remove_prefix(1);
  while (!s.empty() && s.back() == ' ') s.remove_suffix(1);
  int64_t number = 0;
  if (ParseNumber(s, &number)) {
    if (!EpochToNs(number, unit, ns)) return false;
    *flags = kTimePresent | kTimeEpoch;
    return true;
  }

  size_t p = 0;
  int64_t y = 0, mo = 0, d = 0, h = 0, mi = 0, sec = 0, frac = 0;
  if (!Digits(s, &p, 4, &y) || p >= s.size() || s[p++] != '-' ||
      !Digits(s, &p, 2, &mo) || p >= s.size() || s[p++] != '-' ||
      !Digits(s, &p, 2, &d)) {
    return false;
  }
  if (mo < 1 || mo > 12 || d < 1 || d > DaysInMonth(y, mo)) return false;
  if (p < s.size() && (s[p] == 'T' || s[p] == 't' || s[p] == ' ')) {
    ++p;
    if (!Digits(s, &p, 2, &h) || p >= s.size() || s[p++] != ':' ||
        !Digits(s, &p, 2, &mi)) {
      return false;
    }
    if (p < s.size() && s[p] == ':') {
      ++p;
      if (!Digits(s, &p, 2, &sec)) return false;
      if (p < s.size() && (s[p] == '.' || s[p] == ',')) {
        ++p;
        int digits = 0;
        while (p < s.size() && IsDigit(s[p])) {
          if (digits < 9) {
            frac = frac * 10 + (s[p] - '0');
            ++digits;
          }
          ++p;
        }
        if (digits == 0) return false;
        for (int k = digits; k < 9; ++k) frac *= 10;
      }
    }
    if (h > 23 || mi > 59 || sec > 60) return false;
  }
  int64_t offset_s = static_cast<int64_t>(offset_minutes) * 60;
  uint16_t f = kTimePresent;
  if (p < s.size()) {
    while (p < s.size() && s[p] == ' ') ++p;
    if (p < s.size() && (s[p] == 'Z' || s[p] == 'z')) {
      offset_s = 0;
      ++p;
    } else if (p < s.size() && (s[p] == '+' || s[p] == '-')) {
      const bool neg = s[p++] == '-';
      int64_t oh = 0, om = 0;
      if (!Digits(s, &p, 2, &oh)) return false;
      if (p < s.size() && s[p] == ':') ++p;
      if (p < s.size() && !Digits(s, &p, 2, &om)) return false;
      if (oh > 23 || om > 59) return false;
      offset_s = (oh * 3600 + om * 60) * (neg ? -1 : 1);
    } else {
      return false;
    }
    f |= kTimeHasZone;
    if (p != s.size()) return false;
  }
  const int64_t days = DaysFromCivil(y, mo, d);
  const int64_t secs = days * 86400 + h * 3600 + mi * 60 + sec - offset_s;
  // Nanoseconds in int64 reach about 292 years either side of 1970.
  if (secs > std::numeric_limits<int64_t>::max() / 1'000'000'000 - 1 ||
      secs < std::numeric_limits<int64_t>::min() / 1'000'000'000 + 1) {
    return false;
  }
  *ns = secs * 1'000'000'000 + frac;
  *flags = f;
  return true;
}

}  // namespace fbma::internal
