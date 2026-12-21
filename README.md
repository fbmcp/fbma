<!-- Author: Ioannis Brant-Ioannidis -->

> [!IMPORTANT]
>
> AI-generated code is allowed. What is **not** allowed is submitting code you do not understand. You
> are 100% responsible for every line, however it was produced.

# fbma

fbma is a fast bare metal reader for web APIs: a C++20 library with a C API.
It requests the pages of a JSON (or NDJSON) API and returns every record as a record: an optional timestamp plus key-value attributes, one per top-level field (or per named JSON pointer).
On the way it keeps only the records that pass a filter, and it can remember the largest cursor value it read, so the next read returns only new or changed records.

```cpp
fbma::Context ctx;
fbma::SessionSpec spec;
spec.source.url = "https://api.example/v1/orders";
spec.source.allowed_hosts = {"api.example"};
spec.source.headers = {{"Authorization", "Bearer " + token}};
spec.source.records = "/data";
spec.source.paging = {.kind = fbma::Paging::kNextToken, .param = "cursor",
                      .token_pointer = "/next"};
spec.source.cursor_field = "/updated_at";
spec.source.id_field = "/id";
auto session = fbma::Session::Create(ctx, std::move(spec));
fbma::Results first = (*session)->Read();
fbma::Results next = (*session)->Read({.after = first.cursor()});  // only newer records
```

## Build, test, run

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release
```

You need CMake 3.24+, a C++20 compiler, libcurl 7.85 or newer, zlib, Python 3 and openssl (the last three for the tests only). GoogleTest is downloaded at configure time. PCRE2 is optional, for regex filters. simdjson is vendored in `third_party/simdjson`.
Other presets: `relwithdebinfo`, `debug`, `asan`, `tsan`.

Reading needs a license token (`FBMA_LICENSE`, `FBMA_LICENSE_FILE` or `fbma.lic`). The tests need a real one: set `FBMA_LICENSE` before configuring.

The benchmark: `build/release/bench/fbma_bench [records] [records per page]`. Its plain libcurl and simdjson loops run first and need no license; fbma's own cases then need one.

## Documentation

- [docs/architecture.md](docs/architecture.md): the modules of fbma, one read, the safety rules, the cursor, and performance.

## License

MIT, see [LICENSE](LICENSE).
