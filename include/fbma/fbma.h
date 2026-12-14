// Author: Ioannis Brant-Ioannidis

// fbma reads records from web APIs that answer with JSON: it requests the
// pages, finds the records in each, and returns them as records: a
// timestamp plus key/value attributes, in columnar batches.
//
//   fbma::Context ctx;
//   fbma::SessionSpec spec;
//   spec.source.url = "https://api.example/v1/orders";
//   spec.source.headers = {{"Authorization", "Bearer " + token}};
//   spec.source.allowed_hosts = {"api.example"};
//   spec.source.records = "/data";
//   spec.source.paging = {.kind = fbma::Paging::kNextToken,
//                         .token_pointer = "/next", .param = "cursor"};
//   spec.source.time_field = "/created_at";
//   spec.filter = fbma::Filter::AttrEquals("status", "failed");
//   auto session = fbma::Session::Create(ctx, std::move(spec));
//   fbma::Results r = (*session)->Read();
//
// A Session is immutable and thread-safe. Each Read makes its own
// requests, so reads may run at the same time.

#ifndef FBMA_INCLUDE_FBMA_FBMA_H_
#define FBMA_INCLUDE_FBMA_FBMA_H_

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "fbma/export.h"
#include "fbma/filter.h"
#include "fbma/record.h"
#include "fbma/status.h"

namespace fbma {

inline constexpr int kVersionMajor = 4;
inline constexpr int kVersionMinor = 0;
inline constexpr int kVersionPatch = 0;

FBMA_API std::string_view Version();


// ---------------------------------------------------------------------------
// Licensing
// ---------------------------------------------------------------------------

enum class LicenseState : uint8_t {
  kValid = 0,
  kExpiringSoon = 1,
  kGracePeriod = 2,
  kMissing = 3,
  kInvalidFormat = 4,
  kUnknownKey = 5,
  kInvalidSignature = 6,
  kWrongProduct = 7,
  kUnsupportedVersion = 8,
  kRevoked = 9,
  kClockSkew = 10,
  kNotYetValid = 11,
  kExpired = 12,
};

struct LicenseInfo {
  LicenseState state = LicenseState::kMissing;
  bool usable = false;
  bool in_grace = false;
  bool expiring_soon = false;
  int64_t expires_at = 0;     // UTC epoch seconds; 0 = perpetual.
  int64_t grace_ends_at = 0;  // UTC epoch seconds; 0 = none/perpetual.
  int max_major = 0;
  std::string customer;
  std::string license_id;
  Status status;
};

FBMA_API LicenseInfo VerifyLicense(std::string_view token);

// ---------------------------------------------------------------------------
// Context
// ---------------------------------------------------------------------------

struct ContextOptions {
  // Optional explicit license file path or raw FBM1 token text. When both
  // are empty, fbma checks FBMA_LICENSE, FBMA_LICENSE_FILE, and standard
  // paths.
  std::string license_path;
  std::string license_text;
};

// Verifies the license once. Create one and reuse it. Thread-safe.
class FBMA_API Context {
 public:
  explicit Context(ContextOptions options = {});
  ~Context();
  Context(const Context&) = delete;
  Context& operator=(const Context&) = delete;

  LicenseInfo license_info() const;
  Status license_status() const;

  struct Impl;
  Impl* impl() const { return impl_.get(); }

 private:
  std::unique_ptr<Impl> impl_;
};

// ---------------------------------------------------------------------------
// Sessions
// ---------------------------------------------------------------------------

// What the raw text of a record is.
enum class RawText : uint8_t {
  // The record's JSON exactly as the API sent it.
  kJson,
  // No raw text. A filter, tag or probe that reads the raw text is refused.
  kNone,
};

// The unit of a time stored as a number.
enum class TimeUnit : uint8_t { kSeconds, kMilliseconds, kMicroseconds,
                                kNanoseconds };

// What the response body holds.
enum class BodyFormat : uint8_t {
  // One JSON document; the records are the array at SourceSpec::records.
  kJson,
  // One JSON value per line (NDJSON, JSON Lines); each line is a record.
  kNdjson,
};

// A name and a value: a header or a query parameter.
struct NameValue {
  std::string name;
  std::string value;
};

// How to get the next page. Every page is a GET to the same origin
// (scheme, host and port) as SourceSpec::url.
struct Paging {
  enum Kind : uint8_t {
    // One request.
    kNone,
    // `param` = 1, 2, 3, ... (from `first`). Ends at a page with no
    // records, or fewer than `size` when `size` is set.
    kPageNumber,
    // `param` = 0, n1, n1 + n2, ... (records so far). Ends like kPageNumber.
    kOffset,
    // The body holds a token at `token_pointer`; the next request sends it
    // as `param`. Ends when the token is missing, null or "".
    kNextToken,
    // The body holds the next page's URL at `token_pointer` (absolute, or
    // relative to the page's URL). Ends when it is missing, null or "".
    kNextUrl,
    // The next page's URL is the Link header's rel="next". Ends without one.
    kLinkHeader,
  };
  Kind kind = kNone;
  std::string param;
  int64_t first = 1;
  // With kPageNumber or kOffset: sent as `size_param` when both are set.
  std::string size_param;
  int64_t size = 0;
  // A JSON pointer into the body ("/meta/next").
  std::string token_pointer;
};

// Where the records come from.
struct SourceSpec {
  // The first page: an https URL, or http for a host in http_hosts. Its
  // query string is kept; `query` is added to it.
  std::string url;
  // Query parameters for every page. Values may be secrets: fbma never
  // writes a query string into an error or a log.
  std::vector<NameValue> query;
  // Request headers for every page, for example Authorization. Values may
  // be secrets: fbma never writes them anywhere.
  std::vector<NameValue> headers;

  // Hosts fbma may request, as "host", "host:port", "[ipv6]" or
  // "[ipv6]:port" (a host alone allows any port). The url's host must be
  // one of them, and so must every next page's. Required.
  std::vector<std::string> allowed_hosts;
  // Hosts that may also be requested over plain http, for internal
  // services without TLS. Each must be in allowed_hosts too.
  std::vector<std::string> http_hosts;
  // A PEM file of certificate authorities to trust instead of the
  // system's, for the API and for an https proxy. Empty: the system's.
  std::string ca_file;

  // An HTTP proxy every request goes through, for networks that allow
  // outgoing traffic only through one: "http://proxy:3128" or
  // "https://proxy:3128". Empty: no proxy (fbma never reads HTTPS_PROXY,
  // NO_PROXY or the like). Every request is tunnelled with CONNECT, so TLS
  // runs from fbma to the API and the proxy sees only host and port. The
  // allow-list, origin and redirect rules stay; the address check then
  // applies to the proxy, which resolves the API's host itself.
  std::string proxy;
  // Sent to the proxy only, never to the API: the value of
  // Proxy-Authorization ("Basic ..."). A secret: never written anywhere.
  std::string proxy_authorization;

  BodyFormat format = BodyFormat::kJson;
  // A JSON pointer to the array of records ("/data/items"). Empty: the
  // body itself is the array. Not used with kNdjson.
  std::string records;
  Paging paging;

  // The fields that become attributes: a name and a JSON pointer into the
  // record ({"user", "/user/name"}). Empty: every top-level field, under
  // its own key.
  std::vector<NameValue> fields;

  // A JSON pointer to the record's time ("/created_at"). Empty: records
  // have no time.
  std::string time_field;
  // For a time stored as a number.
  TimeUnit time_unit = TimeUnit::kSeconds;
  // For times written without a zone: minutes east of UTC.
  int time_offset_minutes = 0;

  // A JSON pointer to a value that grows with every new or changed record
  // ("/updated_at", "/id"). With it, Results::cursor() is a token for the
  // largest value read, and a read after that token keeps only newer
  // records (see ReadRequest::after). Needs id_field.
  std::string cursor_field;
  // A JSON pointer to the record's id: records that share the largest
  // cursor value are told apart by it.
  std::string id_field;
  // Optional: the query parameter that tells the API to start at the
  // stored cursor value ("since", "updated_after"). The value is sent as
  // the API wrote it. Without it the API returns everything and fbma
  // drops what is not newer.
  std::string cursor_param;
};

// Limits on one read. A read that reaches one stops with kLimitExceeded.
struct Limits {
  uint32_t max_pages = 10000;
  // Bytes of one page's body, after decompression. At most 256 MiB.
  uint64_t max_page_bytes = uint64_t{64} << 20;
  // Records in one read (before filtering). 0: no limit.
  uint64_t max_records = 0;
  uint32_t connect_timeout_ms = 10000;
  // One request, from start to the last byte.
  uint32_t request_timeout_ms = 60000;
  // Tries for a page that failed with a network error, 429 or 5xx. Each
  // waits longer; 429 and 503 wait for Retry-After, at most
  // max_retry_wait_ms.
  uint32_t max_tries = 4;
  uint32_t max_retry_wait_ms = 60000;
  // Ids kept in a cursor token (records that share its value).
  uint32_t max_cursor_ids = 10000;
};

// The most match tags a session takes (bits 1-63 of a tag mask).
inline constexpr size_t kMaxTags = 63;
// The most probes an explain session takes.
inline constexpr size_t kMaxProbes = 4096;

struct SessionSpec {
  SourceSpec source;
  Limits limits;
  // Records that pass are kept. All() keeps every record.
  Filter filter;
  // Match tags: more filters tested on every record next to `filter`. A
  // record is kept when the filter or any tag passes; its tag mask says
  // which.
  std::vector<Filter> tags;
  // Explain sessions: every record is kept, and each record says which
  // probes it passed.
  std::vector<Filter> probes;
  RawText raw = RawText::kJson;
};

// What to read.
struct ReadRequest {
  // Read only records newer than this cursor: a token from
  // Results::cursor(), passed back as it is (needs
  // SourceSpec::cursor_field). Anything else is kInvalidArgument. Empty:
  // everything.
  std::optional<std::string> after;
  // Copied into every batch as its input index.
  uint32_t input_index = 0;
};

// Same values as the other fbm libraries.
enum class Action : uint8_t {
  kContinue,
  kStopAll = 3,  // Stop the read.
};

// Called with each batch of kept records, in the order the API sent them.
// The batch is valid during the call only.
using BatchCallback = std::function<Action(const RecordBatch& batch)>;

// The outcome of one read.
class FBMA_API Results {
 public:
  // Not OK when the read failed: a bad session, no license, a limit, or
  // the API failed (kSourceError; see error()).
  const Status& status() const { return status_; }
  bool ok() const { return status_.ok(); }
  // What went wrong, for a failed read. Never holds a header value or a
  // query string.
  const std::string& error() const { return error_; }
  // The HTTP status of the request that failed, else 0.
  int http_status() const { return http_status_; }

  uint32_t pages() const { return pages_; }
  // Requests sent, retries included.
  uint32_t requests() const { return requests_; }
  // Body bytes received, after decompression.
  uint64_t bytes() const { return bytes_; }

  // Records found in the pages.
  uint64_t records_seen() const { return seen_; }
  // Records dropped because they were not newer than ReadRequest::after.
  uint64_t records_old() const { return old_; }
  // Records that passed the filter.
  uint64_t records_matched() const { return matched_; }
  // Records kept only because a match tag passed (not in records_matched).
  uint64_t records_tagged() const { return tagged_; }
  // Records whose time could not be read; they are kept without a time.
  uint64_t bad_times() const { return bad_times_; }
  // Records without a cursor value or id; kept, but they do not move the
  // cursor, so they come back in the next read.
  uint64_t records_without_cursor() const { return no_cursor_; }

  // A token for the largest cursor value read, filtered or not, and the
  // ids of the records that have it. Store it as an opaque string and
  // pass it back as ReadRequest::after. Set only when the read went
  // through every page without an error or a stop. When no record had a
  // cursor value it is the token the read started after (none for a read
  // from the start).
  const std::optional<std::string>& cursor() const { return cursor_; }

  // The kept records (empty in callback mode).
  const std::vector<RecordBatch>& batches() const { return batches_; }
  size_t record_count() const;

 private:
  friend class ResultsAccess;
  Status status_;
  std::string error_;
  int http_status_ = 0;
  uint32_t pages_ = 0, requests_ = 0;
  uint64_t bytes_ = 0;
  uint64_t seen_ = 0, old_ = 0, matched_ = 0, tagged_ = 0, bad_times_ = 0,
           no_cursor_ = 0;
  std::optional<std::string> cursor_;
  std::vector<RecordBatch> batches_;
};

class FBMA_API Session {
 public:
  // Checks the spec and compiles the filters. Sends nothing.
  static Result<std::unique_ptr<Session>> Create(const Context& ctx,
                                                 SessionSpec spec);
  ~Session();
  Session(const Session&) = delete;
  Session& operator=(const Session&) = delete;

  // Reads every page and collects every kept record.
  Results Read(const ReadRequest& request = {}) const;
  // Reads and hands each batch to `on_batch`; Results then has counters
  // and the cursor only.
  Results Read(const ReadRequest& request, const BatchCallback& on_batch) const;

  struct Impl;

 private:
  explicit Session(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> impl_;
};

}  // namespace fbma

#endif  // FBMA_INCLUDE_FBMA_FBMA_H_
