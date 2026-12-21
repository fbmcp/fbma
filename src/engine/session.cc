// Author: Ioannis Brant-Ioannidis

// Context, Session and the read loop.
//
// A read runs on two threads. The fetcher requests the pages one after
// another and works out the next page from each; the reading thread turns
// each page into records while the fetcher already waits for the next
// one. Each record's JSON is copied into the batch's buffer once, with the
// attribute values pointing into it where no unescaping was needed; the
// time is read, and the filter decides at once whether the record stays.
// A batch holds up to 4096 records.

#include <algorithm>
#include <atomic>
#include <charconv>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "fbma/fbma.h"
#include "src/core/number.h"
#include "src/core/time.h"
#include "src/engine/cursor.h"
#include "src/engine/filter_compile.h"
#include "src/engine/json_records.h"
#include "src/http/client.h"
#include "src/license/license.h"

namespace fbma {

using internal::CompiledFilter;
using internal::JsonKind;
using internal::JsonValue;
using internal::RecordView;

// ---------------------------------------------------------------------------
// Version, license
// ---------------------------------------------------------------------------

std::string_view Version() { return "4.0.0"; }

LicenseInfo VerifyLicense(std::string_view token) {
  const std::vector<license::PublicKeyEntry> keys =
      license::DefaultPublicKeys();
  return license::VerifyToken(token, "fbma", kVersionMajor, keys,
                              license::CurrentUnixSeconds(),
                              license::BuildEpochUnix(),
                              license::RevokedJtis())
      .info;
}

struct Context::Impl {
  license::VerifiedLicense license;
};

Context::Context(ContextOptions options) : impl_(std::make_unique<Impl>()) {
  impl_->license =
      license::ResolveAndVerify(options.license_text, options.license_path);
}
Context::~Context() = default;

LicenseInfo Context::license_info() const { return impl_->license.info; }
Status Context::license_status() const {
  return license::CheckCachedLicense(impl_->license);
}

// ---------------------------------------------------------------------------
// Batches
// ---------------------------------------------------------------------------

std::string_view RecordBatch::attribute(size_t i,
                                        std::string_view key) const {
  const uint32_t begin = attr_begin_[i];
  const uint32_t end = begin + attr_count_[i];
  for (uint32_t a = begin; a < end; ++a) {
    if (Text(attrs_[a].key) == key) return Text(attrs_[a].value);
  }
  return {};
}

size_t Results::record_count() const {
  size_t n = 0;
  for (const RecordBatch& b : batches_) n += b.size();
  return n;
}

class ResultsAccess {
 public:
  static void SetStatus(Results* r, Status s, std::string error = {}) {
    r->status_ = s;
    r->error_ = std::move(error);
  }
  static void SetHttp(Results* r, int status, uint32_t pages,
                      uint32_t requests, uint64_t bytes) {
    r->http_status_ = status;
    r->pages_ = pages;
    r->requests_ = requests;
    r->bytes_ = bytes;
  }
  struct Counters {
    uint64_t seen = 0, old = 0, matched = 0, tagged = 0, bad_times = 0,
             no_cursor = 0;
  };
  static void SetCounters(Results* r, const Counters& c) {
    r->seen_ = c.seen;
    r->old_ = c.old;
    r->matched_ = c.matched;
    r->tagged_ = c.tagged;
    r->bad_times_ = c.bad_times;
    r->no_cursor_ = c.no_cursor;
  }
  static void SetCursor(Results* r, std::optional<std::string> c) {
    r->cursor_ = std::move(c);
  }
  static std::vector<RecordBatch>& Batches(Results* r) { return r->batches_; }
};

namespace {

// A batch is sent on once its buffer reaches 1 GiB, and one page (so one
// record) is at most 256 MiB, copied at most twice (raw text and unescaped
// values): offsets stay below 2^31, where the owned bit starts.
constexpr size_t kMaxHeap = size_t{1} << 30;
constexpr uint64_t kMaxPageBytes = uint64_t{256} << 20;

Span Owned(size_t offset, size_t length) {
  return Span{static_cast<uint32_t>(offset) | kOwnedBit,
              static_cast<uint32_t>(length)};
}

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
  }
  return out;
}

// A header or query name or value fbma will send as given.
bool SafeHeaderName(std::string_view n) {
  if (n.empty()) return false;
  for (char c : n) {
    const auto u = static_cast<unsigned char>(c);
    if (u <= 0x20 || u >= 0x7F || c == ':') return false;
  }
  return true;
}

bool SafeHeaderValue(std::string_view v) {
  for (char c : v) {
    if (c == '\r' || c == '\n' || c == '\0') return false;
  }
  return true;
}

// The record's time from its JSON value.
bool ReadTime(const JsonValue& v, const SourceSpec& src, std::string* scratch,
              int64_t* ns, uint16_t* flags) {
  *flags = kTimeNone;
  switch (v.kind) {
    case JsonKind::kMissing:
    case JsonKind::kNull:
      return true;
    case JsonKind::kNumber: {
      int64_t i = 0;
      const auto [p, ec] =
          std::from_chars(v.raw.data(), v.raw.data() + v.raw.size(), i);
      bool ok;
      if (ec == std::errc() && p == v.raw.data() + v.raw.size()) {
        ok = internal::EpochToNs(i, src.time_unit, ns);
      } else {
        double d = 0;
        ok = internal::ParseDecimal(v.raw, &d) &&
             internal::EpochToNs(d, src.time_unit, ns);
      }
      if (ok) *flags = kTimePresent | kTimeEpoch;
      return ok;
    }
    case JsonKind::kString: {
      const std::string_view text = internal::JsonText(v, scratch);
      if (!internal::ParseTimeText(text, src.time_offset_minutes,
                                   src.time_unit, ns, flags)) {
        *flags = kTimeNone;
        return false;
      }
      return true;
    }
    default:
      return false;
  }
}

}  // namespace

// Builds batches record by record. A record is written in full, then the
// filter decides; a rejected record is taken back.
class BatchWriter {
 public:
  BatchWriter(bool json, bool tags, size_t probe_words, uint32_t input_index)
      : json_(json),
        tags_(tags),
        probe_words_(probe_words),
        input_index_(input_index) {
    Reset();
  }

  RecordBatch& batch() { return batch_; }
  bool full() const {
    return batch_.size() == RecordBatch::kCapacity ||
           batch_.heap_.size() >= kMaxHeap;
  }

  // Empties the batch for the next records. Clearing keeps the arrays'
  // memory, so with a callback one batch is filled again and again.
  void Reset() {
    RecordBatch& b = batch_;
    b.timestamps_.clear();
    b.time_flags_.clear();
    b.flags_.clear();
    b.raw_.clear();
    b.byte_offsets_.clear();
    b.line_numbers_.clear();
    b.attr_begin_.clear();
    b.attr_count_.clear();
    b.attrs_.clear();
    b.tags_.clear();
    b.probes_.clear();
    b.heap_.clear();
    b.input_index_ = input_index_;
    b.probe_words_ = probe_words_;
    b.heap_.reserve(size_t{1} << 20);
    keys_.clear();
    last_keys_.clear();
  }

  // Writes a record and returns its index.
  size_t Add(const RecordView& rv, uint64_t line, int64_t ts, uint16_t tf) {
    RecordBatch& b = batch_;
    std::string& heap = b.heap_;
    const std::vector<internal::JsonField>& fields = *rv.fields;
    // Keys first: they stay in the buffer when the record is taken back,
    // because later records point at them.
    key_spans_.clear();
    for (size_t i = 0; i < fields.size(); ++i) {
      key_spans_.push_back(Key(fields[i], i));
    }
    heap_mark_ = heap.size();
    attr_mark_ = b.attrs_.size();
    const size_t row = b.timestamps_.size();
    b.timestamps_.push_back(tf != 0 ? ts : 0);
    b.time_flags_.push_back(tf);
    b.flags_.push_back(kRecordNone);
    b.byte_offsets_.push_back(0);
    b.line_numbers_.push_back(line);
    b.attr_begin_.push_back(static_cast<uint32_t>(b.attrs_.size()));
    // The record's bytes are copied once and its values point into them:
    // one copy a record is faster than one a value. Without the raw text
    // they are there all the same, only not shown.
    const size_t raw_start = heap.size();
    heap.append(rv.raw);
    b.raw_.push_back(json_ ? Owned(raw_start, rv.raw.size()) : Span{});
    for (size_t i = 0; i < fields.size(); ++i) {
      const JsonValue& v = fields[i].value;
      const std::string_view text = Text(v);
      Span value;
      if (v.escaped) {
        internal::JsonUnescape(text, &scratch_);
        value = Owned(heap.size(), scratch_.size());
        heap += scratch_;
      } else if (text.data() >= rv.raw.data() &&
                 text.data() + text.size() <= rv.raw.data() + rv.raw.size()) {
        value = Owned(raw_start + static_cast<size_t>(text.data() -
                                                      rv.raw.data()),
                      text.size());
      } else {
        value = Owned(heap.size(), text.size());
        heap += text;
      }
      b.attrs_.push_back({key_spans_[i], value});
    }
    b.attr_count_.push_back(
        static_cast<uint32_t>(b.attrs_.size() - b.attr_begin_.back()));
    if (tags_) b.tags_.push_back(0);
    if (probe_words_ != 0) b.probes_.resize(b.probes_.size() + probe_words_);
    return row;
  }

  void SetTags(size_t row, uint64_t mask) { batch_.tags_[row] = mask; }
  uint64_t* probes(size_t row) {
    return batch_.probes_.data() + row * probe_words_;
  }

  // Takes back the last record.
  void Drop() {
    RecordBatch& b = batch_;
    b.timestamps_.pop_back();
    b.time_flags_.pop_back();
    b.flags_.pop_back();
    b.byte_offsets_.pop_back();
    b.line_numbers_.pop_back();
    b.attr_begin_.pop_back();
    b.attr_count_.pop_back();
    b.raw_.pop_back();
    b.attrs_.resize(attr_mark_);
    b.heap_.resize(heap_mark_);
    if (tags_) b.tags_.pop_back();
    if (probe_words_ != 0) b.probes_.resize(b.probes_.size() - probe_words_);
  }

 private:
  // A value's text: a string's content (still escaped), else its JSON.
  static std::string_view Text(const JsonValue& v) {
    return v.kind == JsonKind::kString ? v.inner() : v.raw;
  }

  // A key's place in the buffer. Records of one API mostly have the same
  // keys in the same order, so the key at the same position last time is
  // tried first; then every key of the batch.
  Span Key(const internal::JsonField& f, size_t i) {
    std::string_view name = f.key;
    if (f.key_escaped) {
      internal::JsonUnescape(f.key, &key_scratch_);
      name = key_scratch_;
    }
    if (i < last_keys_.size() && internal::SameText(last_keys_[i].first, name)) {
      return last_keys_[i].second;
    }
    Span span;
    auto it = keys_.find(std::string(name));
    if (it != keys_.end()) {
      span = it->second;
    } else {
      std::string& heap = batch_.heap_;
      span = Owned(heap.size(), name.size());
      heap += name;
      keys_.emplace(std::string(name), span);
    }
    if (i >= last_keys_.size()) last_keys_.resize(i + 1);
    last_keys_[i] = {std::string(name), span};
    return span;
  }

  bool json_, tags_;
  size_t probe_words_;
  uint32_t input_index_;
  RecordBatch batch_;
  std::unordered_map<std::string, Span> keys_;
  std::vector<std::pair<std::string, Span>> last_keys_;
  std::vector<Span> key_spans_;
  std::string scratch_, key_scratch_;
  size_t heap_mark_ = 0, attr_mark_ = 0;
};

// ---------------------------------------------------------------------------
// Session
// ---------------------------------------------------------------------------

struct Session::Impl {
  const Context::Impl* ctx = nullptr;
  SessionSpec spec;
  internal::ClientOptions client;
  CompiledFilter filter;
  // With tags or probes: part 0 is the filter, part k is tag k - 1.
  std::vector<CompiledFilter> parts;
  std::vector<CompiledFilter> probes;
  size_t probe_words = 0;
  bool explain = false;
};

namespace {

bool ValidSpec(const SessionSpec& spec) {
  const SourceSpec& src = spec.source;
  const Limits& lim = spec.limits;
  if (src.allowed_hosts.empty()) return false;
  // An IPv6 address goes in brackets ("[::1]:8080"): without them it
  // cannot be told from a port.
  for (const std::string& h : src.allowed_hosts) {
    if (h.empty() || (h.front() != '[' &&
                      h.find(':') != h.rfind(':'))) {
      return false;
    }
  }
  for (const std::string& h : src.http_hosts) {
    bool listed = false;
    for (const std::string& a : src.allowed_hosts) {
      if (Lower(a) == Lower(h)) listed = true;
    }
    if (!listed) return false;
  }
  for (const NameValue& h : src.headers) {
    if (!SafeHeaderName(h.name) || !SafeHeaderValue(h.value)) return false;
  }
  for (const NameValue& q : src.query) {
    if (q.name.empty()) return false;
  }
  if (!src.proxy.empty()) {
    // An http(s) URL of a host and port, nothing else: no credentials
    // (they go in proxy_authorization), no path, no query.
    internal::Url p;
    std::string error;
    if (!internal::ParseUrl(src.proxy, nullptr, {}, &p, &error) ||
        (p.path != "/" && !p.path.empty()) ||
        p.full.find('?') != std::string::npos ||
        p.full.find('#') != std::string::npos) {
      return false;
    }
  } else if (!src.proxy_authorization.empty()) {
    return false;
  }
  if (!SafeHeaderValue(src.proxy_authorization)) return false;
  for (const NameValue& f : src.fields) {
    if (f.name.empty() || f.value.empty() ||
        !internal::ValidPointer(f.value)) {
      return false;
    }
  }
  for (const std::string* p :
       {&src.records, &src.paging.token_pointer, &src.time_field,
        &src.cursor_field, &src.id_field}) {
    if (!internal::ValidPointer(*p)) return false;
  }
  if (!src.cursor_field.empty() && src.id_field.empty()) return false;
  if (!src.cursor_param.empty() && src.cursor_field.empty()) return false;
  const Paging& pg = src.paging;
  switch (pg.kind) {
    case Paging::kNone:
    case Paging::kLinkHeader:
      break;
    case Paging::kPageNumber:
    case Paging::kOffset:
      if (pg.param.empty()) return false;
      break;
    case Paging::kNextToken:
      if (pg.param.empty() || pg.token_pointer.empty()) return false;
      break;
    case Paging::kNextUrl:
      if (pg.token_pointer.empty()) return false;
      break;
    default:
      return false;
  }
  if (src.format == BodyFormat::kNdjson &&
      (pg.kind == Paging::kNextToken || pg.kind == Paging::kNextUrl ||
       !src.records.empty())) {
    return false;
  }
  if (pg.size_param.empty() != (pg.size == 0) || pg.size < 0) return false;
  if (src.time_offset_minutes < -24 * 60 || src.time_offset_minutes > 24 * 60) {
    return false;
  }
  if (lim.max_pages == 0 || lim.max_page_bytes == 0 ||
      lim.max_page_bytes > kMaxPageBytes || lim.connect_timeout_ms == 0 ||
      lim.request_timeout_ms == 0) {
    return false;
  }
  return true;
}

}  // namespace

Session::Session(std::unique_ptr<Impl> impl) : impl_(std::move(impl)) {}
Session::~Session() = default;

Result<std::unique_ptr<Session>> Session::Create(const Context& ctx,
                                                 SessionSpec spec) {
  const Status lic = ctx.license_status();
  if (!lic.ok()) return lic;
  if (!ValidSpec(spec)) return Status(StatusCode::kInvalidArgument);
  if (spec.tags.size() > kMaxTags || spec.probes.size() > kMaxProbes) {
    return Status(StatusCode::kLimitExceeded);
  }
  const SourceSpec& src = spec.source;
  internal::ClientOptions co;
  co.allowed_hosts = src.allowed_hosts;
  co.http_hosts = src.http_hosts;
  co.ca_file = src.ca_file;
  co.proxy = src.proxy;
  co.proxy_authorization = src.proxy_authorization;
  co.headers = src.headers;
  co.limits = spec.limits;
  // The first page's URL must be one fbma may request.
  {
    internal::Url url;
    std::string error;
    if (!internal::ParseUrl(src.url, nullptr, src.query, &url, &error) ||
        !internal::HostAllowed(co, url, &error)) {
      return Status(StatusCode::kInvalidArgument);
    }
  }

  auto impl = std::make_unique<Impl>();
  impl->ctx = ctx.impl();
  impl->client = std::move(co);
  bool reads_raw = false;
  Result<CompiledFilter> f = CompiledFilter::Compile(spec.filter);
  if (!f.ok()) return f.status();
  reads_raw |= f->reads_raw();
  impl->filter = std::move(*f);
  impl->explain = !spec.probes.empty();
  if (!spec.tags.empty() || impl->explain) {
    Result<CompiledFilter> f0 = CompiledFilter::Compile(spec.filter);
    if (!f0.ok()) return f0.status();
    impl->parts.push_back(std::move(*f0));
    for (const Filter& t : spec.tags) {
      Result<CompiledFilter> ct = CompiledFilter::Compile(t);
      if (!ct.ok()) return ct.status();
      reads_raw |= ct->reads_raw();
      impl->parts.push_back(std::move(*ct));
    }
  }
  for (const Filter& p : spec.probes) {
    Result<CompiledFilter> cp = CompiledFilter::Compile(p);
    if (!cp.ok()) return cp.status();
    reads_raw |= cp->reads_raw();
    impl->probes.push_back(std::move(*cp));
  }
  impl->probe_words = (impl->probes.size() + 63) / 64;
  if (reads_raw && spec.raw == RawText::kNone) {
    return Status(StatusCode::kUnsupported);
  }
  impl->spec = std::move(spec);
  return std::unique_ptr<Session>(new Session(std::move(impl)));
}

namespace {

// A fetched page on its way to the reading thread.
struct Page {
  std::string body;
  size_t size = 0;
  uint32_t number = 0;  // From 1.
  std::string where;    // The URL without its query, for messages.
};

// The pages between the two threads. The fetcher stays at most two pages
// ahead.
struct PageQueue {
  static constexpr size_t kAhead = 2;
  std::mutex mu;
  std::condition_variable cv;
  std::deque<Page> pages;
  bool done = false;
  Status status = Status::Ok();
  std::string error;
  int http_status = 0;
};

// Requests the pages one by one; runs on its own thread.
class Fetcher {
 public:
  Fetcher(const SourceSpec& src, const Limits& limits,
          std::vector<NameValue> query, internal::Client* client,
          PageQueue* queue, const std::atomic<bool>* stop)
      : src_(src),
        limits_(limits),
        query_(std::move(query)),
        client_(client),
        q_(queue),
        stop_(stop),
        reader_(src) {}

  void Run() {
    const Paging& pg = src_.paging;
    internal::Url url;
    std::string error;
    if (!internal::ParseUrl(src_.url, nullptr, PagingQuery(0), &url,
                            &error)) {
      return Finish(Status(StatusCode::kInvalidArgument), error);
    }
    const internal::Url first = url;
    std::unordered_set<std::string> seen{url.full};
    uint64_t offset = 0;
    for (uint32_t n = 1;; ++n) {
      if (stop_->load()) return Finish(Status::Ok(), {});
      if (n > limits_.max_pages) {
        return Finish(Status(StatusCode::kLimitExceeded),
                      "more than " + std::to_string(limits_.max_pages) +
                          " pages");
      }
      internal::Response r;
      int http_status = 0;
      Status st = client_->Get(url, &r, &error, &http_status);
      if (!st.ok()) {
        if (st.code() == StatusCode::kCancelled) {
          return Finish(Status::Ok(), {});
        }
        return Finish(st, error, http_status);
      }
      // What comes next.
      bool last = true;
      std::string next_ref;
      bool absolute = false;  // next_ref is a URL to resolve.
      if (pg.kind != Paging::kNone && pg.kind != Paging::kLinkHeader) {
        uint64_t count = 0;
        std::string token;
        const bool counted =
            pg.kind == Paging::kPageNumber || pg.kind == Paging::kOffset;
        if (!reader_.PageInfo(r.body.data(), r.size, counted, &count, &token,
                              &error)) {
          return Finish(Status(StatusCode::kSourceError),
                        "page " + std::to_string(n) + " (" + url.Safe() +
                            "): " + error);
        }
        offset += count;
        switch (pg.kind) {
          case Paging::kPageNumber:
          case Paging::kOffset:
            last = count == 0 ||
                   (pg.size > 0 && count < static_cast<uint64_t>(pg.size));
            break;
          case Paging::kNextToken:
            last = token.empty();
            next_ref = std::move(token);
            break;
          default:  // kNextUrl
            last = token.empty();
            next_ref = std::move(token);
            absolute = true;
            break;
        }
      } else if (pg.kind == Paging::kLinkHeader) {
        last = r.link_next.empty();
        next_ref = r.link_next;
        absolute = true;
      }
      internal::Url next;
      if (!last) {
        bool ok;
        if (absolute) {
          ok = internal::ParseUrl(next_ref, &url, query_, &next, &error,
                                  /*only_missing=*/true);
          if (ok && !next.SameOrigin(first)) {
            return Finish(Status(StatusCode::kSourceError),
                          "page " + std::to_string(n) +
                              " links to another origin: " + next.Safe());
          }
        } else if (pg.kind == Paging::kNextToken) {
          std::vector<NameValue> q = query_;
          q.push_back({pg.param, next_ref});
          ok = internal::ParseUrl(src_.url, nullptr, q, &next, &error);
        } else {
          ok = internal::ParseUrl(
              src_.url, nullptr,
              PagingQuery(pg.kind == Paging::kOffset ? offset : n), &next,
              &error);
        }
        if (!ok) {
          return Finish(Status(StatusCode::kSourceError),
                        "page " + std::to_string(n) +
                            " names a next page that is not a URL: " + error);
        }
        // An API that sends the same next page again would never end.
        if (pg.kind == Paging::kNextToken || absolute) {
          if (!seen.insert(next.full).second) {
            return Finish(Status(StatusCode::kSourceError),
                          "page " + std::to_string(n) +
                              " names a next page that was read already");
          }
        }
      }
      Page page;
      page.body = std::move(r.body);
      page.size = r.size;
      page.number = n;
      page.where = url.Safe();
      {
        std::unique_lock<std::mutex> lock(q_->mu);
        q_->cv.wait(lock, [this] {
          return q_->pages.size() < PageQueue::kAhead || stop_->load();
        });
        if (stop_->load()) {
          lock.unlock();
          return Finish(Status::Ok(), {});
        }
        q_->pages.push_back(std::move(page));
      }
      q_->cv.notify_all();
      if (last) return Finish(Status::Ok(), {});
      url = std::move(next);
    }
  }

 private:
  // The query for page `k` (from 0) of number or offset paging; the base
  // query otherwise.
  std::vector<NameValue> PagingQuery(uint64_t k) const {
    std::vector<NameValue> q = query_;
    const Paging& pg = src_.paging;
    if (pg.kind == Paging::kPageNumber) {
      q.push_back({pg.param, std::to_string(pg.first + static_cast<int64_t>(k))});
    } else if (pg.kind == Paging::kOffset) {
      q.push_back({pg.param, std::to_string(k)});
    } else {
      return q;
    }
    if (!pg.size_param.empty()) {
      q.push_back({pg.size_param, std::to_string(pg.size)});
    }
    return q;
  }

  void Finish(Status status, std::string error, int http_status = 0) {
    {
      std::lock_guard<std::mutex> lock(q_->mu);
      q_->done = true;
      q_->status = status;
      q_->error = std::move(error);
      q_->http_status = http_status;
    }
    q_->cv.notify_all();
  }

  const SourceSpec& src_;
  const Limits& limits_;
  std::vector<NameValue> query_;
  internal::Client* client_;
  PageQueue* q_;
  const std::atomic<bool>* stop_;
  internal::RecordReader reader_;
};

}  // namespace

Results Session::Read(const ReadRequest& request) const {
  return Read(request, nullptr);
}

Results Session::Read(const ReadRequest& request,
                      const BatchCallback& on_batch) const {
  Results out;
  const Impl& s = *impl_;
  const SourceSpec& src = s.spec.source;
  const Status lic = license::CheckCachedLicense(s.ctx->license);
  if (!lic.ok()) {
    ResultsAccess::SetStatus(&out, lic);
    return out;
  }
  internal::CursorToken after;
  const bool has_after = request.after.has_value();
  if (has_after) {
    if (src.cursor_field.empty()) {
      ResultsAccess::SetStatus(&out, Status(StatusCode::kInvalidArgument),
                               "after needs a cursor field");
      return out;
    }
    if (!internal::DecodeCursor(*request.after, src.time_offset_minutes,
                                &after)) {
      ResultsAccess::SetStatus(&out, Status(StatusCode::kInvalidArgument),
                               "after is not a cursor that fbma returned");
      return out;
    }
  }
  std::vector<NameValue> query = src.query;
  if (has_after && !src.cursor_param.empty()) {
    query.push_back({src.cursor_param, after.value.text});
  }

  internal::Client client(s.client);
  std::atomic<bool> stop{false};
  client.set_stop(&stop);
  PageQueue queue;
  Fetcher fetcher(src, s.spec.limits, std::move(query), &client, &queue,
                  &stop);
  std::thread fetch_thread([&fetcher] { fetcher.Run(); });

  internal::RecordReader reader(src);
  internal::CursorTracker tracker(has_after ? &after : nullptr);
  const bool tagged = !s.parts.empty();
  BatchWriter writer(s.spec.raw == RawText::kJson, tagged, s.probe_words,
                     request.input_index);
  std::vector<RecordBatch>& collected = ResultsAccess::Batches(&out);
  ResultsAccess::Counters n;
  uint32_t pages = 0;
  bool stopped = false;
  Status status = Status::Ok();
  std::string error;
  std::string scratch, id_scratch;
  const uint64_t max_records = s.spec.limits.max_records;

  auto flush = [&]() {
    if (writer.batch().empty()) return;
    if (on_batch) {
      if (on_batch(writer.batch()) == Action::kStopAll) stopped = true;
    } else {
      collected.push_back(std::move(writer.batch()));
    }
    writer.Reset();
  };

  auto on_record = [&](const RecordView& rv) -> bool {
    ++n.seen;
    if (max_records != 0 && n.seen > max_records) {
      status = Status(StatusCode::kLimitExceeded);
      error = "more than " + std::to_string(max_records) + " records";
      return false;
    }
    if (!src.cursor_field.empty()) {
      const auto usable = [](const JsonValue& v) {
        return v.kind == JsonKind::kString || v.kind == JsonKind::kNumber;
      };
      if (usable(rv.cursor) && usable(rv.id)) {
        internal::CursorValue cv = internal::ClassifyCursor(
            rv.cursor.kind == JsonKind::kNumber,
            internal::JsonText(rv.cursor, &scratch), src.time_offset_minutes);
        const std::string id(internal::JsonText(rv.id, &id_scratch));
        if (tracker.Old(cv, id)) {
          ++n.old;
          return true;
        }
        tracker.See(std::move(cv), id);
      } else {
        ++n.no_cursor;
      }
    }
    int64_t ts = 0;
    uint16_t tf = kTimeNone;
    if (!ReadTime(rv.time, src, &scratch, &ts, &tf)) ++n.bad_times;
    const size_t row = writer.Add(rv, n.seen, ts, tf);
    const RecordBatch& b = writer.batch();
    bool keep = true;
    bool passed = true;
    if (tagged) {
      uint64_t mask = 0;
      for (size_t k = 0; k < s.parts.size(); ++k) {
        if (s.parts[k].Matches(b, row)) mask |= uint64_t{1} << k;
      }
      writer.SetTags(row, mask);
      passed = (mask & 1) != 0;
      keep = s.explain || mask != 0;
      if (!s.probes.empty()) {
        uint64_t* bits = writer.probes(row);
        for (size_t k = 0; k < s.probes.size(); ++k) {
          if (s.probes[k].Matches(b, row)) {
            bits[k / 64] |= uint64_t{1} << (k % 64);
          }
        }
      }
    } else if (!s.filter.match_all()) {
      passed = s.filter.Matches(b, row);
      keep = passed;
    }
    if (passed) {
      ++n.matched;
    } else if (keep && !s.explain) {
      ++n.tagged;
    }
    if (!keep) {
      writer.Drop();
      return true;
    }
    if (writer.full()) flush();
    return !stopped;
  };

  while (status.ok() && !stopped) {
    Page page;
    {
      std::unique_lock<std::mutex> lock(queue.mu);
      queue.cv.wait(lock, [&] { return !queue.pages.empty() || queue.done; });
      if (queue.pages.empty()) break;  // Done.
      page = std::move(queue.pages.front());
      queue.pages.pop_front();
    }
    queue.cv.notify_all();
    ++pages;
    if (!reader.Read(page.body.data(), page.size, on_record, &error)) {
      status = Status(StatusCode::kSourceError);
      error = "page " + std::to_string(page.number) + " (" + page.where +
              "): " + error;
    }
  }
  if (status.ok() && !stopped) flush();
  // End the fetcher: it may be waiting for room, or in a request.
  stop.store(true);
  queue.cv.notify_all();
  fetch_thread.join();

  int http_status = 0;
  if (status.ok() && !stopped) {
    std::lock_guard<std::mutex> lock(queue.mu);
    status = queue.status;
    if (!status.ok()) {
      error = queue.error;
      http_status = queue.http_status;
    }
  }
  ResultsAccess::SetHttp(&out, http_status, pages, client.requests(),
                         client.bytes());
  ResultsAccess::SetCounters(&out, n);
  if (status.ok() && !stopped && !src.cursor_field.empty()) {
    bool too_many = false;
    std::optional<std::string> next =
        tracker.Next(s.spec.limits.max_cursor_ids, &too_many);
    if (too_many) {
      status = Status(StatusCode::kLimitExceeded);
      error = "more than " + std::to_string(s.spec.limits.max_cursor_ids) +
              " records share the largest cursor value";
    } else {
      ResultsAccess::SetCursor(&out, std::move(next));
    }
  }
  if (!status.ok()) {
    ResultsAccess::SetStatus(&out, status, error);
  } else if (stopped) {
    ResultsAccess::SetStatus(&out, Status(StatusCode::kCancelled));
  }
  return out;
}

}  // namespace fbma
