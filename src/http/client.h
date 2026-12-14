// Author: Ioannis Brant-Ioannidis

// The HTTP client: GET one page over libcurl, safely.
//
// Every request is checked before it is sent and while it connects:
//   - the URL's host must be allowed, and plain http only for http hosts;
//   - the address it resolves to must not be link-local (cloud metadata),
//     unspecified or multicast, checked on the real socket address;
//   - no redirects are followed, no proxy from the environment is used,
//     no cookies or .netrc are read;
//   - TLS is always verified;
//   - the body is capped after decompression, which also stops gzip bombs.
// Errors name the scheme, host and path only: never a query string or a
// header value.

#ifndef FBMA_SRC_HTTP_CLIENT_H_
#define FBMA_SRC_HTTP_CLIENT_H_

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "fbma/fbma.h"

namespace fbma::internal {

// A URL split into what the checks need.
struct Url {
  std::string full;    // As it will be requested.
  std::string scheme;  // "https" or "http", lower case.
  std::string host;    // Lower case; IPv6 in brackets.
  int port = 0;        // Explicit or the scheme's default.
  std::string path;    // Without the query: safe for messages.

  // "https://host:port/path", for messages.
  std::string Safe() const;
  bool SameOrigin(const Url& o) const {
    return scheme == o.scheme && host == o.host && port == o.port;
  }
};

// Parses an absolute URL, or `ref` relative to `base` when base is set.
// Adds `query` to the URL's own query string; with only_missing, only the
// names the URL does not have yet. False with *error set when it is not
// an http(s) URL.
bool ParseUrl(std::string_view ref, const Url* base,
              const std::vector<NameValue>& query, Url* out,
              std::string* error, bool only_missing = false);

struct ClientOptions {
  std::vector<std::string> allowed_hosts;
  std::vector<std::string> http_hosts;
  std::string ca_file;
  std::string proxy;  // Checked: an http(s) URL with no path or credentials.
  std::string proxy_authorization;
  std::vector<NameValue> headers;
  Limits limits;
};

// True when `url` may be requested under `opts`; else *error says why.
bool HostAllowed(const ClientOptions& opts, const Url& url,
                 std::string* error);

struct Response {
  int status = 0;
  // The body, after decompression: its first `size` bytes, then padding
  // the JSON parser may read.
  std::string body;
  size_t size = 0;
  // The Link header's rel="next" target, if any.
  std::string link_next;
};

// One client per read: it keeps its connection between pages.
class Client {
 public:
  explicit Client(const ClientOptions& opts);
  ~Client();
  Client(const Client&) = delete;
  Client& operator=(const Client&) = delete;

  // GETs `url`, with retries. kSourceError for a network or HTTP failure,
  // kLimitExceeded for a body over the limit, kCancelled when *stop was
  // set. *error says what happened; *http_status is the last status.
  Status Get(const Url& url, Response* out, std::string* error,
             int* http_status);

  uint32_t requests() const { return requests_; }
  uint64_t bytes() const { return bytes_; }

  // Set from another thread to end a request or a wait soon.
  void set_stop(const std::atomic<bool>* stop) { stop_ = stop; }

  struct Impl;

 private:
  std::unique_ptr<Impl> impl_;
  const ClientOptions& opts_;
  const std::atomic<bool>* stop_ = nullptr;
  uint32_t requests_ = 0;
  uint64_t bytes_ = 0;
};

// The rel="next" target of a Link header value, or "".
std::string LinkNext(std::string_view link);

}  // namespace fbma::internal

#endif  // FBMA_SRC_HTTP_CLIENT_H_
