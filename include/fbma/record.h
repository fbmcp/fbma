// Author: Ioannis Brant-Ioannidis

// The unified record, for records read from a web API.
//
// A record has one fixed slot, the timestamp, because ordering and time
// ranges need it for every source. Every other value is an attribute: a
// key/value pair whose key is the JSON field's name (see fbma/fbma.h).
//
// Records are stored in batches of up to 4096, column by column ("structure
// of arrays"), so a client can scan one column (all timestamps) without
// touching the rest. Text lives in the batch's own buffer; a text slot is a
// Span, an offset and a length into that buffer.

#ifndef FBMA_INCLUDE_FBMA_RECORD_H_
#define FBMA_INCLUDE_FBMA_RECORD_H_

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "fbma/export.h"

namespace fbma {

// Flags of a timestamp.
enum TimeFlags : uint16_t {
  kTimeNone = 0,
  kTimePresent = 1 << 0,  // timestamp_ns holds a value.
  kTimeHasZone = 1 << 1,  // The value gave a zone or offset ('Z', +02:00).
  kTimeEpoch = 1 << 3,    // Stored as a number since 1970.
};

// Flags of a record. Records are never malformed or truncated (a page that
// is not valid JSON fails the read); the values are kept so a batch reads
// like one whose records may carry them.
enum RecordFlags : uint8_t {
  kRecordNone = 0,
};

// Where a text value lies. Bit 31 of `offset` set: in the batch's own
// buffer (always, in fbma). Clear: in a buffer the batch does not own
// (never, in fbma).
struct Span {
  uint32_t offset = 0;
  uint32_t length = 0;
};
inline constexpr uint32_t kOwnedBit = 0x80000000u;

struct AttrSpan {
  Span key;
  Span value;
};

// One batch of records, stored column by column.
class FBMA_API RecordBatch {
 public:
  static constexpr size_t kCapacity = 4096;

  size_t size() const { return timestamps_.size(); }
  bool empty() const { return timestamps_.empty(); }
  uint32_t input_index() const { return input_index_; }

  int64_t timestamp_ns(size_t i) const { return timestamps_[i]; }
  uint16_t time_flags(size_t i) const { return time_flags_[i]; }
  bool has_time(size_t i) const { return time_flags_[i] & kTimePresent; }
  uint8_t flags(size_t i) const { return flags_[i]; }
  // Always 0: a record has no byte offset.
  uint64_t byte_offset(size_t i) const { return byte_offsets_[i]; }
  // The record's number within the read, from 1, counting every record
  // found in the pages.
  uint64_t line_number(size_t i) const { return line_numbers_[i]; }
  // The record's JSON as the API sent it, or "" when the session's raw
  // text is RawText::kNone.
  std::string_view raw(size_t i) const { return Text(raw_[i]); }

  uint32_t attr_begin(size_t i) const { return attr_begin_[i]; }
  uint32_t attr_count(size_t i) const { return attr_count_[i]; }
  std::string_view attr_key(size_t a) const { return Text(attrs_[a].key); }
  std::string_view attr_value(size_t a) const { return Text(attrs_[a].value); }
  // The value of the first attribute with this key, or "".
  std::string_view attribute(size_t i, std::string_view key) const;

  // Which filters record i passed: bit 0 the session's filter, bit k its
  // tag k - 1. Empty when the session has no tags and no probes.
  std::span<const uint64_t> tag_masks() const { return tags_; }
  // Explain sessions: probe_words() words per record; bit k % 64 of word
  // k / 64 says whether probe k passed.
  std::span<const uint64_t> probes() const { return probes_; }
  size_t probe_words() const { return probe_words_; }

  std::string_view Text(Span s) const {
    if (s.length == 0) return {};
    return std::string_view(heap_.data() + (s.offset & ~kOwnedBit), s.length);
  }

  // The columns, for zero-copy views (the C API).
  const int64_t* timestamps_data() const { return timestamps_.data(); }
  const uint16_t* time_flags_data() const { return time_flags_.data(); }
  const uint8_t* flags_data() const { return flags_.data(); }
  const Span* raw_data() const { return raw_.data(); }
  const uint64_t* byte_offsets_data() const { return byte_offsets_.data(); }
  const uint64_t* line_numbers_data() const { return line_numbers_.data(); }
  const uint32_t* attr_begin_data() const { return attr_begin_.data(); }
  const uint32_t* attr_count_data() const { return attr_count_.data(); }
  const AttrSpan* attrs_data() const { return attrs_.data(); }
  size_t attribute_total() const { return attrs_.size(); }
  const char* heap_data() const { return heap_.data(); }

 private:
  friend class BatchWriter;
  uint32_t input_index_ = 0;
  std::vector<int64_t> timestamps_;
  std::vector<uint16_t> time_flags_;
  std::vector<uint8_t> flags_;
  std::vector<Span> raw_;
  std::vector<uint64_t> byte_offsets_;
  std::vector<uint64_t> line_numbers_;
  std::vector<uint32_t> attr_begin_;
  std::vector<uint32_t> attr_count_;
  std::vector<AttrSpan> attrs_;
  std::vector<uint64_t> tags_;
  std::vector<uint64_t> probes_;
  size_t probe_words_ = 0;
  std::string heap_;
};

}  // namespace fbma

#endif  // FBMA_INCLUDE_FBMA_RECORD_H_
