# fbma

`fbma` (v4.0.0) is a C++20 library that reads JSON and NDJSON records from HTTP/HTTPS web APIs, filters them, and returns them in columnar batches. It exposes a C++ API, a C ABI, and NativeAOT-compatible C# bindings.

For the full documentation map, see [index.md](./index.md).

## What `fbma` Does

- Fetches pages over HTTP/HTTPS using `libcurl` with host allow-listing, socket-level SSRF address blocking, TLS 1.2+ verification, explicit CONNECT proxy support, and bounded retries.
- Supports six pagination styles: single page, page number, offset, next-page token, next-page URL, and `Link: rel="next"` header.
- Parses JSON arrays and NDJSON streams with vendored `simdjson` (v5.2.0) into columnar `RecordBatch` buffers (up to 4096 records per batch).
- Tracks incremental read state with opaque cursor tokens and per-value ID deduplication.
- Evaluates compiled boolean filters, match tags (up to 63), and explain probes (up to 4096), including optional PCRE2 JIT regular expressions.
- Verifies offline Ed25519-signed `FBM1` license tokens and provides runtime attestation (`fbma_attest`).

## Prerequisites

- CMake >= 3.24 and a C++20 / C11 compiler (Clang or GCC)
- `libcurl` >= 7.85 (required for `CURLOPT_PROTOCOLS_STR`)
- Optional: `PCRE2` (`libpcre2-8`) for `Filter::Regex` (`FBMA_WITH_PCRE2=AUTO|ON|OFF`)
- For tests (`FBMA_BUILD_TESTS=ON`): `zlib`, `Python 3`, `openssl` CLI, network access on first configure to fetch GoogleTest v1.17.0, and a valid `FBMA_LICENSE` environment variable for tests that execute licensed reads
- For benchmarks (`FBMA_BUILD_BENCH=ON`): `zlib`
- For C# bindings (`bindings/csharp/Fbma/`): .NET 8 SDK (or newer)

## Build and Test

Using CMake presets on Unix (macOS / Linux):

```bash
cmake --preset release
cmake --build --preset release
ctest --preset release
```

Available configure presets in `CMakePresets.json`: `release`, `relwithdebinfo`, `debug`, `asan`, `tsan`.

Manual CMake build (for example, library only without tests or benchmarks):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DFBMA_BUILD_TESTS=OFF -DFBMA_BUILD_BENCH=OFF
cmake --build build -j
```

Running the benchmark binary after building with `-DFBMA_BUILD_BENCH=ON`:

```bash
FBMA_LICENSE="<FBM1 token>" ./build/release/bench/fbma_bench [records] [records_per_page]
```

Building the C# binding assembly:

```bash
dotnet build bindings/csharp/Fbma/Fbma.csproj -c Release
```

## Format and Lint

```bash
scripts/lint.sh                        # check every source file (needs uv)
scripts/lint.sh --fix                  # fix what the tools can fix
git config core.hooksPath .githooks    # once per clone: run the check before every commit
```

## Documentation

See [index.md](./index.md) for the complete index of architecture, integration, and feature documentation.
