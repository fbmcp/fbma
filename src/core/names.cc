// Author: Ioannis Brant-Ioannidis

// Names of status codes.

#include "fbma/fbma.h"
#include "fbma/status.h"

namespace fbma {

std::string_view StatusCodeName(StatusCode code) {
  switch (code) {
    case StatusCode::kOk:
      return "Ok";
    case StatusCode::kInvalidArgument:
      return "InvalidArgument";
    case StatusCode::kNotFound:
      return "NotFound";
    case StatusCode::kOutOfMemory:
      return "OutOfMemory";
    case StatusCode::kIo:
      return "Io";
    case StatusCode::kTruncated:
      return "Truncated";
    case StatusCode::kCorrupt:
      return "Corrupt";
    case StatusCode::kChecksumMismatch:
      return "ChecksumMismatch";
    case StatusCode::kUnsupported:
      return "Unsupported";
    case StatusCode::kLimitExceeded:
      return "LimitExceeded";
    case StatusCode::kCancelled:
      return "Cancelled";
    case StatusCode::kAborted:
      return "Aborted";
    case StatusCode::kDecoderFailed:
      return "DecoderFailed";
    case StatusCode::kLicenseMissing:
      return "LicenseMissing";
    case StatusCode::kLicenseInvalid:
      return "LicenseInvalid";
    case StatusCode::kLicenseExpired:
      return "LicenseExpired";
    case StatusCode::kSourceError:
      return "SourceError";
  }
  return "Unknown";
}

}  // namespace fbma
