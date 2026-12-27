// Author: Ioannis Brant-Ioannidis

// Reading records from a test server: attributes, paging, time, cursor,
// filters.

#include <atomic>
#include <string>
#include <thread>
#include <vector>

#include "gtest/gtest.h"
#include "tests/test_server.h"
#include "tests/test_util.h"

#include "fbma/fbma.h"

namespace fbma::test {
namespace {

TEST(ReadTest, TopLevelArrayFollowsJsonRules) {
  TestServer server([](const Request&, int) {
    return Reply::Json(
        R"([{"id":7,"name":"a\"bé","ok":true,"none":null,)"
        R"("obj":{"x":[1,2]},"arr":[1, "two"],"f":1.50},  {"id":8}])");
  });
  auto s = Make(Spec(server, "/items"));
  ASSERT_TRUE(s);
  Results r = s->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  const std::vector<Rec> recs = Records(r);
  ASSERT_EQ(recs.size(), 2u);
  const Rec& a = recs[0];
  EXPECT_EQ(a.Attr("id"), "7");
  EXPECT_EQ(a.Attr("name"), "a\"b\xc3\xa9");
  EXPECT_EQ(a.Attr("ok"), "true");
  EXPECT_EQ(a.Attr("none"), "null");
  EXPECT_EQ(a.Attr("obj"), R"({"x":[1,2]})");
  EXPECT_EQ(a.Attr("arr"), R"([1, "two"])");
  EXPECT_EQ(a.Attr("f"), "1.50");
  EXPECT_EQ(a.raw, R"({"id":7,"name":"a\"bé","ok":true,"none":null,)"
                   R"("obj":{"x":[1,2]},"arr":[1, "two"],"f":1.50})");
  EXPECT_EQ(a.line, 1u);
  EXPECT_EQ(recs[1].raw, R"({"id":8})");
  EXPECT_EQ(recs[1].line, 2u);
  EXPECT_EQ(recs[1].attrs.size(), 1u);
  EXPECT_EQ(r.records_seen(), 2u);
  EXPECT_EQ(r.records_matched(), 2u);
  EXPECT_EQ(r.pages(), 1u);
  EXPECT_EQ(r.requests(), 1u);
  EXPECT_FALSE(r.cursor().has_value());
}

TEST(ReadTest, EscapedKeysAndRecordsThatAreNotObjects) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"([{"a\nb":1,"ab":2}, 5, "text", [1], {}])");
  });
  auto s = Make(Spec(server, "/x"));
  Results r = s->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  const std::vector<Rec> recs = Records(r);
  ASSERT_EQ(recs.size(), 5u);
  EXPECT_EQ(recs[0].Attr("a\nb"), "1");
  EXPECT_EQ(recs[0].Attr("ab"), "2");
  EXPECT_EQ(recs[1].raw, "5");
  EXPECT_TRUE(recs[1].attrs.empty());
  EXPECT_EQ(recs[2].raw, "\"text\"");
  EXPECT_EQ(recs[3].raw, "[1]");
  EXPECT_EQ(recs[4].raw, "{}");
  EXPECT_TRUE(recs[4].attrs.empty());
}

TEST(ReadTest, RecordsAtAPointerAndNullMeansNone) {
  TestServer server([](const Request& req, int) {
    if (req.path == "/null") return Reply::Json(R"({"data":{"items":null}})");
    if (req.path == "/missing") return Reply::Json(R"({"other":[]})");
    return Reply::Json(
        R"({"meta":{"n":2},"data":{"items":[{"k":1},{"k":2}]}})");
  });
  SessionSpec spec = Spec(server, "/ok");
  spec.source.records = "/data/items";
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 2u);

  spec.source.url = server.Url("/null");
  r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 0u);

  spec.source.url = server.Url("/missing");
  r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_NE(r.error().find("no array of records at /data/items"),
            std::string::npos)
      << r.error();
}

TEST(ReadTest, InvalidJsonFailsTheRead) {
  TestServer server([](const Request& req, int) {
    if (req.path == "/trailing") return Reply::Json("[{\"a\":1}] x");
    if (req.path == "/object") return Reply::Json("{\"a\":1}");
    return Reply::Json("[{\"a\":1},{\"b\":}]");
  });
  for (const char* path : {"/bad", "/trailing", "/object"}) {
    Results r = Make(Spec(server, path))->Read();
    EXPECT_EQ(r.status().code(), StatusCode::kSourceError) << path;
    EXPECT_NE(r.error().find("page 1"), std::string::npos) << r.error();
    EXPECT_FALSE(r.cursor().has_value());
  }
}

TEST(ReadTest, NamedFieldsWithNestedPointers) {
  TestServer server([](const Request&, int) {
    return Reply::Json(
        R"([{"id":1,"user":{"name":"ann","tags":["x","y"]},"meta":{"at":"2026-11-29T10:00:00Z"}},)"
        R"({"id":2,"user":{}}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.fields = {
      {"who", "/user/name"}, {"first_tag", "/user/tags/0"}, {"id", "/id"}};
  spec.source.time_field = "/meta/at";
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  const std::vector<Rec> recs = Records(r);
  ASSERT_EQ(recs.size(), 2u);
  ASSERT_EQ(recs[0].attrs.size(), 3u);
  EXPECT_EQ(recs[0].attrs[0].first, "who");
  EXPECT_EQ(recs[0].attrs[0].second, "ann");
  EXPECT_EQ(recs[0].Attr("first_tag"), "x");
  EXPECT_EQ(recs[0].Attr("id"), "1");
  EXPECT_EQ(recs[0].ts, 1795946400LL * 1000000000LL);
  EXPECT_EQ(recs[1].attrs.size(), 1u);
  EXPECT_EQ(recs[1].time_flags, kTimeNone);
  EXPECT_EQ(r.bad_times(), 0u);
}

TEST(ReadTest, NamedTopLevelFieldsKeepTheSpecOrder) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"([{"b":"2","a":"1","c":"3"}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.fields = {{"C", "/c"}, {"A", "/a"}};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  const std::vector<Rec> recs = Records(r);
  ASSERT_EQ(recs[0].attrs.size(), 2u);
  EXPECT_EQ(recs[0].attrs[0], (std::pair<std::string, std::string>{"C", "3"}));
  EXPECT_EQ(recs[0].attrs[1], (std::pair<std::string, std::string>{"A", "1"}));
}

TEST(ReadTest, TimesFromTextAndNumbers) {
  TestServer server([](const Request&, int) {
    return Reply::Json(
        R"([{"t":"2026-11-29T10:00:00+02:00"},{"t":1795946400000},)"
        R"({"t":1795946400500.5},{"t":"soon"},{"t":true},{"t":null},{}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.time_field = "/t";
  spec.source.time_unit = TimeUnit::kMilliseconds;
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  const std::vector<Rec> recs = Records(r);
  ASSERT_EQ(recs.size(), 7u);
  EXPECT_EQ(recs[0].ts, (1795946400LL - 7200) * 1000000000LL);
  EXPECT_EQ(recs[1].ts, 1795946400LL * 1000000000LL);
  EXPECT_EQ(recs[1].time_flags, kTimePresent | kTimeEpoch);
  EXPECT_EQ(recs[2].ts, 1795946400500500000LL);
  EXPECT_EQ(recs[3].time_flags, kTimeNone);
  EXPECT_EQ(recs[4].time_flags, kTimeNone);
  EXPECT_EQ(recs[5].time_flags, kTimeNone);
  EXPECT_EQ(r.bad_times(), 2u);  // "soon" and true.
  // The time field stays an attribute.
  EXPECT_EQ(recs[0].Attr("t"), "2026-11-29T10:00:00+02:00");
}

TEST(ReadTest, RawNoneStillGivesValues) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"([{"a":"x\ty","b":2}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.raw = RawText::kNone;
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok());
  const std::vector<Rec> recs = Records(r);
  EXPECT_EQ(recs[0].raw, "");
  EXPECT_EQ(recs[0].Attr("a"), "x\ty");
  EXPECT_EQ(recs[0].Attr("b"), "2");

  spec.filter = Filter::Text(FieldRef::Raw(), TextOp::kContains, "x");
  EXPECT_EQ(Session::Create(Ctx(), spec).status().code(),
            StatusCode::kUnsupported);
}

TEST(ReadTest, Ndjson) {
  TestServer server([](const Request&, int) {
    return Reply::Json(
        "{\"a\":1}\n\n  {\"a\":2,\"s\":\"q\\\"\"}  \r\n{\"a\":3}");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.format = BodyFormat::kNdjson;
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  const std::vector<Rec> recs = Records(r);
  ASSERT_EQ(recs.size(), 3u);
  EXPECT_EQ(recs[1].raw, "{\"a\":2,\"s\":\"q\\\"\"}");
  EXPECT_EQ(recs[1].Attr("s"), "q\"");
  EXPECT_EQ(recs[2].Attr("a"), "3");

  TestServer bad([](const Request&, int) {
    return Reply::Json("{\"a\":1}\n{\"a\":2} junk\n");
  });
  spec = Spec(bad, "/x");
  spec.source.format = BodyFormat::kNdjson;
  r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_NE(r.error().find("line 2"), std::string::npos) << r.error();
}

TEST(ReadTest, ManyRecordsFillManyBatches) {
  constexpr int kN = 10000;
  TestServer server(
      [](const Request&, int) { return Reply::Json(Items(0, kN)); });
  auto s = Make(Spec(server, "/x"));
  Results r = s->Read();
  ASSERT_TRUE(r.ok());
  EXPECT_EQ(r.record_count(), static_cast<size_t>(kN));
  EXPECT_EQ(r.batches().size(), 3u);
  const std::vector<Rec> recs = Records(r);
  for (int k = 0; k < kN; k += 997) {
    EXPECT_EQ(recs[k].Attr("id"), "r" + std::to_string(k));
    EXPECT_EQ(recs[k].Attr("n"), std::to_string(k));
  }
}

// ---------------------------------------------------------------------------
// Paging
// ---------------------------------------------------------------------------

TEST(PagingTest, PageNumberEndsAtAShortPage) {
  TestServer server([](const Request& req, int) {
    const int page = std::stoi(req.Param("page"));
    EXPECT_EQ(req.Param("per_page"), "3");
    return Reply::Json(Items((page - 1) * 3, page < 3 ? 3 : 2));
  });
  SessionSpec spec = Spec(server, "/x?sort=asc");
  spec.source.paging = {.kind = Paging::kPageNumber,
                        .param = "page",
                        .first = 1,
                        .size_param = "per_page",
                        .size = 3};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 8u);
  EXPECT_EQ(r.pages(), 3u);
  const std::vector<Request> reqs = server.requests();
  ASSERT_EQ(reqs.size(), 3u);
  EXPECT_EQ(reqs[0].query, "sort=asc&page=1&per_page=3");
  EXPECT_EQ(Records(r)[7].line, 8u);
}

TEST(PagingTest, PageNumberWithoutSizeEndsAtAnEmptyPage) {
  TestServer server([](const Request& req, int) {
    const int page = std::stoi(req.Param("p"));
    return Reply::Json(page <= 1 ? Items(page * 10, 10) : "[]");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.paging = {.kind = Paging::kPageNumber, .param = "p", .first = 0};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 20u);
  EXPECT_EQ(r.pages(), 3u);
}

TEST(PagingTest, Offset) {
  TestServer server([](const Request& req, int) {
    const int offset = std::stoi(req.Param("offset"));
    return Reply::Json(offset < 9 ? Items(offset, std::min(4, 9 - offset))
                                  : "[]");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.paging = {.kind = Paging::kOffset,
                        .param = "offset",
                        .size_param = "limit",
                        .size = 4};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 9u);
  const std::vector<Request> reqs = server.requests();
  ASSERT_EQ(reqs.size(), 3u);
  EXPECT_EQ(reqs[1].Param("offset"), "4");
  EXPECT_EQ(reqs[2].Param("offset"), "8");
}

TEST(PagingTest, NextToken) {
  TestServer server([](const Request& req, int) {
    const std::string c = req.Param("cursor");
    if (c.empty()) {
      return Reply::Json(R"({"items":[{"a":1}],"next":"tok 2"})");
    }
    if (c == "tok+2") {  // A space in a query is sent as +.
      return Reply::Json(R"({"items":[{"a":2}],"next":42})");
    }
    if (c == "42") return Reply::Json(R"({"items":[{"a":3}],"next":null})");
    return Reply{.status = 400};
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.records = "/items";
  spec.source.paging = {
      .kind = Paging::kNextToken, .param = "cursor", .token_pointer = "/next"};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 3u);
  EXPECT_EQ(r.pages(), 3u);
}

TEST(PagingTest, NextUrlRelativeAndAbsoluteKeepsQueryParams) {
  TestServer* self = nullptr;
  TestServer server([&self](const Request& req, int) {
    if (req.path == "/x") {
      return Reply::Json(R"({"data":[{"a":1}],"links":{"next":"/x2?page=2"}})");
    }
    if (req.path == "/x2") {
      const std::string next = self->Url("/x3?page=3&key=mine");
      return Reply::Json(R"({"data":[{"a":2}],"links":{"next":")" + next +
                         "\"}}");
    }
    return Reply::Json(R"({"data":[{"a":3}],"links":{"next":""}})");
  });
  self = &server;
  SessionSpec spec = Spec(server, "/x");
  spec.source.query = {{"key", "k1"}};
  spec.source.records = "/data";
  spec.source.paging = {.kind = Paging::kNextUrl,
                        .token_pointer = "/links/next"};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 3u);
  const std::vector<Request> reqs = server.requests();
  ASSERT_EQ(reqs.size(), 3u);
  EXPECT_EQ(reqs[0].query, "key=k1");
  // A next URL without the parameter gets it; one with it keeps its own.
  EXPECT_EQ(reqs[1].query, "page=2&key=k1");
  EXPECT_EQ(reqs[2].query, "page=3&key=mine");
}

TEST(PagingTest, LinkHeader) {
  TestServer server([](const Request& req, int) {
    Reply r = Reply::Json(Items(0, 2));
    if (req.Param("page").empty()) {
      r.headers.push_back({"Link",
                           "<https://other.example/x?page=9>; rel=\"last\", "
                           "</x?page=2>; rel=\"next\""});
    }
    return r;
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.paging.kind = Paging::kLinkHeader;
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 4u);
  EXPECT_EQ(r.pages(), 2u);
  EXPECT_EQ(server.connections(), 1u);  // The connection is kept.
}

TEST(PagingTest, MaxPages) {
  TestServer server(
      [](const Request& req, int) { return Reply::Json(Items(0, 1)); });
  SessionSpec spec = Spec(server, "/x");
  spec.source.paging = {.kind = Paging::kPageNumber, .param = "page"};
  spec.limits.max_pages = 5;
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kLimitExceeded);
  EXPECT_EQ(r.record_count(), 5u);
  EXPECT_EQ(server.requests().size(), 5u);
}

TEST(PagingTest, MaxRecords) {
  TestServer server(
      [](const Request&, int) { return Reply::Json(Items(0, 50)); });
  SessionSpec spec = Spec(server, "/x");
  spec.limits.max_records = 10;
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kLimitExceeded);
  EXPECT_NE(r.error().find("more than 10 records"), std::string::npos);
}

// ---------------------------------------------------------------------------
// Cursor
// ---------------------------------------------------------------------------

// An API whose records come in no order; `since` is inclusive.
struct Store {
  struct Row {
    std::string id;
    std::string updated;
  };
  std::vector<Row> rows;

  Reply Serve(const Request& req) const {
    std::string since = req.Param("since");
    for (const char* esc : {"%3A", "%3a"}) {
      for (size_t i; (i = since.find(esc)) != std::string::npos;) {
        since.replace(i, 3, ":");
      }
    }
    std::string body = "[";
    for (const Row& r : rows) {
      if (!since.empty() && r.updated < since) continue;
      if (body.size() > 1) body += ",";
      body += R"({"id":")" + r.id + R"(","updated":")" + r.updated + "\"}";
    }
    return Reply::Json(body + "]");
  }
};

TEST(CursorReadTest, LargestValueAndIdsAtTheEdge) {
  Store store;
  store.rows = {{"a", "2026-11-29T10:00:02Z"},
                {"b", "2026-11-29T10:00:05Z"},
                {"c", "2026-11-29T10:00:01Z"},
                {"d", "2026-11-29T10:00:05Z"}};
  std::mutex mu;
  TestServer server([&](const Request& req, int) {
    std::lock_guard<std::mutex> lock(mu);
    return store.Serve(req);
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.cursor_field = "/updated";
  spec.source.id_field = "/id";
  spec.source.cursor_param = "since";
  auto s = Make(spec);

  Results r1 = s->Read();
  ASSERT_TRUE(r1.ok()) << r1.error();
  EXPECT_EQ(r1.record_count(), 4u);
  ASSERT_TRUE(r1.cursor().has_value());
  EXPECT_EQ(*r1.cursor(), R"(d:["2026-11-29T10:00:05Z","b","d"])");

  // Nothing new: the API returns b and d again (since is inclusive), and
  // both are dropped.
  ReadRequest req;
  req.after = r1.cursor();
  Results r2 = s->Read(req);
  ASSERT_TRUE(r2.ok()) << r2.error();
  EXPECT_EQ(r2.record_count(), 0u);
  EXPECT_EQ(r2.records_old(), 2u);
  EXPECT_EQ(*r2.cursor(), *r1.cursor());
  EXPECT_EQ(server.requests().back().Param("since"),
            "2026-11-29T10%3a00%3a05Z");

  // A new record at the same second, and one later.
  {
    std::lock_guard<std::mutex> lock(mu);
    store.rows.push_back({"e", "2026-11-29T10:00:05Z"});
  }
  Results r3 = s->Read(req);
  ASSERT_TRUE(r3.ok());
  ASSERT_EQ(r3.record_count(), 1u);
  EXPECT_EQ(Records(r3)[0].Attr("id"), "e");
  EXPECT_EQ(*r3.cursor(), R"(d:["2026-11-29T10:00:05Z","b","d","e"])");

  {
    std::lock_guard<std::mutex> lock(mu);
    store.rows.push_back({"f", "2026-11-29T10:00:09Z"});
  }
  req.after = r3.cursor();
  Results r4 = s->Read(req);
  ASSERT_EQ(r4.record_count(), 1u);
  EXPECT_EQ(*r4.cursor(), R"(d:["2026-11-29T10:00:09Z","f"])");
}

TEST(CursorReadTest, TimesCompareAsTimesNotText) {
  TestServer server([](const Request&, int) {
    // 09:30Z is later than 10:00+02:00 (08:00Z), though smaller as text.
    return Reply::Json(R"([{"id":1,"u":"2026-11-29T10:00:00+02:00"},)"
                       R"({"id":2,"u":"2026-11-29T09:30:00Z"}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.cursor_field = "/u";
  spec.source.id_field = "/id";
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok());
  EXPECT_EQ(*r.cursor(), R"(d:["2026-11-29T09:30:00Z","2"])");
}

TEST(CursorReadTest, NumbersAndFilteredRecordsAndMissingValues) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"([{"id":"x","v":9,"s":"skip"},{"id":"y","v":10},)"
                       R"({"id":"z"},{"v":11},{"id":"w","v":2}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.cursor_field = "/v";
  spec.source.id_field = "/id";
  spec.filter = Filter::AttrEquals("id", "w");
  auto s = Make(spec);
  Results r = s->Read();
  ASSERT_TRUE(r.ok());
  EXPECT_EQ(r.record_count(), 1u);
  // The filter does not hide records from the cursor.
  EXPECT_EQ(*r.cursor(), R"(i:["10","y"])");
  EXPECT_EQ(r.records_without_cursor(), 2u);

  // Without cursor_param the API returns everything; fbma drops the old.
  ReadRequest req;
  req.after = r.cursor();
  spec.filter = Filter::All();
  Results r2 = Make(spec)->Read(req);
  ASSERT_TRUE(r2.ok());
  EXPECT_EQ(r2.records_old(), 3u);
  // z and {"v":11} have no cursor value or id: kept.
  EXPECT_EQ(r2.record_count(), 2u);
}

TEST(CursorReadTest, NoCursorAfterAnErrorOrAStop) {
  TestServer server([](const Request& req, int) {
    if (req.Param("page") == "2") return Reply{.status = 404};
    return Reply::Json(R"([{"id":1,"v":1}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.cursor_field = "/v";
  spec.source.id_field = "/id";
  spec.source.paging = {.kind = Paging::kPageNumber, .param = "page"};
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(r.http_status(), 404);
  EXPECT_FALSE(r.cursor().has_value());

  spec.source.paging = {};
  Results stopped =
      Make(spec)->Read({}, [](const RecordBatch&) { return Action::kStopAll; });
  EXPECT_EQ(stopped.status().code(), StatusCode::kCancelled);
  EXPECT_FALSE(stopped.cursor().has_value());
}

TEST(CursorReadTest, BadTokensAndMissingCursorField) {
  TestServer server([](const Request&, int) { return Reply::Json("[]"); });
  SessionSpec spec = Spec(server, "/x");
  spec.source.cursor_field = "/v";
  spec.source.id_field = "/id";
  auto s = Make(spec);
  for (const char* bad : {"", "42", "i:42", "i:[\"x\"]", "d:[\"soon\"]",
                          "q:[\"1\"]", "t:[\"a\",]", "i:[\"1\"] "}) {
    ReadRequest req;
    req.after = bad;
    Results r = s->Read(req);
    EXPECT_EQ(r.status().code(), StatusCode::kInvalidArgument) << bad;
  }
  // No record: the token stays.
  ReadRequest req;
  req.after = R"(t:["k","a"])";
  Results r = s->Read(req);
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(*r.cursor(), R"(t:["k","a"])");

  auto plain = Make(Spec(server, "/x"));
  EXPECT_EQ(plain->Read(req).status().code(), StatusCode::kInvalidArgument);
}

TEST(CursorReadTest, TooManyIdsAtTheEdge) {
  TestServer server([](const Request&, int) {
    std::string b = "[";
    for (int i = 0; i < 20; ++i) {
      b += std::string(i ? "," : "") + R"({"id":)" + std::to_string(i) +
           R"(,"v":"same"})";
    }
    return Reply::Json(b + "]");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.cursor_field = "/v";
  spec.source.id_field = "/id";
  spec.limits.max_cursor_ids = 10;
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kLimitExceeded);
  EXPECT_FALSE(r.cursor().has_value());
}

// ---------------------------------------------------------------------------
// Filters, tags, probes, callbacks, threads
// ---------------------------------------------------------------------------

TEST(FilterReadTest, FilterTagsAndProbes) {
  TestServer server([](const Request&, int) {
    return Reply::Json(R"([{"s":"failed","n":1},{"s":"ok","n":2},)"
                       R"({"s":"slow","n":3}])");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.filter = Filter::AttrEquals("s", "failed");
  spec.tags = {Filter::AttrEquals("s", "slow")};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok());
  const std::vector<Rec> recs = Records(r);
  ASSERT_EQ(recs.size(), 2u);
  EXPECT_EQ(recs[0].tags, 1u);
  EXPECT_EQ(recs[1].tags, 2u);
  EXPECT_EQ(r.records_matched(), 1u);
  EXPECT_EQ(r.records_tagged(), 1u);

  SessionSpec explain = Spec(server, "/x");
  explain.probes = {Filter::AttrEquals("n", "2"),
                    Filter::Text(FieldRef::Raw(), TextOp::kContains, "ow")};
  Results e = Make(explain)->Read();
  ASSERT_TRUE(e.ok());
  ASSERT_EQ(e.record_count(), 3u);
  const RecordBatch& b = e.batches()[0];
  EXPECT_EQ(b.probes()[0], 0u);
  EXPECT_EQ(b.probes()[1], 1u);
  EXPECT_EQ(b.probes()[2], 2u);
}

TEST(FilterReadTest, CallbackReusesOneBatchAndCanStop) {
  TestServer server(
      [](const Request& req, int) { return Reply::Json(Items(0, 5000)); });
  SessionSpec spec = Spec(server, "/x");
  spec.source.paging = {.kind = Paging::kPageNumber, .param = "page"};
  spec.limits.max_pages = 1000;
  int batches = 0;
  Results r = Make(spec)->Read({}, [&](const RecordBatch& b) {
    ++batches;
    return batches == 3 ? Action::kStopAll : Action::kContinue;
  });
  EXPECT_EQ(r.status().code(), StatusCode::kCancelled);
  EXPECT_EQ(batches, 3);
  EXPECT_TRUE(r.batches().empty());
  // The fetcher stopped soon: at most a few pages ahead.
  EXPECT_LE(server.requests().size(), 6u);
}

TEST(FilterReadTest, ReadsRunAtTheSameTime) {
  TestServer server([](const Request& req, int) {
    const int page = std::stoi(req.Param("page"));
    return Reply::Json(page <= 4 ? Items(page * 100, 100) : "[]");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.source.paging = {.kind = Paging::kPageNumber, .param = "page"};
  auto s = Make(spec);
  std::vector<std::thread> threads;
  std::atomic<int> good{0};
  for (int t = 0; t < 8; ++t) {
    threads.emplace_back([&] {
      Results r = s->Read();
      if (r.ok() && r.record_count() == 400) ++good;
    });
  }
  for (std::thread& t : threads) t.join();
  EXPECT_EQ(good.load(), 8);
}

}  // namespace
}  // namespace fbma::test
