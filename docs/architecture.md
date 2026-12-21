# Architecture of fbma

fbma is one library (`libfbma`, static and shared) with a C++ API (`include/fbma/fbma.h`) and a C API (`include/fbma/fbma_c.h`).
A client makes one `Context`, builds a `Session` from it, and calls `Read` as often as it likes, from any thread.
A session holds no connection: each read makes its own libcurl handle and keeps its connection between pages.

```mermaid
flowchart LR
  app["Caller (C++ or C)"] --> api["fbma API"] --> lib["libfbma"]
  lic[("fbma.lic or token")] --> lib
  lib -->|"GET, allowed hosts only"| web[("Web API<br/>JSON / NDJSON pages")]
  lib --> res["Results: record batches<br/>(time, raw JSON, attributes)<br/>and the cursor, or a callback"] --> app
```

## Modules

| Path | Responsibility |
|---|---|
| `include/fbma/` | Public API: `fbma.h`, `record.h`, `filter.h`, `status.h`, `fbma_c.h`, `types_c.h`. |
| `src/http/client.cc` | One GET with checks: allow-list, http only for listed hosts, no redirects, only an explicit proxy, refused addresses, body cap, retries. |
| `src/engine/session.cc` | Context, Session, the two-thread read (fetcher and reader), `BatchWriter`. |
| `src/engine/json_records.cc` | Finding records in a page and values in a record (simdjson On-Demand). |
| `src/engine/cursor.cc` | Cursor values, tokens, and the tracker. |
| `src/engine/filter*.cc`, `regex.cc` | Filters, tags and probes. |
| `src/core/` | Times and numbers. |
| `src/license/` | FBM1 license tokens (product `fbma`). |
| `tests/` | GoogleTest tests with an in-process HTTP server and a Python HTTPS server. |
| `bench/` | `fbma_bench`. |

## One read

```mermaid
flowchart LR
  subgraph fetcher["Fetcher thread"]
    get["Client::Get<br/>page N"] --> info["PageInfo<br/>next token / URL / count"] --> next["next page URL<br/>same origin, not seen before"]
    next --> get
  end
  q[["queue: at most 2 pages"]]
  subgraph reader["Reading thread"]
    parse["RecordReader::Read<br/>records of the page"] --> cur["cursor: drop old,<br/>track the largest value"]
    cur --> w["BatchWriter<br/>raw JSON, attributes, time"] --> f["filter, tags, probes"] --> b["RecordBatch (4096)"]
  end
  info --> q --> parse
```

## Records

- Top-level fields become attributes, as in the other fbm readers' JSON Lines rules: strings are unescaped, and other values keep their JSON text (`null` stays `"null"`). With `SourceSpec::fields`, only the named JSON pointers are used, under the given names.
- The time field **stays an attribute**, so rules can still read it.
- The raw text is the record's JSON exactly as sent. Values that need no unescaping point into it.
- Each record's JSON is copied into the batch once, with or without raw text. Without it the copy is there all the same, only not shown: one copy a record is faster than one a value.

## Cursor

- The token is `<kind>:["value","id",...]`: the largest cursor value read (i integer, r other number, d date-time compared as a time, t text), plus the ids of the records that have it.
- A read after a token drops the records below the value, and the records at the value whose id is listed. `cursor_param` sends the value to the API, so it can filter on its side.
- A token is returned only after a complete read. With no cursor values, the token the read started after is returned.

## Safety rules

- Every host must be in `allowed_hosts`. Plain http is allowed only for `http_hosts`. Next pages must have the first page's origin, and a page already read is refused.
- Redirects are not followed. Proxy settings from the environment (`HTTPS_PROXY`, `NO_PROXY` and the like), `.netrc` and cookies are not used. TLS is always verified.
- A proxy is used only when `proxy` names one. Every request then goes through a CONNECT tunnel, so TLS still runs from fbma to the API and the proxy sees only the host and port. `proxy_authorization` goes to the proxy only, and the API's headers never reach the proxy. The proxy's own certificate is verified too.
- The real socket address is checked (with a proxy, the proxy's address; the proxy must then refuse internal addresses itself): link-local addresses, the metadata addresses 100.100.100.200 and fd00:ec2::254, unspecified, multicast and broadcast addresses are refused.
- The body is capped after decompression (at most 256 MiB per page), which stops gzip bombs.
- Errors hold the scheme, host and path only, never a query string or a header value.
- 429 and 503 wait for Retry-After (capped). Other 5xx errors and network errors retry with backoff.

## Performance

`fbma_bench`, Apple M4, 1,000,000 records (139.7 MB of JSON), 1,000 per page, from a server in the same process:

| Read | Time | Records/s |
|---|---|---|
| Floor: curl + simdjson, walking each field | 0.075 s | 13.3 M |
| fbma, every record | 0.171 s | 5.9 M |
| fbma, no raw text | 0.198 s | 5.0 M |
| fbma, filter (2.9% kept) | 0.182 s | 5.5 M read |
| fbma, one 140 MB page | 0.230 s | 4.3 M |

The extra cost over the floor is building the records: collecting fields, copying the raw text, key lookups and time parsing (about 10%).

Measured again on 2026-12-21 (10,000,000 records, 5,000 a page, best of 3), after the change above:

| Read | Before | After |
|---|---|---|
| Floor: curl + simdjson | 0.60 s | 0.57 s |
| fbma, every record | 1.69 s | 1.67 s |
| fbma, no raw text | 1.99 s | 1.66 s |

- No raw text was slower than every record because each value was copied on its own. Now both take the same time.
- The reading thread sets the pace: the fetch thread waits for it about half the time. Of the reading thread's time, about 15% is simdjson's own parse, 35% walking each record's fields, and 45% building the record, with time parsing about 10%.
- Checking for backslashes with `memchr` instead of a loop made no measurable difference.
