# C API and C# Bindings

`fbma` exposes a plain C11 ABI (`include/fbma/types_c.h`, `include/fbma/fbma_c.h`, `src/capi/fbma_c.cc`) and a .NET 8 NativeAOT-compatible C# binding library (`bindings/csharp/Fbma/`).

## C ABI (`fbma_c.h` and `types_c.h`)

### Handles and Lifecycle

Four opaque handle types wrap the C++ objects:

- `fbma_context*`: Created with `fbma_context_create_with(const fbma_context_options*)` (initialized via `fbma_context_options_init`), destroyed with `fbma_context_destroy`.
- `fbma_filter*`: Built with `fbma_filter_all`, `fbma_filter_none`, `fbma_filter_time_range`, `fbma_filter_text`, `fbma_filter_attribute`, `fbma_filter_regex`, and combinators `fbma_filter_and`, `fbma_filter_or`, `fbma_filter_not` (combinators copy their inputs so each filter is destroyed independently with `fbma_filter_destroy`).
- `fbma_session*`: Created with `fbma_session_create(...)` using `fbma_source` (initialized via `fbma_source_init`, setting `paging_first = 1`) and optional `fbma_limits` (initialized via `fbma_limits_init`), destroyed with `fbma_session_destroy`.
- `fbma_results*`: Returned by `fbma_session_read` (collect mode) or `fbma_session_read_each` (streaming callback mode) using optional `fbma_read_request` (initialized via `fbma_read_request_init`), destroyed with `fbma_results_destroy`.

### Zero-Copy Columnar Batch View

`fbma_batch_view` exposes pointers directly into `RecordBatch`'s vectors and `heap_`:

- `count` (`<= 4096`), `input_index`, `timestamps_ns`, `time_flags`, `record_flags`, `raw` (`fbma_span*`), `byte_offsets`, `line_numbers`, `attr_begin`, `attr_count`, `attributes` (`fbma_attr_span*`), `attribute_total`, `base` (always `NULL`), `heap`.
- `src/capi/fbma_c.cc` verifies binary compatibility between `fbma_span`/`fbma::Span`, `fbma_attr_span`/`fbma::AttrSpan`, and all shared enum values via `static_assert`.
- Strings in `fbma_str` (`data`, `size`) and `fbma_span` are not NUL-terminated. Views from `fbma_results_batch` stay valid until `fbma_results_destroy`; views passed to `fbma_batch_fn` are valid only during the callback invocation.

### Streaming Callback and Utilities

- `fbma_batch_fn`: `fbma_action (*)(void* user, const fbma_batch_view* view, const uint64_t* tags, const uint64_t* probes, size_t probe_words)`. Returning `FBMA_CONTINUE` (`0`) continues; returning `FBMA_STOP_ALL` (`3`) stops the read (`FBMA_CANCELLED`).
- Result accessors: `fbma_results_status`, `fbma_results_error`, `fbma_results_http_status`, `fbma_results_pages`, `fbma_results_requests`, `fbma_results_bytes`, `fbma_results_records_seen`, `fbma_results_records_old`, `fbma_results_records_matched`, `fbma_results_records_tagged`, `fbma_results_bad_times`, `fbma_results_records_without_cursor`, `fbma_results_cursor`, `fbma_results_batch_count`, `fbma_results_batch`, `fbma_results_batch_tags`, `fbma_results_batch_probes`.
- Metadata and licensing: `fbma_version`, `fbma_status_name`, `fbma_context_license_info`, `fbma_verify_license`, `fbma_attest`.

## C# Bindings (`bindings/csharp/Fbma/`)

`Fbma.csproj` targets `net8.0` with `IsAotCompatible=true`, `Nullable=enable`, and `AllowUnsafeBlocks=true`. It does not bundle the native binary.

### Native Library Resolution (`FbmaLibrary`)

`FbmaLibrary.Register()` installs a `NativeLibrary.SetDllImportResolver` on the `Fbma` assembly (invoked in `FbmaNative`'s static constructor):

1. If environment variable `FBMA_LIBRARY` is set and non-empty, loads that exact path with `NativeLibrary.Load` (no fallback on failure).
2. Otherwise checks `<AppContext.BaseDirectory>/runtimes/<rid>/native/<fileName>` (`fbma.dll`, `libfbma.dylib`, or `libfbma.so` for `win-*`, `osx-*`, `linux-*`).
3. Otherwise returns `0` to fall back to .NET's default library search.

### Managed Wrapper Architecture

- **Source-generated P/Invoke (`FbmaInterop.cs`)**: Uses `[LibraryImport("fbma")]` and `[StructLayout(LayoutKind.Sequential)]` structs mirroring `fbma_c.h` (`InternalsVisibleTo("Fbmcp.Native.Tests")` allows `fbmcp-w` to verify struct sizes and field offsets against `abi.json`).
- **Safe resource lifetime (`FbmaHandles.cs`, `Utf8Arena.cs`)**: Each native handle is wrapped in a `SafeHandle` (`FbmaContextHandle`, `FbmaFilterHandle`, `FbmaSessionHandle`, `FbmaResultsHandle`). `FbmaSession` retains a reference to `FbmaContext`, and `FbmaResults` retains a reference to `FbmaSession`, using `GC.KeepAlive` to enforce native lifetime order. Per-call UTF-8 string and array marshaling uses a short-lived unmanaged `Utf8Arena` freed on `Dispose()`.
- **Public types**: `FbmaContext`, `FbmaSource`, `FbmaLimits`, `FbmaNameValue`, `FbmaFilter`, `FbmaSession`, `FbmaResults`, `FbmaBatchView`, `FbmaBatchColumns`, `FbmaLicenseInfo`, `FbmaException`, and enum mirrors (`FbmaStatus`, `FbmaLicenseState`, `FbmaPaging`, `FbmaFormat`, `FbmaTextOp`, `FbmaRawText`, `FbmaTimeUnit`).
- **Zero-copy views and streaming (`FbmaBatchView`, `FbmaBatchCallback`)**:
  - `FbmaBatchView` returns `ReadOnlySpan<byte>` slices directly over native memory (`Raw(i)`, `AttrKey(a)`, `AttrValue(a)`) and exposes raw pointers via `FbmaBatchColumns` for hosts that wrap multiple `fbm*` libraries under one batch type.
  - `FbmaSession.ReadEach(Func<FbmaBatchView, bool> onBatch, ...)` passes an `[UnmanagedCallersOnly(CallConvs = [typeof(CallConvCdecl)])]` trampoline (`FbmaBatchCallback.Pointer`). If `onBatch` throws, the trampoline captures the exception, returns `3` (`FBMA_STOP_ALL`) so no managed exception crosses into native code, and `ReadEach` disposes the native results and rethrows wrapped in `FbmaException`.
