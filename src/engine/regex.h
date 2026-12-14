// Author: Ioannis Brant-Ioannidis

// Regular expressions for Filter::Regex, backed by PCRE2 with JIT when the
// build has FBMA_WITH_PCRE2. Without it, Compile() returns kUnsupported.

#ifndef FBMA_SRC_ENGINE_REGEX_H_
#define FBMA_SRC_ENGINE_REGEX_H_

#include <memory>
#include <string_view>

#include "fbma/status.h"

namespace fbma::internal {

class Regex {
 public:
  static Result<std::shared_ptr<Regex>> Compile(std::string_view pattern,
                                                bool case_insensitive);
  ~Regex();
  Regex(const Regex&) = delete;
  Regex& operator=(const Regex&) = delete;

  // True if the pattern matches anywhere in `text`. Thread-safe.
  bool Search(std::string_view text) const;

 private:
  Regex() = default;
  void* code_ = nullptr;  // pcre2_code_8*.
};

}  // namespace fbma::internal

#endif  // FBMA_SRC_ENGINE_REGEX_H_
