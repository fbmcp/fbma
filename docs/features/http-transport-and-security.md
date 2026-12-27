# HTTP Transport and Security

`fbma` performs all network I/O through `internal::Client` (`src/http/client.h`, `src/http/client.cc`) backed by `libcurl` (>= 7.85). Every request is a `GET` that reuses a single `CURL*` easy handle per `Session::Read()` for connection reuse across pages.

## URL Validation and Host Allow-Listing

Before `Session::Create()` succeeds and before every `Client::Get()` call:

- **Schemes**: Only `https` and `http` URLs are accepted (`ParseUrl`).
- **No embedded credentials**: URLs containing a userinfo component (`user` or `password`) are rejected with `kInvalidArgument` so credentials cannot leak into logs. Pass credentials in `SourceSpec::headers` or `SourceSpec::query`.
- **Mandatory `allowed_hosts`**: `SourceSpec::allowed_hosts` must be non-empty. Entries take the form `"host"`, `"host:port"`, `"[ipv6]"`, or `"[ipv6]:port"` (case-insensitive). An entry without a port allows any port on that host. Unbracketed IPv6 literals are rejected at session creation.
- **Plain HTTP opt-in (`http_hosts`)**: Plain `http://` is rejected unless the host also matches `SourceSpec::http_hosts`. Every entry in `http_hosts` must also appear in `allowed_hosts`.
- **Protocol pinning**: On every request, `CURLOPT_PROTOCOLS_STR` is set strictly to `"http"` or `"https"` matching the URL's own scheme.

## Socket-Level SSRF Protection

`Client` installs a `CURLOPT_OPENSOCKETFUNCTION` callback (`OnOpenSocket`) that inspects the resolved `sockaddr` before opening the socket (`AddressRefused`):

- **IPv4 blocked ranges**:
  - `169.254.0.0/16` (link-local, including AWS/GCP/Azure metadata `169.254.169.254`)
  - `100.100.100.200` (Alibaba Cloud metadata)
  - `0.0.0.0/8` (unspecified)
  - `224.0.0.0/4` (multicast)
  - `255.255.255.255` (broadcast)
- **IPv6 blocked ranges**:
  - `fe80::/10` (link-local)
  - `ff00::/8` (multicast)
  - `::` (unspecified)
  - `fd00:ec2::254` (AWS IPv6 metadata)
  - IPv4-mapped (`::ffff:a.b.c.d`) and IPv4-compatible (`::a.b.c.d`, excluding loopback `::1`) addresses are extracted and checked against the IPv4 rules.
- **Non-IP address families**: Always refused.

If an address is refused, `OnOpenSocket` returns `CURL_SOCKET_BAD` and `Client::Get()` returns `StatusCode::kInvalidArgument`. On platforms supporting `SO_NOSIGPIPE`, `OnOpenSocket` sets `SO_NOSIGPIPE` on created sockets.

## TLS, Redirects, Headers, and Proxy Rules

- **TLS**: `CURLOPT_SSL_VERIFYPEER = 1`, `CURLOPT_SSL_VERIFYHOST = 2`, and `CURLOPT_SSLVERSION = CURL_SSLVERSION_TLSv1_2` are always enforced. `SourceSpec::ca_file` optionally sets `CURLOPT_CAINFO` (and `CURLOPT_PROXY_CAINFO` for HTTPS proxies).
- **No redirects**: `CURLOPT_FOLLOWLOCATION = 0`. HTTP `3xx` responses fail with `StatusCode::kSourceError` and report `"redirects are not followed"`.
- **No ambient environment state**: `CURLOPT_NOPROXY = ""`, `CURLOPT_NETRC = CURL_NETRC_IGNORED`, and when `SourceSpec::proxy` is empty, `CURLOPT_PROXY = ""` so `libcurl` never reads `HTTPS_PROXY`, `HTTP_PROXY`, `NO_PROXY`, or `.netrc`.
- **Headers**: Custom headers from `SourceSpec::headers` are validated (`SafeHeaderName` rejects control chars, spaces, `>= 0x7F`, and `:`; `SafeHeaderValue` rejects `\r`, `\n`, `\0`) and sent only to the origin (`CURLOPT_HEADEROPT = CURLHEADER_SEPARATE`). `User-Agent` is set to `"fbma/4.1.0"`.
- **Explicit CONNECT proxy**: When `SourceSpec::proxy` is set, it must be an `http://` or `https://` URL with host/port only (no credentials, path, query, or fragment). `CURLOPT_HTTPPROXYTUNNEL = 1` tunnels every request with `CONNECT` (including plain HTTP), with proxy TLS verification enabled (`CURLOPT_PROXY_SSL_VERIFYPEER = 1`, `CURLOPT_PROXY_SSL_VERIFYHOST = 2`). `SourceSpec::proxy_authorization` is sent as `Proxy-Authorization` via `CURLOPT_PROXYHEADER` only to the proxy and is rejected if `proxy` is empty. When using a proxy, `AddressRefused` applies to the proxy's resolved address.

## Compression, Size Caps, Timeouts, and Retries

- **Decompression cap**: `CURLOPT_ACCEPT_ENCODING = ""` enables all codecs built into `libcurl`. `OnBody` enforces `Limits::max_page_bytes` (default 64 MiB, hard maximum 256 MiB) on the decompressed byte count; exceeding it aborts the transfer and returns `StatusCode::kLimitExceeded`.
- **Timeouts**: `Limits::connect_timeout_ms` (default 10,000 ms) and `Limits::request_timeout_ms` (default 60,000 ms) map to `CURLOPT_CONNECTTIMEOUT_MS` and `CURLOPT_TIMEOUT_MS` with `CURLOPT_NOSIGNAL = 1`.
- **Retries and backoff**: Controlled by `Limits::max_tries` (default 4, minimum 1) and `Limits::max_retry_wait_ms` (default 60,000 ms).
  - Retryable HTTP statuses: `429`, `500`, `502`, `503`, `504`.
  - Retryable `libcurl` errors: `CURLE_COULDNT_RESOLVE_HOST`, `CURLE_COULDNT_CONNECT`, `CURLE_OPERATION_TIMEDOUT`, `CURLE_SEND_ERROR`, `CURLE_RECV_ERROR`, `CURLE_GOT_NOTHING`, `CURLE_PARTIAL_FILE`, `CURLE_HTTP2`, `CURLE_HTTP2_STREAM`.
  - Backoff schedule: `min(500ms << min(attempt - 1, 10), max_retry_wait_ms)`.
  - `Retry-After`: For HTTP `429` and `503`, an integer-seconds `Retry-After` header (up to 9 digits; HTTP-date values are ignored) overrides the backoff, capped at `max_retry_wait_ms`.
  - Cancellation: Backoff sleeps wake every 20 ms to check the read's `stop` flag, and `CURLOPT_XFERINFOFUNCTION` aborts in-flight transfers immediately when `stop` is set.

## Secret Redaction in Errors

- `Url::Safe()` formats only `scheme://host[:port]/path`, omitting default ports (80/443) and stripping query strings.
- All error messages in `Results::error()` use `Url::Safe()`, never include header values or `proxy_authorization`, and strip any occurrence of the URL's query substring from `libcurl`'s `errbuf` before returning.
