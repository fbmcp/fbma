# Filtering, Match Tags, and Explain Probes

`fbma` evaluates boolean filter trees against every parsed record in `Session::Read()`, supporting primary filtering, multi-rule match tagging, and explain probes (`include/fbma/filter.h`, `src/engine/filter.cc`, `src/engine/filter_compile.h`, `src/engine/filter_compile.cc`, `src/engine/regex.h`, `src/engine/regex.cc`).

## Filter Predicates and Combinators

Filters are constructed as immutable trees of `Filter::Node`:

- **Constants**: `Filter::All()` (matches every record), `Filter::None()` (matches no record).
- **Timestamp range**: `Filter::TimeRange(from_ns, to_ns)` — matches records with `has_time(i)` and `timestamp_ns(i) >= from_ns && timestamp_ns(i) < to_ns`. Records without a timestamp do not match.
- **Text predicates (`TextOp`)**: Operate on `FieldRef::Raw()` (the record's raw JSON) or `FieldRef::Attr(key)` (first attribute with `key`, or `""` if missing), with `Case::kSensitive` or `Case::kInsensitive` (ASCII A–Z folding):
  - `TextOp::kContains` (`Filter::Contains`, `Filter::AttrContains`)
  - `TextOp::kEquals` (`Filter::AttrEquals`)
  - `TextOp::kPrefix`
  - `TextOp::kExists` (`Filter::Exists`, true when the text is non-empty)
  - `Filter::ContainsAny(literals, case)` — OR of `Contains` predicates (or `Filter::None()` if `literals` is empty).
- **Regular expressions**: `Filter::Regex(pattern, where, case)` — PCRE2 search on raw JSON or an attribute value.
- **Boolean combinators**: `operator&&`, `operator||`, and `operator!` (simplifying `All && x -> x`, `All || x -> All`, `!All -> None`).

## Compilation (`CompiledFilter`)

`Session::Create()` compiles the primary filter, all tags, and all probes once:

1. **Negation Normal Form (NNF)**: `ToNnf()` pushes `!` down to leaf predicates using De Morgan's laws (`!(a && b) -> !a || !b`, `!(a || b) -> !a && !b`) and flattens nested `AND`/`OR` nodes.
2. **Cost-based child ordering**: Children of each `AND` and `OR` are stably sorted by estimated evaluation cost so cheap predicates short-circuit expensive ones:
   - `kTime`, `kNone`: cost `1`
   - `kText` with `kExists`: cost `2`
   - `kText` with `kEquals` or `kPrefix`: cost `3`
   - `kText` with `kContains`: cost `4 + min(len, 64) / 16 + (raw ? 2 : 0)`
   - `kRegex`: cost `100`
3. **Flat representation**: Nodes and child indices are flattened into contiguous vectors (`nodes_`, `children_`). Case-insensitive text needles are pre-folded to lowercase at compile time.
4. **`RawText::kNone` enforcement**: If any compiled filter, tag, or probe references `FieldRef::Raw()` and `SessionSpec::raw == RawText::kNone`, `Session::Create()` fails with `StatusCode::kUnsupported`.

## PCRE2 Regular Expressions

When built with `FBMA_WITH_PCRE2` (`cmake/Pcre2.cmake`):

- Patterns are compiled via `pcre2_compile` with `PCRE2_UTF | PCRE2_MATCH_INVALID_UTF` (and `PCRE2_CASELESS` when case-insensitive). Invalid patterns fail `Session::Create()` with `StatusCode::kInvalidArgument` (with the PCRE2 error code in `Status::detail()`).
- `pcre2_jit_compile(code, PCRE2_JIT_COMPLETE)` is called as best-effort optimization; if JIT is unavailable, PCRE2 falls back to its interpreter.
- `Regex::Search()` is thread-safe and reuses a `thread_local` `pcre2_match_data` block per thread.

When built with `FBMA_WITH_PCRE2=OFF` (or PCRE2 is not found in `AUTO` mode), compiling any `Filter::Regex` returns `StatusCode::kUnsupported`.

## Match Tags (`SessionSpec::tags`)

A session accepts up to `kMaxTags = 63` additional filters alongside `SessionSpec::filter` (more than 63 returns `StatusCode::kLimitExceeded`):

- Each record is tested against `parts[0]` (the primary filter) and `parts[1..N]` (tags `0..N-1`), producing a 64-bit bitmask in `RecordBatch::tag_masks()`:
  - Bit `0`: primary filter passed.
  - Bit `k` (`1..63`): tag `k - 1` passed.
- A record is kept if **either** the primary filter or at least one tag passes (`mask != 0`).
- Counters: `Results::records_matched()` counts records where bit `0` is set; `Results::records_tagged()` counts records where bit `0` is clear and at least one tag bit is set (in non-explain sessions).

## Explain Mode (`SessionSpec::probes`)

A session accepts up to `kMaxProbes = 4096` probe filters (more than 4096 returns `StatusCode::kLimitExceeded`):

- When `probes` is non-empty, the session runs in explain mode: **every** non-old record is kept (`keep = true`) regardless of whether the primary filter or tags matched.
- Each kept record still populates `tag_masks()` (bit `0` for the primary filter, bits `1..63` for any tags) and `probes()`, which stores `probe_words() = (probes.size() + 63) / 64` 64-bit words per record. Bit `k % 64` of word `k / 64` is set if probe `k` matched.
