// Author: Ioannis Brant-Ioannidis

// Shared helpers for the read tests.

#ifndef FBMA_TESTS_TEST_UTIL_H_
#define FBMA_TESTS_TEST_UTIL_H_

#include <map>
#include <memory>
#include <string>
#include <vector>

#include "gtest/gtest.h"
#include "tests/test_server.h"

#include "fbma/fbma.h"

namespace fbma::test {

// One context for the process: it reads FBMA_LICENSE.
inline const Context& Ctx() {
  static const Context ctx;
  return ctx;
}

// A spec that reads `path` from the test server over plain http.
inline SessionSpec Spec(const TestServer& server, const std::string& path) {
  SessionSpec spec;
  spec.source.url = server.Url(path);
  spec.source.allowed_hosts = {server.host()};
  spec.source.http_hosts = {server.host()};
  spec.limits.max_retry_wait_ms = 50;
  return spec;
}

inline std::unique_ptr<Session> Make(SessionSpec spec) {
  Result<std::unique_ptr<Session>> s = Session::Create(Ctx(), std::move(spec));
  EXPECT_TRUE(s.ok()) << static_cast<int>(s.status().code());
  return s.ok() ? std::move(*s) : nullptr;
}

// A kept record, copied out of its batch.
struct Rec {
  int64_t ts = 0;
  uint16_t time_flags = 0;
  uint64_t line = 0;
  std::string raw;
  std::vector<std::pair<std::string, std::string>> attrs;
  uint64_t tags = 0;

  std::string Attr(const std::string& key) const {
    for (const auto& [k, v] : attrs) {
      if (k == key) return v;
    }
    return "<missing>";
  }
};

inline std::vector<Rec> Records(const Results& r) {
  std::vector<Rec> out;
  for (const RecordBatch& b : r.batches()) {
    for (size_t i = 0; i < b.size(); ++i) {
      Rec rec;
      rec.ts = b.timestamp_ns(i);
      rec.time_flags = b.time_flags(i);
      rec.line = b.line_number(i);
      rec.raw = std::string(b.raw(i));
      for (uint32_t a = b.attr_begin(i); a < b.attr_begin(i) + b.attr_count(i);
           ++a) {
        rec.attrs.emplace_back(std::string(b.attr_key(a)),
                               std::string(b.attr_value(a)));
      }
      if (!b.tag_masks().empty()) rec.tags = b.tag_masks()[i];
      out.push_back(std::move(rec));
    }
  }
  return out;
}

// A JSON array of n records {"id":"r<k>","n":k}, from `start`.
inline std::string Items(int start, int n) {
  std::string s = "[";
  for (int k = start; k < start + n; ++k) {
    if (k != start) s += ",";
    s += "{\"id\":\"r" + std::to_string(k) + "\",\"n\":" + std::to_string(k) +
         "}";
  }
  return s + "]";
}

}  // namespace fbma::test

#endif  // FBMA_TESTS_TEST_UTIL_H_
