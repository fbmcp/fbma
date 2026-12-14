// Author: Ioannis Brant-Ioannidis

#include "src/core/time.h"

#include <cmath>

#include "gtest/gtest.h"

namespace fbma::internal {
namespace {

int64_t Ns(std::string_view text, int offset = 0,
           TimeUnit unit = TimeUnit::kSeconds, uint16_t* flags = nullptr) {
  int64_t ns = 0;
  uint16_t f = 0;
  if (!ParseTimeText(text, offset, unit, &ns, &f)) return -1;
  if (flags != nullptr) *flags = f;
  return ns;
}

TEST(TimeTest, ReadsIsoDatesAndTimes) {
  EXPECT_EQ(Ns("1970-01-01"), 0);
  EXPECT_EQ(Ns("1970-01-02T00:00:00Z"), 86400000000000);
  EXPECT_EQ(Ns("2000-02-29 12:34:56"), 951827696000000000);
  EXPECT_EQ(Ns("2000-02-29t12:34:56.000001"), 951827696000001000);
  EXPECT_EQ(Ns("2000-02-29T12:34:56,5"), 951827696500000000);
  EXPECT_EQ(Ns("2000-02-29T12:34"), 951827640000000000);
  EXPECT_EQ(Ns("1969-12-31T23:59:59Z"), -1000000000);
  // Digits past nanoseconds are dropped, not rounded.
  EXPECT_EQ(Ns("1970-01-01T00:00:00.1234567899Z"), 123456789);
}

TEST(TimeTest, ZonesAndOffsets) {
  uint16_t f = 0;
  EXPECT_EQ(Ns("1970-01-01T02:00:00+02:00", 0, TimeUnit::kSeconds, &f), 0);
  EXPECT_EQ(f, kTimePresent | kTimeHasZone);
  EXPECT_EQ(Ns("1970-01-01T00:00:00-0130"), 5400000000000);
  EXPECT_EQ(Ns("1970-01-01 00:00:00 Z"), 0);
  // No zone written: the session's offset.
  EXPECT_EQ(Ns("1970-01-01T01:00:00", 60, TimeUnit::kSeconds, &f), 0);
  EXPECT_EQ(f, kTimePresent);
}

TEST(TimeTest, NumbersUseTheUnit) {
  uint16_t f = 0;
  EXPECT_EQ(Ns("1700000000", 0, TimeUnit::kSeconds, &f),
            1700000000000000000);
  EXPECT_EQ(f, kTimePresent | kTimeEpoch);
  EXPECT_EQ(Ns("1700000000123", 0, TimeUnit::kMilliseconds),
            1700000000123000000);
  EXPECT_EQ(Ns("-5", 0, TimeUnit::kNanoseconds), -5);
  int64_t ns = 0;
  EXPECT_FALSE(EpochToNs(int64_t{9300000000}, TimeUnit::kSeconds, &ns));
  EXPECT_TRUE(EpochToNs(1.5, TimeUnit::kSeconds, &ns));
  EXPECT_EQ(ns, 1500000000);
  // Today's epoch with a fraction is exact to the nanosecond.
  EXPECT_TRUE(EpochToNs(1795946401.25, TimeUnit::kSeconds, &ns));
  EXPECT_EQ(ns, 1795946401250000000);
  EXPECT_TRUE(EpochToNs(-1.5, TimeUnit::kSeconds, &ns));
  EXPECT_EQ(ns, -1500000000);
  EXPECT_FALSE(EpochToNs(std::nan(""), TimeUnit::kSeconds, &ns));
}

TEST(TimeTest, RefusesWhatIsNotATime) {
  for (std::string_view bad :
       {"", "yesterday", "2026-13-01", "2026-02-30", "2026-1-01",
        "2026-01-01T25:00", "2026-01-01T10:00:00+25:00", "2026-01-01 x",
        "2026-01-01T10:00:00.", "99999999999999999999"}) {
    EXPECT_EQ(Ns(bad), -1) << bad;
  }
}

}  // namespace
}  // namespace fbma::internal
