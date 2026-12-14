// Author: Ioannis Brant-Ioannidis

// The C API over the C++ API.

#include "fbma/fbma_c.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <vector>

#include "fbma/fbma.h"
#include "src/license/license.h"

static_assert(sizeof(fbma_span) == sizeof(fbma::Span));
static_assert(offsetof(fbma_span, offset) == offsetof(fbma::Span, offset));
static_assert(offsetof(fbma_span, length) == offsetof(fbma::Span, length));
static_assert(sizeof(fbma_attr_span) == sizeof(fbma::AttrSpan));
static_assert(offsetof(fbma_attr_span, key) == offsetof(fbma::AttrSpan, key));
static_assert(offsetof(fbma_attr_span, value) ==
              offsetof(fbma::AttrSpan, value));
static_assert(FBMA_SOURCE_ERROR ==
              static_cast<int>(fbma::StatusCode::kSourceError));
static_assert(FBMA_LICENSE_STATE_EXPIRED ==
              static_cast<int>(fbma::LicenseState::kExpired));
static_assert(FBMA_RAW_NONE == static_cast<int>(fbma::RawText::kNone));
static_assert(FBMA_TIME_NANOSECONDS ==
              static_cast<int>(fbma::TimeUnit::kNanoseconds));
static_assert(FBMA_STOP_ALL == static_cast<int>(fbma::Action::kStopAll));
static_assert(FBMA_PAGING_LINK_HEADER ==
              static_cast<int>(fbma::Paging::kLinkHeader));
static_assert(FBMA_FORMAT_NDJSON == static_cast<int>(fbma::BodyFormat::kNdjson));

struct fbma_context {
  fbma::Context ctx;
  explicit fbma_context(const fbma::ContextOptions& options) : ctx(options) {}
};

struct fbma_filter {
  fbma::Filter f;
};

struct fbma_session {
  std::unique_ptr<fbma::Session> s;
};

struct fbma_results {
  fbma::Results r;
};

namespace {

fbma_status ToC(const fbma::Status& s) {
  return static_cast<fbma_status>(s.code());
}

void CopyCString(char* dst, size_t dst_size, std::string_view src) {
  if (dst_size == 0) return;
  const size_t n = std::min(src.size(), dst_size - 1);
  if (n > 0) std::memcpy(dst, src.data(), n);
  dst[n] = '\0';
}

void ToCLicenseInfo(const fbma::LicenseInfo& info, fbma_license_info& c) {
  c.state = static_cast<int32_t>(info.state);
  c.usable = info.usable ? 1 : 0;
  c.in_grace = info.in_grace ? 1 : 0;
  c.expiring_soon = info.expiring_soon ? 1 : 0;
  c.status = ToC(info.status);
  c.max_major = info.max_major;
  c.expires_at = info.expires_at;
  c.grace_ends_at = info.grace_ends_at;
  CopyCString(c.customer, sizeof(c.customer), info.customer);
  CopyCString(c.license_id, sizeof(c.license_id), info.license_id);
}

std::string Text(const char* s) { return s != nullptr ? s : ""; }

fbma::FieldRef Where(const char* key) {
  return key == nullptr ? fbma::FieldRef::Raw() : fbma::FieldRef::Attr(key);
}

fbma::Case CaseOf(int ci) {
  return ci != 0 ? fbma::Case::kInsensitive : fbma::Case::kSensitive;
}

fbma_filter* Wrap(fbma::Filter f) {
  return new (std::nothrow) fbma_filter{std::move(f)};
}

fbma::ReadRequest ToRequest(const fbma_read_request* r) {
  fbma::ReadRequest req;
  if (r == nullptr) return req;
  if (r->has_after != 0) {
    req.after = r->after != nullptr ? std::string(r->after, r->after_size)
                                    : std::string();
  }
  req.input_index = r->input_index;
  return req;
}

void ToView(const fbma::RecordBatch& b, fbma_batch_view* v) {
  v->count = b.size();
  v->input_index = b.input_index();
  v->timestamps_ns = b.timestamps_data();
  v->time_flags = b.time_flags_data();
  v->record_flags = b.flags_data();
  v->raw = reinterpret_cast<const fbma_span*>(b.raw_data());
  v->byte_offsets = b.byte_offsets_data();
  v->line_numbers = b.line_numbers_data();
  v->attr_begin = b.attr_begin_data();
  v->attr_count = b.attr_count_data();
  v->attributes = reinterpret_cast<const fbma_attr_span*>(b.attrs_data());
  v->attribute_total = b.attribute_total();
  v->base = nullptr;
  v->heap = b.heap_data();
}

}  // namespace

extern "C" {

const char* fbma_version(void) { return "4.0.0"; }

int fbma_attest(const uint8_t nonce[32], uint8_t out_mac[64]) {
  return fbma::license::Attest(fbma_version(), nonce, out_mac)
             ? FBMA_OK
             : FBMA_INVALID_ARGUMENT;
}

const char* fbma_status_name(fbma_status status) {
  static const char* const kNames[] = {"Ok",
                                       "InvalidArgument",
                                       "NotFound",
                                       "OutOfMemory",
                                       "Io",
                                       "Truncated",
                                       "Corrupt",
                                       "ChecksumMismatch",
                                       "Unsupported",
                                       "LimitExceeded",
                                       "Cancelled",
                                       "Aborted",
                                       "DecoderFailed",
                                       "LicenseMissing",
                                       "LicenseInvalid",
                                       "LicenseExpired",
                                       "SourceError"};
  const unsigned i = static_cast<unsigned>(status);
  return i < sizeof(kNames) / sizeof(kNames[0]) ? kNames[i] : "Unknown";
}

void fbma_context_options_init(fbma_context_options* o) {
  *o = fbma_context_options{};
}

fbma_context* fbma_context_create_with(const fbma_context_options* options) {
  fbma::ContextOptions o;
  if (options != nullptr) {
    o.license_path = Text(options->license_path);
    o.license_text = Text(options->license_text);
  }
  return new (std::nothrow) fbma_context(o);
}

fbma_status fbma_context_license_info(const fbma_context* ctx,
                                      fbma_license_info* out) {
  if (ctx == nullptr || out == nullptr) return FBMA_INVALID_ARGUMENT;
  fbma_license_info c = {};
  const size_t n = std::min<size_t>(out->size, sizeof(c));
  c.size = out->size;
  ToCLicenseInfo(ctx->ctx.license_info(), c);
  std::memcpy(out, &c, n);
  return FBMA_OK;
}

fbma_status fbma_verify_license(const char* token, fbma_license_info* out) {
  if (out == nullptr) return FBMA_INVALID_ARGUMENT;
  fbma_license_info c = {};
  const size_t n = std::min<size_t>(out->size, sizeof(c));
  c.size = out->size;
  ToCLicenseInfo(fbma::VerifyLicense(token != nullptr ? std::string_view(token)
                                                      : std::string_view()),
                 c);
  std::memcpy(out, &c, n);
  return FBMA_OK;
}

void fbma_context_destroy(fbma_context* ctx) { delete ctx; }

fbma_filter* fbma_filter_all(void) { return Wrap(fbma::Filter::All()); }

fbma_filter* fbma_filter_time_range(int64_t from_ns, int64_t to_ns) {
  return Wrap(fbma::Filter::TimeRange(from_ns, to_ns));
}

fbma_filter* fbma_filter_none(void) { return Wrap(fbma::Filter::None()); }

fbma_filter* fbma_filter_text(int text_op, const char* value, size_t value_size,
                              int case_insensitive) {
  if (text_op < 0 || text_op > 3) return nullptr;
  return Wrap(fbma::Filter::Text(
      fbma::FieldRef::Raw(), static_cast<fbma::TextOp>(text_op),
      std::string_view(value, value_size), CaseOf(case_insensitive)));
}

fbma_filter* fbma_filter_attribute(const char* key, int text_op,
                                   const char* value, size_t value_size,
                                   int case_insensitive) {
  if (key == nullptr || text_op < 0 || text_op > 3) return nullptr;
  return Wrap(fbma::Filter::Text(
      fbma::FieldRef::Attr(key), static_cast<fbma::TextOp>(text_op),
      std::string_view(value, value_size), CaseOf(case_insensitive)));
}

fbma_filter* fbma_filter_regex(const char* key, const char* pattern,
                               int case_insensitive) {
  if (pattern == nullptr) return nullptr;
  return Wrap(
      fbma::Filter::Regex(pattern, Where(key), CaseOf(case_insensitive)));
}

fbma_filter* fbma_filter_and(const fbma_filter* a, const fbma_filter* b) {
  if (a == nullptr || b == nullptr) return nullptr;
  return Wrap(a->f && b->f);
}

fbma_filter* fbma_filter_or(const fbma_filter* a, const fbma_filter* b) {
  if (a == nullptr || b == nullptr) return nullptr;
  return Wrap(a->f || b->f);
}

fbma_filter* fbma_filter_not(const fbma_filter* a) {
  if (a == nullptr) return nullptr;
  return Wrap(!a->f);
}

void fbma_filter_destroy(fbma_filter* f) { delete f; }

void fbma_source_init(fbma_source* source) {
  *source = fbma_source{};
  source->paging_first = 1;
}

void fbma_limits_init(fbma_limits* limits) {
  const fbma::Limits d;
  limits->max_pages = d.max_pages;
  limits->max_page_bytes = d.max_page_bytes;
  limits->max_records = d.max_records;
  limits->connect_timeout_ms = d.connect_timeout_ms;
  limits->request_timeout_ms = d.request_timeout_ms;
  limits->max_tries = d.max_tries;
  limits->max_retry_wait_ms = d.max_retry_wait_ms;
  limits->max_cursor_ids = d.max_cursor_ids;
}

namespace {

bool Pairs(const fbma_name_value* p, size_t n,
           std::vector<fbma::NameValue>* out) {
  if (n != 0 && p == nullptr) return false;
  for (size_t i = 0; i < n; ++i) {
    if (p[i].name == nullptr) return false;
    out->push_back({p[i].name, Text(p[i].value)});
  }
  return true;
}

bool Strings(const char* const* p, size_t n, std::vector<std::string>* out) {
  if (n != 0 && p == nullptr) return false;
  for (size_t i = 0; i < n; ++i) {
    if (p[i] == nullptr) return false;
    out->emplace_back(p[i]);
  }
  return true;
}

}  // namespace

fbma_status fbma_session_create(const fbma_context* ctx,
                                const fbma_source* source,
                                const fbma_limits* limits,
                                const fbma_filter* filter,
                                const fbma_filter* const* tags,
                                size_t tag_count,
                                const fbma_filter* const* probes,
                                size_t probe_count, int raw,
                                fbma_session** out) {
  if (ctx == nullptr || source == nullptr || out == nullptr ||
      (tag_count != 0 && tags == nullptr) ||
      (probe_count != 0 && probes == nullptr) || raw < FBMA_RAW_JSON ||
      raw > FBMA_RAW_NONE || source->time_unit < FBMA_TIME_SECONDS ||
      source->time_unit > FBMA_TIME_NANOSECONDS ||
      source->format < FBMA_FORMAT_JSON ||
      source->format > FBMA_FORMAT_NDJSON ||
      source->paging < FBMA_PAGING_NONE ||
      source->paging > FBMA_PAGING_LINK_HEADER) {
    return FBMA_INVALID_ARGUMENT;
  }
  *out = nullptr;
  fbma::SessionSpec spec;
  fbma::SourceSpec& s = spec.source;
  s.url = Text(source->url);
  if (!Pairs(source->query, source->query_count, &s.query) ||
      !Pairs(source->headers, source->header_count, &s.headers) ||
      !Pairs(source->fields, source->field_count, &s.fields) ||
      !Strings(source->allowed_hosts, source->allowed_host_count,
               &s.allowed_hosts) ||
      !Strings(source->http_hosts, source->http_host_count, &s.http_hosts)) {
    return FBMA_INVALID_ARGUMENT;
  }
  s.ca_file = Text(source->ca_file);
  s.proxy = Text(source->proxy);
  s.proxy_authorization = Text(source->proxy_authorization);
  s.format = static_cast<fbma::BodyFormat>(source->format);
  s.records = Text(source->records);
  s.paging.kind = static_cast<fbma::Paging::Kind>(source->paging);
  s.paging.param = Text(source->paging_param);
  s.paging.first = source->paging_first;
  s.paging.size_param = Text(source->paging_size_param);
  s.paging.size = source->paging_size;
  s.paging.token_pointer = Text(source->paging_token_pointer);
  s.time_field = Text(source->time_field);
  s.time_unit = static_cast<fbma::TimeUnit>(source->time_unit);
  s.time_offset_minutes = source->time_offset_minutes;
  s.cursor_field = Text(source->cursor_field);
  s.id_field = Text(source->id_field);
  s.cursor_param = Text(source->cursor_param);
  if (limits != nullptr) {
    fbma::Limits& l = spec.limits;
    l.max_pages = limits->max_pages;
    l.max_page_bytes = limits->max_page_bytes;
    l.max_records = limits->max_records;
    l.connect_timeout_ms = limits->connect_timeout_ms;
    l.request_timeout_ms = limits->request_timeout_ms;
    l.max_tries = limits->max_tries;
    l.max_retry_wait_ms = limits->max_retry_wait_ms;
    l.max_cursor_ids = limits->max_cursor_ids;
  }
  if (filter != nullptr) spec.filter = filter->f;
  for (size_t i = 0; i < tag_count; ++i) {
    if (tags[i] == nullptr) return FBMA_INVALID_ARGUMENT;
    spec.tags.push_back(tags[i]->f);
  }
  for (size_t i = 0; i < probe_count; ++i) {
    if (probes[i] == nullptr) return FBMA_INVALID_ARGUMENT;
    spec.probes.push_back(probes[i]->f);
  }
  spec.raw = static_cast<fbma::RawText>(raw);
  fbma::Result<std::unique_ptr<fbma::Session>> session =
      fbma::Session::Create(ctx->ctx, std::move(spec));
  if (!session.ok()) return ToC(session.status());
  *out = new (std::nothrow) fbma_session{std::move(*session)};
  return *out != nullptr ? FBMA_OK : FBMA_OUT_OF_MEMORY;
}

void fbma_session_destroy(fbma_session* s) { delete s; }

void fbma_read_request_init(fbma_read_request* request) {
  *request = fbma_read_request{};
}

fbma_results* fbma_session_read(const fbma_session* s,
                                const fbma_read_request* request) {
  if (s == nullptr) return nullptr;
  return new (std::nothrow) fbma_results{s->s->Read(ToRequest(request))};
}

fbma_results* fbma_session_read_each(const fbma_session* s,
                                     const fbma_read_request* request,
                                     fbma_batch_fn fn, void* user) {
  if (s == nullptr || fn == nullptr) return nullptr;
  fbma::Results r = s->s->Read(
      ToRequest(request), [fn, user](const fbma::RecordBatch& b) {
        fbma_batch_view v;
        ToView(b, &v);
        const auto tags = b.tag_masks();
        const auto probes = b.probes();
        return static_cast<fbma::Action>(
            fn(user, &v, tags.empty() ? nullptr : tags.data(),
               probes.empty() ? nullptr : probes.data(), b.probe_words()));
      });
  return new (std::nothrow) fbma_results{std::move(r)};
}

fbma_status fbma_results_status(const fbma_results* r) {
  return r != nullptr ? ToC(r->r.status()) : FBMA_INVALID_ARGUMENT;
}

fbma_str fbma_results_error(const fbma_results* r) {
  if (r == nullptr) return fbma_str{nullptr, 0};
  return fbma_str{r->r.error().data(), r->r.error().size()};
}

int fbma_results_http_status(const fbma_results* r) {
  return r != nullptr ? r->r.http_status() : 0;
}
uint32_t fbma_results_pages(const fbma_results* r) {
  return r != nullptr ? r->r.pages() : 0;
}
uint32_t fbma_results_requests(const fbma_results* r) {
  return r != nullptr ? r->r.requests() : 0;
}
uint64_t fbma_results_bytes(const fbma_results* r) {
  return r != nullptr ? r->r.bytes() : 0;
}
uint64_t fbma_results_records_seen(const fbma_results* r) {
  return r != nullptr ? r->r.records_seen() : 0;
}
uint64_t fbma_results_records_old(const fbma_results* r) {
  return r != nullptr ? r->r.records_old() : 0;
}
uint64_t fbma_results_records_matched(const fbma_results* r) {
  return r != nullptr ? r->r.records_matched() : 0;
}
uint64_t fbma_results_records_tagged(const fbma_results* r) {
  return r != nullptr ? r->r.records_tagged() : 0;
}
uint64_t fbma_results_bad_times(const fbma_results* r) {
  return r != nullptr ? r->r.bad_times() : 0;
}
uint64_t fbma_results_records_without_cursor(const fbma_results* r) {
  return r != nullptr ? r->r.records_without_cursor() : 0;
}

int fbma_results_cursor(const fbma_results* r, fbma_str* out) {
  if (r == nullptr || out == nullptr || !r->r.cursor().has_value()) return 0;
  const std::string& c = *r->r.cursor();
  *out = fbma_str{c.data(), c.size()};
  return 1;
}

size_t fbma_results_batch_count(const fbma_results* r) {
  return r != nullptr ? r->r.batches().size() : 0;
}

fbma_status fbma_results_batch(const fbma_results* r, size_t batch_index,
                               fbma_batch_view* out) {
  if (r == nullptr || out == nullptr ||
      batch_index >= r->r.batches().size()) {
    return FBMA_INVALID_ARGUMENT;
  }
  ToView(r->r.batches()[batch_index], out);
  return FBMA_OK;
}

const uint64_t* fbma_results_batch_tags(const fbma_results* r,
                                        size_t batch_index) {
  if (r == nullptr || batch_index >= r->r.batches().size()) return nullptr;
  const auto tags = r->r.batches()[batch_index].tag_masks();
  return tags.empty() ? nullptr : tags.data();
}

const uint64_t* fbma_results_batch_probes(const fbma_results* r,
                                          size_t batch_index, size_t* words) {
  if (words != nullptr) *words = 0;
  if (r == nullptr || words == nullptr ||
      batch_index >= r->r.batches().size()) {
    return nullptr;
  }
  const fbma::RecordBatch& b = r->r.batches()[batch_index];
  if (b.probes().empty()) return nullptr;
  *words = b.probe_words();
  return b.probes().data();
}

void fbma_results_destroy(fbma_results* r) { delete r; }

}  // extern "C"
