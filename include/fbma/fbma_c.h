// Author: Ioannis Brant-Ioannidis

/* fbma C API: a thin layer over the C++ API for C, C# and others.
 *
 *   fbma_context* ctx = fbma_context_create_with(NULL);
 *   const char* hosts[] = {"api.example"};
 *   fbma_name_value auth = {"Authorization", "Bearer ..."};
 *   fbma_source src;
 *   fbma_source_init(&src);
 *   src.url = "https://api.example/v1/orders";
 *   src.allowed_hosts = hosts; src.allowed_host_count = 1;
 *   src.headers = &auth; src.header_count = 1;
 *   src.records = "/data";
 *   fbma_filter* f = fbma_filter_attribute("status", 1, "failed", 6, 0);
 *   fbma_session* s = NULL;
 *   fbma_session_create(ctx, &src, NULL, f, NULL, 0, NULL, 0, FBMA_RAW_JSON,
 *                       &s);
 *   fbma_results* r = fbma_session_read(s, NULL);
 *   for (size_t b = 0; b < fbma_results_batch_count(r); ++b) {
 *     fbma_batch_view v;
 *     fbma_results_batch(r, b, &v);   // columns, zero copy
 *   }
 *   fbma_results_destroy(r); fbma_session_destroy(s);
 *   fbma_filter_destroy(f); fbma_context_destroy(ctx);
 *
 * Strings are not NUL-terminated: use data and size. Text in results stays
 * valid until the results are destroyed. */

#ifndef FBMA_INCLUDE_FBMA_FBMA_C_H_
#define FBMA_INCLUDE_FBMA_FBMA_C_H_

#include <stddef.h>
#include <stdint.h>

#include "fbma/export.h"
#include "fbma/types_c.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct fbma_context fbma_context;
typedef struct fbma_filter fbma_filter;
typedef struct fbma_session fbma_session;
typedef struct fbma_results fbma_results;

/* Same values as fbma::Action. */
typedef enum fbma_action { FBMA_CONTINUE = 0, FBMA_STOP_ALL = 3 } fbma_action;

/* Same values as fbma::RawText. */
typedef enum fbma_raw { FBMA_RAW_JSON = 0, FBMA_RAW_NONE = 1 } fbma_raw;

/* Same values as fbma::TimeUnit. */
typedef enum fbma_time_unit {
  FBMA_TIME_SECONDS = 0,
  FBMA_TIME_MILLISECONDS,
  FBMA_TIME_MICROSECONDS,
  FBMA_TIME_NANOSECONDS
} fbma_time_unit;

FBMA_API const char* fbma_version(void);
FBMA_API const char* fbma_status_name(fbma_status status);
FBMA_API int fbma_attest(const uint8_t nonce[32], uint8_t out_mac[64]);

typedef struct fbma_context_options {
  const char* license_path; /* Optional explicit license file path (UTF-8). */
  const char* license_text; /* Optional raw FBM1 token text (UTF-8). */
} fbma_context_options;

typedef struct fbma_license_info {
  uint32_t size;
  int32_t state;         /* fbma_license_state */
  int32_t usable;        /* Non-zero when valid, expiring soon, or in grace. */
  int32_t in_grace;      /* Non-zero during grace period. */
  int32_t expiring_soon; /* Non-zero within warn_days of expiration. */
  int32_t status;        /* FBMA_OK or FBMA_LICENSE_*. */
  int32_t max_major;
  int64_t expires_at;    /* UTC epoch seconds; 0 = perpetual. */
  int64_t grace_ends_at; /* UTC epoch seconds; 0 = none/perpetual. */
  char customer[128];
  char license_id[64];
} fbma_license_info;

FBMA_API void fbma_context_options_init(fbma_context_options* options);
/* options may be NULL (all defaults). */
FBMA_API fbma_context* fbma_context_create_with(
    const fbma_context_options* options);
FBMA_API fbma_status fbma_context_license_info(const fbma_context* ctx,
                                               fbma_license_info* out);
FBMA_API fbma_status fbma_verify_license(const char* token,
                                         fbma_license_info* out);
FBMA_API void fbma_context_destroy(fbma_context* ctx);

/* Filters. Combinators copy their arguments; destroy every filter. */
FBMA_API fbma_filter* fbma_filter_all(void);
FBMA_API fbma_filter* fbma_filter_time_range(int64_t from_ns, int64_t to_ns);
FBMA_API fbma_filter* fbma_filter_none(void);
/* text_op: 0 contains, 1 equals, 2 prefix, 3 exists. On the raw record. */
FBMA_API fbma_filter* fbma_filter_text(int text_op, const char* value,
                                       size_t value_size, int case_insensitive);
/* The same on the value of the attribute `key` ("" if it is missing). */
FBMA_API fbma_filter* fbma_filter_attribute(const char* key, int text_op,
                                            const char* value,
                                            size_t value_size,
                                            int case_insensitive);
/* key: an attribute, or NULL for the raw record. */
FBMA_API fbma_filter* fbma_filter_regex(const char* key, const char* pattern,
                                        int case_insensitive);
FBMA_API fbma_filter* fbma_filter_and(const fbma_filter* a,
                                      const fbma_filter* b);
FBMA_API fbma_filter* fbma_filter_or(const fbma_filter* a,
                                     const fbma_filter* b);
FBMA_API fbma_filter* fbma_filter_not(const fbma_filter* a);
FBMA_API void fbma_filter_destroy(fbma_filter* f);

/* The paging styles (fbma::Paging::Kind). */
typedef enum fbma_paging {
  FBMA_PAGING_NONE = 0,
  FBMA_PAGING_PAGE_NUMBER = 1,
  FBMA_PAGING_OFFSET = 2,
  FBMA_PAGING_NEXT_TOKEN = 3,
  FBMA_PAGING_NEXT_URL = 4,
  FBMA_PAGING_LINK_HEADER = 5
} fbma_paging;

/* What a response body holds (fbma::BodyFormat). */
typedef enum fbma_format {
  FBMA_FORMAT_JSON = 0,
  FBMA_FORMAT_NDJSON = 1
} fbma_format;

typedef struct fbma_name_value {
  const char* name;
  const char* value;
} fbma_name_value;

/* The fields of fbma::SourceSpec; see fbma.h for each. NULL strings are
 * empty. */
typedef struct fbma_source {
  const char* url;
  const fbma_name_value* query;
  size_t query_count;
  const fbma_name_value* headers;
  size_t header_count;
  const char* const* allowed_hosts;
  size_t allowed_host_count;
  const char* const* http_hosts;
  size_t http_host_count;
  const char* ca_file;
  const char* proxy;
  const char* proxy_authorization;
  int format; /* fbma_format */
  const char* records;
  int paging; /* fbma_paging */
  const char* paging_param;
  int64_t paging_first; /* 1 after fbma_source_init. */
  const char* paging_size_param;
  int64_t paging_size;
  const char* paging_token_pointer;
  const fbma_name_value* fields; /* name and JSON pointer */
  size_t field_count;
  const char* time_field;
  int time_unit; /* fbma_time_unit */
  int time_offset_minutes;
  const char* cursor_field;
  const char* id_field;
  const char* cursor_param;
} fbma_source;

FBMA_API void fbma_source_init(fbma_source* source);

/* The fields of fbma::Limits; fbma_limits_init sets its defaults. */
typedef struct fbma_limits {
  uint32_t max_pages;
  uint64_t max_page_bytes;
  uint64_t max_records;
  uint32_t connect_timeout_ms;
  uint32_t request_timeout_ms;
  uint32_t max_tries;
  uint32_t max_retry_wait_ms;
  uint32_t max_cursor_ids;
} fbma_limits;

FBMA_API void fbma_limits_init(fbma_limits* limits);

/* limits may be NULL (the defaults). filter may be NULL (keep every
 * record). tags: up to 63 match tags; probes: up to 4096 (an explain
 * session). raw: fbma_raw. */
FBMA_API fbma_status
fbma_session_create(const fbma_context* ctx, const fbma_source* source,
                    const fbma_limits* limits, const fbma_filter* filter,
                    const fbma_filter* const* tags, size_t tag_count,
                    const fbma_filter* const* probes, size_t probe_count,
                    int raw, fbma_session** out);
FBMA_API void fbma_session_destroy(fbma_session* s);

typedef struct fbma_read_request {
  const char* after; /* A cursor token from fbma_results_cursor, as it is;
                        used when has_after is non-zero. */
  size_t after_size;
  int has_after;
  uint32_t input_index;
} fbma_read_request;

FBMA_API void fbma_read_request_init(fbma_read_request* request);

/* Zero-copy columnar batch view: the same layout as the other fbm
 * libraries' batch views. */
typedef struct fbma_span {
  uint32_t offset; /* bit 31 set: offset in heap; clear: offset in base */
  uint32_t length;
} fbma_span;

typedef struct fbma_attr_span {
  fbma_span key;
  fbma_span value;
} fbma_attr_span;

typedef struct fbma_batch_view {
  size_t count; /* <= 4096 */
  uint32_t input_index;
  const int64_t* timestamps_ns;     /* [count] */
  const uint16_t* time_flags;       /* [count] */
  const uint8_t* record_flags;      /* [count] */
  const fbma_span* raw;             /* [count] */
  const uint64_t* byte_offsets;     /* [count] */
  const uint64_t* line_numbers;     /* [count] */
  const uint32_t* attr_begin;       /* [count] */
  const uint32_t* attr_count;       /* [count] */
  const fbma_attr_span* attributes; /* [attribute_total] */
  size_t attribute_total;
  const char* base; /* always NULL: records own all their text */
  const char* heap; /* owned span buffer */
} fbma_batch_view;

/* Called with each batch of kept records, in the order the API sent them; the
 * view and the arrays are valid during the call only. tags: one mask per
 * record, or NULL without tags. probes: probe_words words per record, or NULL.
 */
typedef fbma_action (*fbma_batch_fn)(void* user, const fbma_batch_view* view,
                                     const uint64_t* tags,
                                     const uint64_t* probes,
                                     size_t probe_words);

/* Reads and collects. request may be NULL (read everything). Never NULL
 * except out of memory; check fbma_results_status. */
FBMA_API fbma_results* fbma_session_read(const fbma_session* s,
                                         const fbma_read_request* request);
/* Reads and hands each batch to fn; the results then hold counters and the
 * cursor only. */
FBMA_API fbma_results* fbma_session_read_each(const fbma_session* s,
                                              const fbma_read_request* request,
                                              fbma_batch_fn fn, void* user);

FBMA_API fbma_status fbma_results_status(const fbma_results* r);
/* What went wrong for a failed read, else empty. Never holds a header
 * value or a query string. */
FBMA_API fbma_str fbma_results_error(const fbma_results* r);
/* The HTTP status of the request that failed, else 0. */
FBMA_API int fbma_results_http_status(const fbma_results* r);
FBMA_API uint32_t fbma_results_pages(const fbma_results* r);
FBMA_API uint32_t fbma_results_requests(const fbma_results* r);
FBMA_API uint64_t fbma_results_bytes(const fbma_results* r);
FBMA_API uint64_t fbma_results_records_seen(const fbma_results* r);
FBMA_API uint64_t fbma_results_records_old(const fbma_results* r);
FBMA_API uint64_t fbma_results_records_matched(const fbma_results* r);
FBMA_API uint64_t fbma_results_records_tagged(const fbma_results* r);
FBMA_API uint64_t fbma_results_bad_times(const fbma_results* r);
FBMA_API uint64_t fbma_results_records_without_cursor(const fbma_results* r);
/* 1 and *out set to the cursor token when the read has one, else 0 (no
 * cursor field, no cursor values, or a read that did not finish). Store it
 * as an opaque string and pass it back as fbma_read_request.after. */
FBMA_API int fbma_results_cursor(const fbma_results* r, fbma_str* out);
FBMA_API size_t fbma_results_batch_count(const fbma_results* r);
FBMA_API fbma_status fbma_results_batch(const fbma_results* r,
                                        size_t batch_index,
                                        fbma_batch_view* out);
/* The tag masks of a batch ([count] of its view), or NULL without tags. */
FBMA_API const uint64_t* fbma_results_batch_tags(const fbma_results* r,
                                                 size_t batch_index);
/* Explain sessions: the probe bits of a batch, *words per record. NULL and
 * *words = 0 otherwise. */
FBMA_API const uint64_t* fbma_results_batch_probes(const fbma_results* r,
                                                   size_t batch_index,
                                                   size_t* words);
FBMA_API void fbma_results_destroy(fbma_results* r);

#ifdef __cplusplus
}
#endif

#endif /* FBMA_INCLUDE_FBMA_FBMA_C_H_ */
