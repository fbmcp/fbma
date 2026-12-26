# Incremental Cursors

`fbma` supports incremental API reads so repeated runs process only records newer than the previous completed read (`src/engine/cursor.h`, `src/engine/cursor.cc`, `src/engine/session.cc`).

## Configuration

Three fields on `SourceSpec` control incremental reads:

- `cursor_field`: JSON pointer to a monotonically growing field on each record (for example `"/updated_at"` or `"/id"`).
- `id_field`: JSON pointer to the record's unique identifier. Required whenever `cursor_field` is set (validated at `Session::Create()`; missing `id_field` returns `kInvalidArgument`).
- `cursor_param`: Optional query parameter name (for example `"since"` or `"updated_after"`). Cannot be set without `cursor_field`. When `ReadRequest::after` is supplied, `fbma` sends `cursor_param=<raw cursor value>` on every page request so the API can filter server-side. Without `cursor_param`, `fbma` fetches all pages and drops non-newer records client-side.

## Value Classification and Ordering

APIs do not guarantee record ordering, so `fbma` tracks the **largest** cursor value seen across all records (whether filtered in or out), rather than the last record received.

`ClassifyCursor()` assigns each cursor value one of four kinds:

| Kind | Meaning | Comparison (`CompareCursor`) |
| --- | --- | --- |
| `i` | JSON integer (`int64_t`) | Signed 64-bit integer comparison |
| `r` | JSON non-integer number (`double`) | Floating-point comparison (`ParseDecimal`) |
| `d` | JSON string parsed as a date-time by `ParseTimeText` (pure digit strings stay `t`) | UTC nanosecond comparison (timezone offsets normalized using `time_offset_minutes` when zone is absent) |
| `t` | Any other JSON string | Byte-by-byte lexicographic comparison |

If two values have different kinds and both are numeric (`i` and `r`), they compare as `double`; otherwise they compare as text.

## Opaque Cursor Token Format

`EncodeCursor()` serializes the cursor state as:

```
<kind>:["<value>","<id1>","<id2>",...]
```

- `<kind>` is `i`, `r`, `d`, or `t`.
- The first JSON string is the largest cursor value's exact text as returned by the API (reused verbatim when sending `cursor_param`).
- Remaining strings are the sorted IDs of all records that shared that exact largest cursor value.

`DecodeCursor()` validates the prefix, kind, JSON string syntax, and verifies that re-classifying the value yields the same kind. Passing any string not produced by `fbma` as `ReadRequest::after` (or passing `after` when `cursor_field` is empty) fails `Session::Read()` immediately with `StatusCode::kInvalidArgument`.

## Deduplication and Boundary Behavior

Because multiple records can share the same cursor value (for example, several events in the same second) and server-side `since` filters are typically inclusive:

1. **Dropping old records (`CursorTracker::Old`)**: When `ReadRequest::after` is set, a record is dropped (and `Results::records_old()` incremented) if its cursor value is `< after.value`, or if it equals `after.value` and its ID is in `after.ids`.
2. **Updating best cursor (`CursorTracker::See`)**: Every non-old record with a valid string/number `cursor` and `id` updates the tracker's maximum value and ID set.
3. **Records without cursor or ID**: Records where `cursor_field` or `id_field` is missing or not a string/number are still kept and filtered normally, increment `Results::records_without_cursor()`, and do not advance the cursor (so they may reappear on the next read).
4. **Computing the next token (`CursorTracker::Next`)**:
   - Computed only if the read finishes all pages with `Status::Ok()` and was not stopped by a callback. Failed or cancelled reads return `std::nullopt` for `Results::cursor()`.
   - If no record in the read had a cursor value, `Results::cursor()` preserves the input `after` token (or `std::nullopt` on an initial read).
   - If the largest value seen equals `after.value`, the new IDs are unioned with `after.ids`.
   - If the resulting ID set exceeds `Limits::max_cursor_ids` (default `10000`), the read finishes with `StatusCode::kLimitExceeded` and no cursor is emitted.
