// Author: Ioannis Brant-Ioannidis

// What a session refuses, and what a hostile API cannot make fbma do.

#include <string>

#include "fbma/fbma.h"
#include "gtest/gtest.h"
#include "tests/test_server.h"
#include "tests/test_util.h"

namespace fbma::test {
namespace {

SessionSpec Base() {
  SessionSpec spec;
  spec.source.url = "https://api.example/v1/x";
  spec.source.allowed_hosts = {"api.example"};
  return spec;
}

StatusCode CreateCode(const SessionSpec& spec) {
  return Session::Create(Ctx(), spec).status().code();
}

TEST(SpecTest, Refused) {
  EXPECT_EQ(CreateCode(Base()), StatusCode::kOk);
  std::vector<std::pair<const char*, SessionSpec>> bad;
  auto add = [&](const char* name, auto change) {
    SessionSpec s = Base();
    change(s);
    bad.emplace_back(name, std::move(s));
  };
  add("no hosts", [](SessionSpec& s) { s.source.allowed_hosts.clear(); });
  add("other host", [](SessionSpec& s) {
    s.source.url = "https://evil.example/x";
  });
  add("plain http", [](SessionSpec& s) {
    s.source.url = "http://api.example/x";
  });
  add("http host not allowed", [](SessionSpec& s) {
    s.source.http_hosts = {"other.example"};
  });
  add("user in url", [](SessionSpec& s) {
    s.source.url = "https://u:p@api.example/x";
  });
  add("header newline", [](SessionSpec& s) {
    s.source.headers = {{"X-A", "v\r\nX-B: injected"}};
  });
  add("header name", [](SessionSpec& s) {
    s.source.headers = {{"X A", "v"}};
  });
  add("bad pointer", [](SessionSpec& s) { s.source.records = "data"; });
  add("bad escape", [](SessionSpec& s) { s.source.time_field = "/a~2"; });
  add("cursor without id", [](SessionSpec& s) {
    s.source.cursor_field = "/u";
  });
  add("cursor param without field", [](SessionSpec& s) {
    s.source.cursor_param = "since";
  });
  add("page without param", [](SessionSpec& s) {
    s.source.paging.kind = Paging::kPageNumber;
  });
  add("token without pointer", [](SessionSpec& s) {
    s.source.paging = {.kind = Paging::kNextToken, .param = "c"};
  });
  add("size without param", [](SessionSpec& s) {
    s.source.paging = {.kind = Paging::kOffset, .param = "o", .size = 10};
  });
  add("ndjson with token", [](SessionSpec& s) {
    s.source.format = BodyFormat::kNdjson;
    s.source.paging = {.kind = Paging::kNextToken, .param = "c",
                       .token_pointer = "/n"};
  });
  add("field without name", [](SessionSpec& s) {
    s.source.fields = {{"", "/a"}};
  });
  add("field without pointer", [](SessionSpec& s) {
    s.source.fields = {{"a", ""}};
  });
  add("offset", [](SessionSpec& s) { s.source.time_offset_minutes = 5000; });
  add("no pages", [](SessionSpec& s) { s.limits.max_pages = 0; });
  add("huge pages", [](SessionSpec& s) {
    s.limits.max_page_bytes = (uint64_t{256} << 20) + 1;
  });
  add("ipv6 without brackets", [](SessionSpec& s) {
    s.source.allowed_hosts = {"api.example", "::1"};
  });
  for (const auto& [name, spec] : bad) {
    EXPECT_EQ(CreateCode(spec), StatusCode::kInvalidArgument) << name;
  }
  SessionSpec tags = Base();
  tags.tags.assign(kMaxTags + 1, Filter::All());
  EXPECT_EQ(CreateCode(tags), StatusCode::kLimitExceeded);
}

TEST(SpecTest, HttpForListedHostsOnly) {
  SessionSpec spec = Base();
  spec.source.url = "http://fbmcp-crud-real-estate:5130/api/houses";
  spec.source.allowed_hosts = {"fbmcp-crud-real-estate:5130"};
  EXPECT_EQ(CreateCode(spec), StatusCode::kInvalidArgument);
  spec.source.http_hosts = {"fbmcp-crud-real-estate:5130"};
  EXPECT_EQ(CreateCode(spec), StatusCode::kOk);
}

TEST(HostileApiTest, NextPageOnAnotherOrigin) {
  for (const char* next : {"http://evil.example/x", "http://127.0.0.1:1/x",
                           "https://127.0.0.1/x"}) {
    TestServer server([next](const Request& req, int) {
      if (req.path == "/x") {
        return Reply::Json(std::string(R"({"d":[{"a":1}],"next":")") + next +
                           "\"}");
      }
      return Reply::Json(R"({"d":[]})");
    });
    SessionSpec spec = Spec(server, "/x");
    spec.source.headers = {{"Authorization", "Bearer SECRET"}};
    spec.source.records = "/d";
    spec.source.paging = {.kind = Paging::kNextUrl, .token_pointer = "/next"};
    Results r = Make(spec)->Read();
    EXPECT_EQ(r.status().code(), StatusCode::kSourceError) << next;
    EXPECT_NE(r.error().find("another origin"), std::string::npos)
        << r.error();
    EXPECT_FALSE(r.cursor().has_value());
    EXPECT_EQ(server.requests().size(), 1u);
  }
}

TEST(HostileApiTest, LinkHeaderToAnotherOrigin) {
  TestServer server([](const Request&, int) {
    Reply r = Reply::Json("[]");
    r.headers.push_back({"Link", "<http://169.254.169.254/x>; rel=next"});
    return r;
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.paging.kind = Paging::kLinkHeader;
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_NE(r.error().find("another origin"), std::string::npos);
}

TEST(HostileApiTest, NextPageBackToTheFirst) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"({"d":[{"a":1}],"next":"/x"})");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.records = "/d";
  spec.source.paging = {.kind = Paging::kNextUrl, .token_pointer = "/next"};
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(server.requests().size(), 1u);
}

TEST(HostileApiTest, SameNextPageAgain) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"({"d":[{"a":1}],"next":"same"})");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.records = "/d";
  spec.source.paging = {.kind = Paging::kNextToken, .param = "c",
                        .token_pointer = "/next"};
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_NE(r.error().find("read already"), std::string::npos) << r.error();
  EXPECT_EQ(server.requests().size(), 2u);
}

TEST(HostileApiTest, NextTokenThatIsNotText) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"({"d":[],"next":{"evil":1}})");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.records = "/d";
  spec.source.paging = {.kind = Paging::kNextToken, .param = "c",
                        .token_pointer = "/next"};
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
}

// Nested values are skipped without recursion, so deep nesting is only
// text: it is kept as the attribute's value.
TEST(HostileApiTest, DeepNestingIsKeptAsText) {
  TestServer server([](const Request&, int) {
    return Reply::Json("[{\"a\":" + std::string(100000, '[') +
                       std::string(100000, ']') + "}]");
  });
  Results r = Make(Spec(server, "/x"))->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(Records(r)[0].Attr("a").size(), 200000u);
}

}  // namespace
}  // namespace fbma::test
