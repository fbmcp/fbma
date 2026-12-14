// Author: Ioannis Brant-Ioannidis

// Reading a record's time.

#ifndef FBMA_SRC_CORE_TIME_H_
#define FBMA_SRC_CORE_TIME_H_

#include <cstdint>
#include <string_view>

#include "fbma/fbma.h"

namespace fbma::internal {

// "2026-11-29", "2026-11-29 10:00:01", "2026-11-29T10:00:01.123456Z",
// "2026-11-29T10:00:01+02:00" and the like. A time without a zone is
// `offset_minutes` east of UTC. Text that holds only digits (and a sign) is
// a number of `unit` since 1970. False when the text is none of these.
bool ParseTimeText(std::string_view text, int offset_minutes, TimeUnit unit,
                   int64_t* ns, uint16_t* flags);

// A number of `unit` since 1970, in ns. False on overflow.
bool EpochToNs(int64_t value, TimeUnit unit, int64_t* ns);
// Seconds (or another unit) with a fraction. False when out of range.
bool EpochToNs(double value, TimeUnit unit, int64_t* ns);

}  // namespace fbma::internal

#endif  // FBMA_SRC_CORE_TIME_H_
