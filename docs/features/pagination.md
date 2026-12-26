# Pagination

`fbma` fetches multi-page APIs sequentially in the `Fetcher` thread (`src/engine/session.cc`), configured via `SourceSpec::paging` (`fbma::Paging` in `include/fbma/fbma.h`).

## Pagination Modes (`Paging::Kind`)

| Mode | C Enum | Required Fields | Next-Page Behavior | Stop Condition |
| --- | --- | --- | --- | --- |
| `kNone` | `FBMA_PAGING_NONE` | None | Single request to `SourceSpec::url`. | Always stops after page 1. |
| `kPageNumber` | `FBMA_PAGING_PAGE_NUMBER` | `param` | Sends `param = first, first + 1, ...` (`first` defaults to `1`). Optionally sends `size_param = size`. | Page has 0 records, or `size > 0` and record count `< size`. |
| `kOffset` | `FBMA_PAGING_OFFSET` | `param` | Sends `param = 0, n1, n1 + n2, ...` (cumulative records seen across pages). Optionally sends `size_param = size`. | Page has 0 records, or `size > 0` and record count `< size`. |
| `kNextToken` | `FBMA_PAGING_NEXT_TOKEN` | `param`, `token_pointer` | Extracts string or number at JSON pointer `token_pointer` via `RecordReader::PageInfo` and sends it as query parameter `param` on `SourceSpec::url`. | Value at `token_pointer` is missing, `null`, or `""`. Non-string/number/null values fail with `kSourceError`. |
| `kNextUrl` | `FBMA_PAGING_NEXT_URL` | `token_pointer` | Extracts next URL (absolute or relative to current page URL) at `token_pointer`. | Value at `token_pointer` is missing, `null`, or `""`. |
| `kLinkHeader` | `FBMA_PAGING_LINK_HEADER` | None | Parses `Link` response header(s) for `rel="next"` (`LinkNext` in `src/http/client.cc`). | No `Link` header with `rel="next"`. |

### Validation Rules

- `size_param` and `size` must either both be unset (`""` / `0`) or both be set with `size > 0`.
- With `BodyFormat::kNdjson`, `kNextToken` and `kNextUrl` are rejected at `Session::Create()` with `kInvalidArgument` (NDJSON has no top-level envelope for `token_pointer`).
- `token_pointer` must be a valid RFC 6901 JSON pointer (`ValidPointer`).

## `Link` Header Parsing

`Client::Impl::OnHeader` collects all `Link` headers for the final response (resetting on each `HTTP/` status line such as `100 Continue`) and joins multiple `Link` headers with `", "`. `LinkNext()` scans `<target>; params` entries, lowercases parameters, locates `rel=`, splits space-separated relation tokens (handling both `rel="next"` and `rel="next last"`), and returns the first `<target>` whose relation list contains `next`.

## Query Parameter Merging

- For `kPageNumber`, `kOffset`, and `kNextToken`, `SourceSpec::query` (plus `cursor_param` when incremental cursor pushdown is active) is appended to `SourceSpec::url`'s own query string on every request along with the paging parameter(s).
- For `kNextUrl` and `kLinkHeader`, `ParseUrl` resolves the next reference against the current page URL and appends entries from `query` with `only_missing = true`, skipping any parameter name already present in the returned next URL.

## Safety Controls

- **Same-origin enforcement**: For `kNextUrl` and `kLinkHeader`, the resolved next URL must match the first page's `scheme`, `host`, and `port` (`Url::SameOrigin`). Cross-origin links fail the read with `StatusCode::kSourceError`.
- **Loop detection**: For `kNextToken`, `kNextUrl`, and `kLinkHeader`, `Fetcher` tracks every requested full URL in an `unordered_set<std::string> seen`. If a page produces a next URL that was already requested, the read fails with `StatusCode::kSourceError`.
- **Page limit**: `Limits::max_pages` (default `10000`, must be `> 0`) caps the number of pages per read. Reaching page `max_pages + 1` fails with `StatusCode::kLimitExceeded`.
- **Bounded prefetch**: `Fetcher` stays at most `PageQueue::kAhead = 2` pages ahead of the reading thread.
