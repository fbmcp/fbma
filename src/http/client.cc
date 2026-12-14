// Author: Ioannis Brant-Ioannidis

#include "src/http/client.h"

#include <curl/curl.h>

#if defined(_WIN32)
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <algorithm>

#include <cctype>
#include <chrono>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <utility>

namespace fbma::internal {

namespace {

// Room left after every body for the JSON parser's padding (simdjson
// needs 64 bytes).
constexpr size_t kBodyPadding = 64;

std::string Lower(std::string_view s) {
  std::string out(s);
  for (char& c : out) {
    c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  }
  return out;
}

void GlobalInit() {
  static std::once_flag once;
  std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

std::string UrlPart(CURLU* h, CURLUPart part, unsigned flags = 0) {
  char* p = nullptr;
  if (curl_url_get(h, part, &p, flags) != CURLUE_OK || p == nullptr) {
    return {};
  }
  std::string s(p);
  curl_free(p);
  return s;
}

// An allow-list entry: "host", "host:port", "[v6]" or "[v6]:port". A
// host alone allows any port.
bool EntryMatches(std::string_view entry, const Url& url) {
  const std::string e = Lower(entry);
  std::string host = e;
  std::string port;
  if (!e.empty() && e.front() == '[') {
    const size_t close = e.find(']');
    if (close == std::string::npos) return false;
    host = e.substr(0, close + 1);
    if (close + 1 < e.size()) {
      if (e[close + 1] != ':') return false;
      port = e.substr(close + 2);
    }
  } else if (const size_t colon = e.find(':');
             colon != std::string::npos && e.find(':', colon + 1) ==
                                               std::string::npos) {
    host = e.substr(0, colon);
    port = e.substr(colon + 1);
  }
  if (host != url.host) return false;
  return port.empty() || port == std::to_string(url.port);
}

bool ListMatches(const std::vector<std::string>& list, const Url& url) {
  for (const std::string& e : list) {
    if (EntryMatches(e, url)) return true;
  }
  return false;
}

// Addresses no request may reach, whatever the host name: the cloud
// metadata services (link-local 169.254.169.254, Alibaba's
// 100.100.100.200, AWS's fd00:ec2::254), all link-local, unspecified,
// multicast and broadcast addresses.
bool AddressRefused(const sockaddr* sa) {
  if (sa->sa_family == AF_INET) {
    const auto* in = reinterpret_cast<const sockaddr_in*>(sa);
    const uint32_t a = ntohl(in->sin_addr.s_addr);
    if ((a >> 16) == 0xA9FE) return true;      // 169.254.0.0/16
    if (a == 0x646464C8u) return true;         // 100.100.100.200
    if ((a >> 24) == 0) return true;           // 0.0.0.0/8
    if ((a >> 28) == 0xE) return true;         // 224.0.0.0/4
    if (a == 0xFFFFFFFFu) return true;         // broadcast
    return false;
  }
  if (sa->sa_family == AF_INET6) {
    const auto* in6 = reinterpret_cast<const sockaddr_in6*>(sa);
    const uint8_t* b = in6->sin6_addr.s6_addr;
    if (b[0] == 0xFE && (b[1] & 0xC0) == 0x80) return true;  // fe80::/10
    if (b[0] == 0xFF) return true;                           // ff00::/8
    static const uint8_t kZero[16] = {};
    if (std::memcmp(b, kZero, 16) == 0) return true;         // ::
    static const uint8_t kAwsMetadata[16] = {
        0xFD, 0x00, 0x0E, 0xC2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x02, 0x54};
    if (std::memcmp(b, kAwsMetadata, 16) == 0) return true;  // fd00:ec2::254
    // An IPv4 address written as IPv6 (::ffff:a.b.c.d, or the old
    // ::a.b.c.d other than ::1): check the IPv4.
    static const uint8_t kMapped[12] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF};
    const bool loopback = std::memcmp(b, kZero, 15) == 0 && b[15] == 1;
    if (std::memcmp(b, kMapped, 12) == 0 ||
        (std::memcmp(b, kZero, 12) == 0 && !loopback)) {
      sockaddr_in v4{};
      v4.sin_family = AF_INET;
      std::memcpy(&v4.sin_addr, b + 12, 4);
      return AddressRefused(reinterpret_cast<const sockaddr*>(&v4));
    }
    return false;
  }
  return true;  // Anything that is not IP.
}

bool Retryable(CURLcode rc) {
  switch (rc) {
    case CURLE_COULDNT_RESOLVE_HOST:
    case CURLE_COULDNT_CONNECT:
    case CURLE_OPERATION_TIMEDOUT:
    case CURLE_SEND_ERROR:
    case CURLE_RECV_ERROR:
    case CURLE_GOT_NOTHING:
    case CURLE_PARTIAL_FILE:
    case CURLE_HTTP2:
    case CURLE_HTTP2_STREAM:
      return true;
    default:
      return false;
  }
}

// Seconds from a Retry-After header, or -1 (an HTTP date is not read).
int64_t RetryAfterSeconds(std::string_view v) {
  while (!v.empty() && v.front() == ' ') v.remove_prefix(1);
  while (!v.empty() && (v.back() == ' ' || v.back() == '\r' ||
                        v.back() == '\n')) {
    v.remove_suffix(1);
  }
  if (v.empty() || v.size() > 9) return -1;
  int64_t n = 0;
  for (char c : v) {
    if (c < '0' || c > '9') return -1;
    n = n * 10 + (c - '0');
  }
  return n;
}

}  // namespace

std::string Url::Safe() const {
  const bool default_port = (scheme == "https" && port == 443) ||
                            (scheme == "http" && port == 80);
  std::string s = scheme + "://" + host;
  if (!default_port) s += ":" + std::to_string(port);
  return s + path;
}

bool ParseUrl(std::string_view ref, const Url* base,
              const std::vector<NameValue>& query, Url* out,
              std::string* error, bool only_missing) {
  CURLU* h = curl_url();
  if (h == nullptr) {
    error->assign("out of memory");
    return false;
  }
  bool ok = true;
  if (base != nullptr &&
      curl_url_set(h, CURLUPART_URL, base->full.c_str(), 0) != CURLUE_OK) {
    ok = false;
  }
  const std::string r(ref);
  if (ok && curl_url_set(h, CURLUPART_URL, r.c_str(), 0) != CURLUE_OK) {
    ok = false;
  }
  for (const NameValue& q : query) {
    if (!ok) break;
    if (only_missing) {
      // The query as sent, "a=1&b=2": skip names it has.
      const std::string have = "&" + UrlPart(h, CURLUPART_QUERY);
      std::string name;
      char* enc = curl_easy_escape(nullptr, q.name.c_str(),
                                   static_cast<int>(q.name.size()));
      if (enc != nullptr) {
        name = enc;
        curl_free(enc);
      }
      if (have.find("&" + name + "=") != std::string::npos ||
          have.find("&" + q.name + "=") != std::string::npos) {
        continue;
      }
    }
    const std::string part = q.name + "=" + q.value;
    if (curl_url_set(h, CURLUPART_QUERY, part.c_str(),
                     CURLU_APPENDQUERY | CURLU_URLENCODE) != CURLUE_OK) {
      ok = false;
    }
  }
  if (ok) {
    out->scheme = Lower(UrlPart(h, CURLUPART_SCHEME));
    out->host = Lower(UrlPart(h, CURLUPART_HOST));
    out->port = std::atoi(UrlPart(h, CURLUPART_PORT, CURLU_DEFAULT_PORT).c_str());
    out->path = UrlPart(h, CURLUPART_PATH);
    out->full = UrlPart(h, CURLUPART_URL);
    if (out->scheme != "https" && out->scheme != "http") {
      error->assign("only http and https URLs are read");
      ok = false;
    } else if (!UrlPart(h, CURLUPART_USER).empty() ||
               !UrlPart(h, CURLUPART_PASSWORD).empty()) {
      // Credentials in a URL end up in logs; they go in a header.
      error->assign("a URL may not hold a user or password; use a header");
      ok = false;
    } else if (out->host.empty()) {
      error->assign("the URL has no host");
      ok = false;
    }
  } else {
    error->assign("not a valid URL");
  }
  curl_url_cleanup(h);
  return ok;
}

bool HostAllowed(const ClientOptions& opts, const Url& url,
                 std::string* error) {
  if (!ListMatches(opts.allowed_hosts, url)) {
    error->assign("host not allowed: " + url.Safe());
    return false;
  }
  if (url.scheme == "http" && !ListMatches(opts.http_hosts, url)) {
    error->assign("plain http is not allowed for " + url.Safe());
    return false;
  }
  return true;
}

std::string LinkNext(std::string_view link) {
  // <url>; rel="next", <url2>; rel="last"
  size_t pos = 0;
  while (pos < link.size()) {
    const size_t lt = link.find('<', pos);
    if (lt == std::string_view::npos) break;
    const size_t gt = link.find('>', lt);
    if (gt == std::string_view::npos) break;
    size_t end = link.find(',', gt);
    if (end == std::string_view::npos) end = link.size();
    const std::string params = Lower(link.substr(gt + 1, end - gt - 1));
    const size_t rel = params.find("rel=");
    if (rel != std::string::npos) {
      std::string_view v = std::string_view(params).substr(rel + 4);
      if (!v.empty() && v.front() == '"') v.remove_prefix(1);
      // rel may list several values: rel="next last".
      const size_t stop = v.find_first_of("\";");
      v = v.substr(0, stop);
      size_t at = 0;
      while (at < v.size()) {
        size_t sp = v.find(' ', at);
        if (sp == std::string_view::npos) sp = v.size();
        if (v.substr(at, sp - at) == "next") {
          return std::string(link.substr(lt + 1, gt - lt - 1));
        }
        at = sp + 1;
      }
    }
    pos = end + 1;
  }
  return {};
}

struct Client::Impl {
  CURL* curl = nullptr;
  curl_slist* headers = nullptr;
  curl_slist* proxy_headers = nullptr;
  char errbuf[CURL_ERROR_SIZE] = {};
  // Per request.
  std::string* body = nullptr;
  uint64_t max_bytes = 0;
  bool too_big = false;
  bool refused_address = false;
  std::string link;
  std::string retry_after;
  const std::atomic<bool>* stop = nullptr;

  static size_t OnBody(char* data, size_t size, size_t n, void* user) {
    auto* self = static_cast<Impl*>(user);
    const size_t len = size * n;
    if (self->body->size() + len > self->max_bytes) {
      self->too_big = true;
      return 0;  // Ends the transfer.
    }
    self->body->append(data, len);
    return len;
  }

  static size_t OnHeader(char* data, size_t size, size_t n, void* user) {
    auto* self = static_cast<Impl*>(user);
    const size_t len = size * n;
    const std::string_view line(data, len);
    if (line.size() >= 5 && line.substr(0, 5) == "HTTP/") {
      // A new response (after a 100 Continue): forget the last one's.
      self->link.clear();
      self->retry_after.clear();
    }
    const size_t colon = line.find(':');
    if (colon != std::string_view::npos) {
      const std::string name = Lower(line.substr(0, colon));
      std::string_view value = line.substr(colon + 1);
      while (!value.empty() && (value.back() == '\r' || value.back() == '\n')) {
        value.remove_suffix(1);
      }
      if (name == "link") {
        if (!self->link.empty()) self->link += ", ";
        self->link.append(value);
      } else if (name == "retry-after") {
        self->retry_after.assign(value);
      }
    }
    return len;
  }

  static curl_socket_t OnOpenSocket(void* user, curlsocktype purpose,
                                    curl_sockaddr* addr) {
    auto* self = static_cast<Impl*>(user);
    if (purpose != CURLSOCKTYPE_IPCXN ||
        AddressRefused(&addr->addr)) {
      self->refused_address = true;
      return CURL_SOCKET_BAD;
    }
    const curl_socket_t fd =
        ::socket(addr->family, addr->socktype, addr->protocol);
#ifdef SO_NOSIGPIPE
    // A peer that closes early must not kill the process with SIGPIPE.
    if (fd != CURL_SOCKET_BAD) {
      int one = 1;
      ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
    }
#endif
    return fd;
  }

  static int OnProgress(void* user, curl_off_t, curl_off_t, curl_off_t,
                        curl_off_t) {
    auto* self = static_cast<Impl*>(user);
    return self->stop != nullptr && self->stop->load() ? 1 : 0;
  }
};

Client::Client(const ClientOptions& opts)
    : impl_(std::make_unique<Impl>()), opts_(opts) {
  GlobalInit();
  impl_->curl = curl_easy_init();
  for (const NameValue& h : opts.headers) {
    const std::string line = h.name + ": " + h.value;
    impl_->headers = curl_slist_append(impl_->headers, line.c_str());
  }
  CURL* c = impl_->curl;
  if (c == nullptr) return;
  curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
  curl_easy_setopt(c, CURLOPT_ERRORBUFFER, impl_->errbuf);
  curl_easy_setopt(c, CURLOPT_HTTPHEADER, impl_->headers);
  curl_easy_setopt(c, CURLOPT_USERAGENT, "fbma/4.0.0");
  curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 0L);
  // Headers go to the API only, proxy headers to the proxy only.
  curl_easy_setopt(c, CURLOPT_HEADEROPT, static_cast<long>(CURLHEADER_SEPARATE));
  // An empty no-proxy list: curl then never reads NO_PROXY.
  curl_easy_setopt(c, CURLOPT_NOPROXY, "");
  if (opts.proxy.empty()) {
    curl_easy_setopt(c, CURLOPT_PROXY, "");  // No proxy from the environment.
  } else {
    curl_easy_setopt(c, CURLOPT_PROXY, opts.proxy.c_str());
    // CONNECT for every request, plain http included: the proxy relays
    // bytes and never sees a request.
    curl_easy_setopt(c, CURLOPT_HTTPPROXYTUNNEL, 1L);
    curl_easy_setopt(c, CURLOPT_PROXY_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(c, CURLOPT_PROXY_SSL_VERIFYHOST, 2L);
    if (!opts.ca_file.empty()) {
      curl_easy_setopt(c, CURLOPT_PROXY_CAINFO, opts.ca_file.c_str());
    }
    if (!opts.proxy_authorization.empty()) {
      const std::string line =
          "Proxy-Authorization: " + opts.proxy_authorization;
      impl_->proxy_headers =
          curl_slist_append(impl_->proxy_headers, line.c_str());
      curl_easy_setopt(c, CURLOPT_PROXYHEADER, impl_->proxy_headers);
    }
  }
  curl_easy_setopt(c, CURLOPT_NETRC, static_cast<long>(CURL_NETRC_IGNORED));
  curl_easy_setopt(c, CURLOPT_SSL_VERIFYPEER, 1L);
  curl_easy_setopt(c, CURLOPT_SSL_VERIFYHOST, 2L);
  curl_easy_setopt(c, CURLOPT_SSLVERSION,
                   static_cast<long>(CURL_SSLVERSION_TLSv1_2));
  if (!opts.ca_file.empty()) {
    curl_easy_setopt(c, CURLOPT_CAINFO, opts.ca_file.c_str());
  }
  curl_easy_setopt(c, CURLOPT_ACCEPT_ENCODING, "");  // Every codec built in.
  curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT_MS,
                   static_cast<long>(opts.limits.connect_timeout_ms));
  curl_easy_setopt(c, CURLOPT_TIMEOUT_MS,
                   static_cast<long>(opts.limits.request_timeout_ms));
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, &Impl::OnBody);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, impl_.get());
  curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, &Impl::OnHeader);
  curl_easy_setopt(c, CURLOPT_HEADERDATA, impl_.get());
  curl_easy_setopt(c, CURLOPT_OPENSOCKETFUNCTION, &Impl::OnOpenSocket);
  curl_easy_setopt(c, CURLOPT_OPENSOCKETDATA, impl_.get());
  curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
  curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, &Impl::OnProgress);
  curl_easy_setopt(c, CURLOPT_XFERINFODATA, impl_.get());
}

Client::~Client() {
  if (impl_->curl != nullptr) curl_easy_cleanup(impl_->curl);
  curl_slist_free_all(impl_->headers);
  curl_slist_free_all(impl_->proxy_headers);
}

Status Client::Get(const Url& url, Response* out, std::string* error,
                   int* http_status) {
  Impl& s = *impl_;
  *http_status = 0;
  if (s.curl == nullptr) {
    error->assign("cannot start libcurl");
    return Status(StatusCode::kSourceError);
  }
  if (!HostAllowed(opts_, url, error)) {
    return Status(StatusCode::kInvalidArgument);
  }
  s.stop = stop_;
  CURL* c = s.curl;
  curl_easy_setopt(c, CURLOPT_URL, url.full.c_str());
  curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR,
                   url.scheme == "http" ? "http" : "https");
  const uint32_t tries = std::max<uint32_t>(1, opts_.limits.max_tries);
  auto stopped = [this] { return stop_ != nullptr && stop_->load(); };
  // Waits, waking often enough to notice a stop. False when stopped.
  auto wait = [&](int64_t ms) {
    const auto until =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(ms);
    while (std::chrono::steady_clock::now() < until) {
      if (stopped()) return false;
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return !stopped();
  };
  for (uint32_t attempt = 1;; ++attempt) {
    if (stopped()) return Status(StatusCode::kCancelled);
    out->body.clear();
    out->link_next.clear();
    s.body = &out->body;
    s.max_bytes = opts_.limits.max_page_bytes;
    s.too_big = false;
    s.refused_address = false;
    s.link.clear();
    s.retry_after.clear();
    s.errbuf[0] = '\0';
    ++requests_;
    const CURLcode rc = curl_easy_perform(c);
    bytes_ += out->body.size();
    int64_t backoff_ms = std::min<int64_t>(
        int64_t{500} << std::min<uint32_t>(attempt - 1, 10),
        opts_.limits.max_retry_wait_ms);
    if (rc == CURLE_OK) {
      long code = 0;
      curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
      *http_status = static_cast<int>(code);
      if (code >= 200 && code < 300) {
        out->status = static_cast<int>(code);
        out->link_next = LinkNext(s.link);
        out->size = out->body.size();
        out->body.append(kBodyPadding, ' ');
        return Status::Ok();
      }
      const bool retry_status = code == 429 || code == 500 || code == 502 ||
                                code == 503 || code == 504;
      if (retry_status && attempt < tries) {
        if (code == 429 || code == 503) {
          const int64_t secs = RetryAfterSeconds(s.retry_after);
          if (secs >= 0) {
            backoff_ms = std::min<int64_t>(secs * 1000,
                                           opts_.limits.max_retry_wait_ms);
          }
        }
        if (!wait(backoff_ms)) return Status(StatusCode::kCancelled);
        continue;
      }
      if (code >= 300 && code < 400) {
        error->assign("HTTP " + std::to_string(code) + " from " + url.Safe() +
                      ": redirects are not followed");
      } else {
        error->assign("HTTP " + std::to_string(code) + " from " + url.Safe());
      }
      return Status(StatusCode::kSourceError);
    }
    if (s.too_big) {
      error->assign("a page from " + url.Safe() + " is larger than " +
                    std::to_string(opts_.limits.max_page_bytes) + " bytes");
      return Status(StatusCode::kLimitExceeded);
    }
    if (rc == CURLE_ABORTED_BY_CALLBACK || stopped()) {
      return Status(StatusCode::kCancelled);
    }
    if (s.refused_address) {
      error->assign(url.Safe() +
                    " resolves to an address that is never requested "
                    "(link-local, unspecified or multicast)");
      return Status(StatusCode::kInvalidArgument);
    }
    if (Retryable(rc) && attempt < tries) {
      if (!wait(backoff_ms)) return Status(StatusCode::kCancelled);
      continue;
    }
    std::string detail = s.errbuf[0] != '\0' ? s.errbuf : curl_easy_strerror(rc);
    // libcurl's messages name hosts, not queries; make sure of it.
    const size_t q = url.full.find('?');
    if (q != std::string::npos) {
      const std::string query = url.full.substr(q);
      for (size_t at; (at = detail.find(query)) != std::string::npos;) {
        detail.erase(at, query.size());
      }
    }
    while (!detail.empty() && (detail.back() == '\n' || detail.back() == ' ')) {
      detail.pop_back();
    }
    error->assign(url.Safe() + ": " + detail);
    return Status(StatusCode::kSourceError);
  }
}

}  // namespace fbma::internal
