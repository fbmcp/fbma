# System Architecture (`fbmcp-suite`)

`fbma` is one of five Layer 1 native C++ engines in the `fbmcp-suite` (alongside `fbme`, `fbmp`, `fbmq`, and `fbmdr`). It serves as the web API ingestion reader dynamically loaded by `fbmcp-w`.

## Position in the Suite

```
External Web APIs (HTTPS / allowed HTTP / CONNECT proxy)
        │
        ▼
  libfbma (C++20 shared library, v4.0.0)
        │  C ABI + Fbma C# binding (bindings/csharp/Fbma)
        ▼
  fbmcp-w (NativeAOT .NET 10 ingestion & workflow agent)
        │  RecordBatchView -> BatchRelay -> fbmdr rules -> signed audit + ingest segments
        │  HTTP(S) POST (loopback 127.0.0.1:5080 in Docker)
        ▼
  fbmcp-c (Control plane & ingestion API, port 5080) ──► PostgreSQL 17 (fbmcpc)
        │
        ├──► daph (Angular SPA portal, port 8080/4200)
        ├──► fbmcp-query / fbmcp-admin (MCP servers) ──► fbmcp-assist (AI chat/summaries)
        └──► fbmcp-ml (Classical ML engine, port 5250)

  fbmcp-l (Licensing toolchain) ──► pubkeys.generated.h (build-time) & fbma.lic (runtime)
```

## Build and Docker Packaging

`fbma` is built from source as part of the `fbmcp-w` native build and container image:

1. **Native library build (`fbmcp-w/scripts/build-native.sh`)**:
   - Builds `fbma` from `../fbma` in Release mode with `-DFBMA_BUILD_TESTS=OFF -DFBMA_BUILD_BENCH=OFF -DFBMA_BUILD_SHARED=ON`.
   - Copies the shared library into `fbmcp-w/native/<rid>/` as `libfbma.dylib` (`osx-arm64`) or `libfbma.so` (`linux-x64`, `linux-arm64`), sets the install name (`@rpath/libfbma.dylib` on macOS, `patchelf --set-soname libfbma.so` on Linux), and ad-hoc signs on macOS.
   - Runs `abi_probe.c` against `fbma/include/fbma/fbma_c.h` to generate `abi.json`, which `Fbmcp.Native.Tests` uses to verify C# struct layout parity (`InternalsVisibleTo("Fbmcp.Native.Tests")` in `Fbma.csproj`).
   - Runs `version_probe.c` linked against `-lfbma` to record the reported version (`"4.0.0"`) in `versions.json`, embedded into `Fbmcp.Native`.
2. **Docker image (`fbmcp-docker/fbmcp-w/Dockerfile`)**:
   - **Build stage (`dotnet/sdk:10.0-noble`)**: Installs `libcurl4-openssl-dev` and `libpcre2-dev`, copies `fbma` to `/src/fbma`, runs `scripts/build-native.sh`, and publishes `fbmcp-w` (`Fbmcp.Cli`) as a NativeAOT binary (`/out/fbmcp`) with native libraries under `/out/runtimes/<rid>/native/`.
   - **Runtime stage (`dotnet/runtime-deps:10.0-noble`)**: Installs `ca-certificates` and `libcurl4t64` (required by `libfbma.so`), copies `/opt/fbmcp/fbmcp` and `/opt/fbmcp/runtimes`, and runs `/opt/fbmcp/fbmcp version --config /opt/fbmcp/smoke.json` during image build to fail fast if `libfbma.so` or its `libcurl` dependency cannot load.

## Dynamic Loading and Execution in `fbmcp-w`

- **C# project reference**: `fbmcp-w/src/Fbmcp.Native` directly references `fbma/bindings/csharp/Fbma/Fbma.csproj`.
- **On-demand loading**: Unlike `fbme`, `fbmp`, and `fbmdr`, `fbmcp-w` does not load `libfbma` at startup. When a workflow uses an HTTP/web API source, `SharedContexts.ForFbma(licensePath)` calls `NativeLibraries.LoadSource("fbma")`.
- **Path resolution and version check**: `NativeLibraries.LoadSource` locates `libfbma`, sets `FBMA_LIBRARY` so `FbmaLibrary`'s `DllImportResolver` loads that exact file, and verifies that `fbma_version()` matches the build-time version recorded in `versions.json`.
- **Shared context caching**: `SharedContexts.ForFbma` caches one `FbmaContext` per license path in a `ConcurrentDictionary`, reusing the verified license across reads.
- **Streaming pipeline (`SourceRunner`)**:
  1. Compiles workflow parse filters (`NativeMapping.CompileFbmaFilter`) and rule match tags (`NativeMapping.CompileFbmaRuleTags`) into `FbmaFilter` instances.
  2. Maps workflow API source config and runtime settings into `FbmaSource` and `FbmaLimits`.
  3. Creates an `FbmaSession` and calls `session.ReadEach(b => deliver(RecordBatchView.Of(b)), after)`.
  4. `RecordBatchView.Of(FbmaBatchView)` wraps `FbmaBatchView.Columns` into `fbmcp-w`'s unified columnar batch view (shared across `fbmp`, `fbma`, and `fbmq`). `BatchRelay` copies streamed batches so reading and downstream processing run concurrently.
  5. When `r.Status == FbmaStatus.Ok`, `fbmcp-w` persists `r.Cursor` for the next scheduled incremental read.
  6. Filtered and tagged records pass through `fbmdr` rule evaluation, signed audit generation, and HTTP(S) segment upload to `fbmcp-c`.

## Licensing and Integrity (`fbmcp-l`)

- `fbmcp-l` is the suite's licensing and integrity toolchain.
- `fbmcp-l export-pubkeys` generates `src/license/pubkeys.generated.h` containing the production Ed25519 public key(s) compiled into `libfbma`.
- `fbmcp-l` issues `fbma.lic` files (`FBM1` tokens with `product: "fbma"`). `fbmcp-w` resolves the license file path via `LicenseResolver.ResolveFbmaLicensePath` and passes it to `FbmaContext`.
- `fbma_attest(nonce, out_mac)` runs an Ed25519 self-test and returns a SHA-512 digest over `"FBMATTEST1|fbma|" + version + "|" + nonce + production_pubkey` so callers can verify the loaded library's cryptographic integrity and key binding.

## End-to-End Flow into `fbmcp-c` and `daph`

In `fbmcp-docker/docker-compose.yml`:

- `fbmcp-w` runs with `network_mode: "service:fbmcp-c"`, posting ingest segments over loopback to `http://127.0.0.1:5080` (satisfying `fbmcp-w`'s non-TLS safety rule) using `FBMCP_API_TOKEN`.
- `fbmcp-c` is also bundled with an embedded `fbmcp-w` binary (`/app/fbmcp-w/fbmcp`) for running the workflow sandbox.
- `fbmcp-c` stores ingested records and workflow outputs in PostgreSQL 17 (`fbmcpc` on the internal `data` network) and serves the operator API to `daph` (the Angular portal), `fbmcp-query`, `fbmcp-admin`, and `fbmcp-assist`, and forwards analytics requests to `fbmcp-ml` on the internal `app` network.
