# JSON Parsing, Timestamps, and Columnar Records

`fbma` parses response bodies with vendored `simdjson` v5.2.0 (`third_party/simdjson/`, compiled with `SIMDJSON_EXCEPTIONS=0`) via `internal::RecordReader` (`src/engine/json_records.h`, `src/engine/json_records.cc`), extracts timestamps (`src/core/time.h`, `src/core/time.cc`), and writes records into columnar `RecordBatch` buffers (`include/fbma/record.h`, `src/engine/session.cc`).

## Body Formats (`BodyFormat`)

- **`BodyFormat::kJson` (`FBMA_FORMAT_JSON`)**: The response body is a single JSON document.
  - When `SourceSpec::records` is empty, the root document must be a JSON array (with no trailing content after the array).
  - When `SourceSpec::records` is set (an RFC 6901 JSON pointer such as `"/data/items"`), `RecordReader` navigates to that pointer. If the target is `null`, the page is treated as having 0 records; otherwise it must be a JSON array.
- **`BodyFormat::kNdjson` (`FBMA_FORMAT_NDJSON`)**: The response body is newline-delimited JSON. Empty or whitespace-only lines are skipped; each non-empty line is parsed as one record. `SourceSpec::records` must be empty.

Malformed JSON or a missing/non-array `records` target fails the read with `StatusCode::kSourceError` and a message naming the page number and safe URL (plus line number for NDJSON).

## Field Extraction and Fast Path

`SourceSpec::fields` is a list of `{name, json_pointer}` pairs (e.g. `{"user", "/user/name"}`):

- When `SourceSpec::fields` is empty, every top-level key of each JSON object record becomes an attribute under its own key.
- When `SourceSpec::fields` is non-empty, only the listed fields are extracted in the configured order; missing fields are omitted (not an error).
- Every JSON pointer (`records`, `paging.token_pointer`, `time_field`, `cursor_field`, `id_field`, and each `fields[i].value`) is validated at `Session::Create()` via `ValidPointer` (empty or starting with `/`, with `~` only followed by `0` or `1`).

`RecordReader` selects one of two execution paths at construction:

- **Fast path**: Used when every configured pointer (`time_field`, `cursor_field`, `id_field`, and all `fields`) is top-level (one segment). For `kJson`, object records are scanned in a single `simdjson::ondemand` pass over the page without re-parsing each record.
- **Nested pointer path**: Used when any pointer has depth > 1. Each record's raw JSON slice is parsed with a second `ondemand::parser` and queried via `doc.at_pointer(...)`.

## Value Representation and Unescaping

- String values have their surrounding quotes stripped. If the string contains no backslash (`HasBackslash`), it points directly into the record's raw JSON copy in `RecordBatch::heap_`. If it contains escapes, `JsonUnescape()` decodes `\"`, `\\`, `\/`, `\b`, `\f`, `\n`, `\r`, `\t`, and `\uXXXX` (including UTF-16 surrogate pairs) into UTF-8.
- Non-string JSON values (`number`, `boolean`, `null`, `object`, `array`) are stored as their trimmed raw JSON text.
- Escaped attribute keys are unescaped before interning in `BatchWriter`.

## Timestamp Parsing

When `SourceSpec::time_field` is set, `ReadTime()` (`src/engine/session.cc`) converts the field value to UTC nanoseconds since 1970-01-01 (`int64_t`) and sets `TimeFlags`:

- **Missing or `null`**: Treated as no timestamp (`kTimeNone`), does not increment `bad_times`.
- **JSON number**: Parsed as `int64_t` (via `std::from_chars`) or decimal `double` (via locale-independent `ParseDecimal`), scaled by `SourceSpec::time_unit` (`kSeconds`, `kMilliseconds`, `kMicroseconds`, `kNanoseconds`). Sets `kTimePresent | kTimeEpoch`.
- **JSON string**: Passed to `ParseTimeText()` (`src/core/time.cc`):
  - Pure integer text (optional `+`/`-` and digits) is parsed as an epoch in `time_unit` (`kTimePresent | kTimeEpoch`).
  - ISO 8601 date/time forms: `YYYY-MM-DD`, `YYYY-MM-DD[T|t| ]HH:MM[:SS[.fffffffff|,fffffffff]]` with optional `Z`/`z` or `±HH[:MM]` offset. Dates are validated against leap-year month lengths; leap second `60` is accepted.
  - When a zone/offset is present, `kTimePresent | kTimeHasZone` is set. When no zone is present, `SourceSpec::time_offset_minutes` (range `[-1440, 1440]`, minutes east of UTC) is applied and only `kTimePresent` is set.
- **Unparseable or out-of-range values**: Record is still kept with `kTimeNone` (`timestamp_ns = 0`), and `Results::bad_times()` is incremented.

## Columnar `RecordBatch` and `RawText`

`RecordBatch` holds up to `4096` records (`kCapacity`) or `1 GiB` of text (`kMaxHeap`), exposing:

- `timestamp_ns(i)`, `time_flags(i)`, `has_time(i)`
- `flags(i)` (`kRecordNone`)
- `byte_offset(i)` (always `0`)
- `line_number(i)` (1-based sequence number across all records seen in the read)
- `raw(i)` (the record's JSON text when `SessionSpec::raw == RawText::kJson`, or empty `""` when `RawText::kNone`)
- `attr_begin(i)`, `attr_count(i)`, `attr_key(a)`, `attr_value(a)`, `attribute(i, key)`
- `input_index()` (copied from `ReadRequest::input_index`)
- `tag_masks()` and `probes()` / `probe_words()` (when tags or probes are configured)

`Limits::max_records` (default `0`, meaning unlimited) caps the total number of records seen before filtering; exceeding it stops the read with `StatusCode::kLimitExceeded`.
