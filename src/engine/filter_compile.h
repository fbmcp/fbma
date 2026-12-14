// Author: Ioannis Brant-Ioannidis

// Compiled filters.
//
// Compiling does two things once per Session:
//  1. Pushes every NOT down to the predicates (negation normal form).
//  2. Sorts the children of AND / OR so cheap tests run first (time
//     before text, text before regex).
// A compiled filter is then tested on each record as it is read.

#ifndef FBMA_SRC_ENGINE_FILTER_COMPILE_H_
#define FBMA_SRC_ENGINE_FILTER_COMPILE_H_

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "fbma/filter.h"
#include "fbma/record.h"
#include "fbma/status.h"

namespace fbma::internal {

class Regex;  // PCRE2 wrapper (regex.cc).

class CompiledFilter {
 public:
  CompiledFilter();
  ~CompiledFilter();
  CompiledFilter(CompiledFilter&&) noexcept;
  CompiledFilter& operator=(CompiledFilter&&) noexcept;

  static Result<CompiledFilter> Compile(const Filter& filter);

  bool match_all() const { return nodes_.empty(); }
  // True when some predicate reads the raw text.
  bool reads_raw() const { return reads_raw_; }

  // Does record i of `batch` pass?
  bool Matches(const RecordBatch& batch, size_t i) const {
    return nodes_.empty() || Eval(0, batch, i);
  }

 private:
  struct CNode {
    Filter::Node::Kind kind = Filter::Node::Kind::kAnd;
    bool negate = false;
    uint32_t first_child = 0;  // Index into children_.
    uint32_t child_count = 0;
    int64_t from_ns = 0, to_ns = 0;
    FieldRef::Kind where = FieldRef::Kind::kRaw;
    std::string key;
    TextOp op = TextOp::kContains;
    std::string value;  // Folded to lower case when ci.
    bool ci = false;
    std::shared_ptr<Regex> regex;
    int cost = 0;
  };

  bool Eval(uint32_t node, const RecordBatch& batch, size_t i) const;

  std::vector<CNode> nodes_;        // Node 0 is the root.
  std::vector<uint32_t> children_;  // Child node indices.
  bool reads_raw_ = false;
};

// ASCII case-insensitive search; `needle` must be lower case.
size_t FindFolded(std::string_view hay, std::string_view needle);

}  // namespace fbma::internal

#endif  // FBMA_SRC_ENGINE_FILTER_COMPILE_H_
