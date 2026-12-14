// Author: Ioannis Brant-Ioannidis

// Error reporting for fbma. The library never throws: every operation that
// can fail returns a Status or a Result<T>.

#ifndef FBMA_INCLUDE_FBMA_STATUS_H_
#define FBMA_INCLUDE_FBMA_STATUS_H_

#include <cstdint>
#include <optional>
#include <string_view>
#include <utility>

#include "fbma/export.h"

namespace fbma {

enum class StatusCode : uint8_t {
  kOk = 0,
  kInvalidArgument,  // A bad request, option, pattern or filter.
  kNotFound,         // No driver with that name.
  kOutOfMemory,
  kIo,                // detail: the OS error number.
  kTruncated,         // Input shorter than promised, or a gap in a stream.
  kCorrupt,           // Compressed data could not be decoded.
  kChecksumMismatch,  // CRC-32 of decoded data differs from the given one.
  kUnsupported,       // A feature not built in (regex without PCRE2, ...).
  kLimitExceeded,     // A limit from Limits was hit.
  kCancelled,         // Stopped by a CancelToken or a callback.
  kAborted,           // Stream::Abort() was called.
  kDecoderFailed,     // A Decoder callback returned an error; detail: its code.
  kLicenseMissing,
  kLicenseInvalid,
  kLicenseExpired,
  kSourceError,  // The API failed: a network error, an HTTP error, or a
                 // body that is not the JSON expected. The results carry
                 // a message.
};

// Short, stable name of a code, for example "Truncated".
FBMA_API std::string_view StatusCodeName(StatusCode code);

// A status code plus an optional detail value.
class Status {
 public:
  constexpr Status() = default;
  constexpr explicit Status(StatusCode code, int64_t detail = 0)
      : code_(code), detail_(detail) {}

  static constexpr Status Ok() { return Status(); }

  constexpr bool ok() const { return code_ == StatusCode::kOk; }
  constexpr StatusCode code() const { return code_; }
  constexpr int64_t detail() const { return detail_; }

  friend constexpr bool operator==(const Status&, const Status&) = default;

 private:
  StatusCode code_ = StatusCode::kOk;
  int64_t detail_ = 0;
};

// Either a value or a non-OK Status.
template <typename T>
class [[nodiscard]] Result {
 public:
  // Implicit on purpose, so functions can `return value;` or `return status;`.
  Result(T value) : value_(std::move(value)) {}  // NOLINT
  Result(Status status) : status_(status) {}     // NOLINT

  bool ok() const { return status_.ok(); }
  const Status& status() const { return status_; }

  // NOLINTBEGIN(bugprone-unchecked-optional-access)
  T& value() & { return *value_; }
  const T& value() const& { return *value_; }
  T&& value() && { return std::move(*value_); }
  T* operator->() { return &*value_; }
  const T* operator->() const { return &*value_; }
  T& operator*() & { return *value_; }
  const T& operator*() const& { return *value_; }
  T&& operator*() && { return std::move(*value_); }
  // NOLINTEND(bugprone-unchecked-optional-access)

 private:
  Status status_;
  std::optional<T> value_;
};

}  // namespace fbma

#endif  // FBMA_INCLUDE_FBMA_STATUS_H_
