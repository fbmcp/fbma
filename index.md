# Documentation Index

- [README.md](./README.md) — Starter overview of `fbma`, prerequisites, and build, test, and benchmark commands.
- [AGENTS.md](./AGENTS.md) — Mandatory rules for agents modifying or documenting this repository, including repository layout and build presets.
- [docs/architecture.md](./docs/architecture.md) — Internal architecture of `fbma`, covering modules, threading, memory layout, C-ABI, C# bindings, build hardening, and releases.
- [docs/system-architecture.md](./docs/system-architecture.md) — How `fbma` integrates with `fbmcp-w`, `fbmcp-l`, `fbmcp-docker`, `fbmcp-c`, and `daph` across the `fbmcp-suite`.

## Features

- [docs/features/http-transport-and-security.md](./docs/features/http-transport-and-security.md) — HTTP/HTTPS transport over `libcurl`, host allow-listing, SSRF address blocking, TLS, CONNECT proxies, retries, and secret redaction.
- [docs/features/pagination.md](./docs/features/pagination.md) — Pagination strategies, `Link` header parsing, same-origin enforcement, loop detection, and page limits.
- [docs/features/json-parsing-and-records.md](./docs/features/json-parsing-and-records.md) — JSON and NDJSON parsing with `simdjson`, JSON pointer extraction, timestamp parsing, and columnar `RecordBatch` storage.
- [docs/features/incremental-cursors.md](./docs/features/incremental-cursors.md) — Incremental read cursors, value classification and comparison, opaque token encoding, and boundary ID deduplication.
- [docs/features/filtering-tags-and-explain.md](./docs/features/filtering-tags-and-explain.md) — Boolean filter AST, negation normal form compilation, PCRE2 JIT regex matching, match tags, and explain probes.
- [docs/features/c-api-and-csharp-bindings.md](./docs/features/c-api-and-csharp-bindings.md) — C ABI surface, zero-copy batch views, streaming callbacks, and NativeAOT-compatible C# bindings.
- [docs/features/licensing-and-attestation.md](./docs/features/licensing-and-attestation.md) — Offline Ed25519 `FBM1` license verification, discovery precedence, grace/clock-skew rules, and `fbma_attest`.
