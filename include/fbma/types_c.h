// Author: Ioannis Brant-Ioannidis

/* C types of the C API (fbma_c.h). Plain C. */

#ifndef FBMA_INCLUDE_FBMA_TYPES_C_H_
#define FBMA_INCLUDE_FBMA_TYPES_C_H_

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Same values as fbma::StatusCode. */
typedef enum fbma_status {
  FBMA_OK = 0,
  FBMA_INVALID_ARGUMENT,
  FBMA_NOT_FOUND,
  FBMA_OUT_OF_MEMORY,
  FBMA_IO,
  FBMA_TRUNCATED,
  FBMA_CORRUPT,
  FBMA_CHECKSUM_MISMATCH,
  FBMA_UNSUPPORTED,
  FBMA_LIMIT_EXCEEDED,
  FBMA_CANCELLED,
  FBMA_ABORTED,
  FBMA_DECODER_FAILED,
  FBMA_LICENSE_MISSING,
  FBMA_LICENSE_INVALID,
  FBMA_LICENSE_EXPIRED,
  FBMA_SOURCE_ERROR
} fbma_status;

/* Same values as fbma::LicenseState. */
typedef enum fbma_license_state {
  FBMA_LICENSE_STATE_VALID = 0,
  FBMA_LICENSE_STATE_EXPIRING_SOON = 1,
  FBMA_LICENSE_STATE_GRACE_PERIOD = 2,
  FBMA_LICENSE_STATE_MISSING = 3,
  FBMA_LICENSE_STATE_INVALID_FORMAT = 4,
  FBMA_LICENSE_STATE_UNKNOWN_KEY = 5,
  FBMA_LICENSE_STATE_INVALID_SIGNATURE = 6,
  FBMA_LICENSE_STATE_WRONG_PRODUCT = 7,
  FBMA_LICENSE_STATE_UNSUPPORTED_VERSION = 8,
  FBMA_LICENSE_STATE_REVOKED = 9,
  FBMA_LICENSE_STATE_CLOCK_SKEW = 10,
  FBMA_LICENSE_STATE_NOT_YET_VALID = 11,
  FBMA_LICENSE_STATE_EXPIRED = 12
} fbma_license_state;

/* Text that is not NUL-terminated: use data and size. */
typedef struct fbma_str {
  const char* data;
  size_t size;
} fbma_str;

#ifdef __cplusplus
}
#endif

#endif /* FBMA_INCLUDE_FBMA_TYPES_C_H_ */
