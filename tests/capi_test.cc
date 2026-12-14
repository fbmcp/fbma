// Author: Ioannis Brant-Ioannidis

// The C API end to end against the test server.

#include "fbma/fbma_c.h"

#include <cstdlib>
#include <string>

#include "gtest/gtest.h"
#include "tests/test_server.h"

extern "C" int fbma_capi_smoke(void);

namespace fbma::test {
namespace {

TEST(CApiTest, Smoke) { EXPECT_EQ(fbma_capi_smoke(), 0); }

TEST(CApiTest, ReadsPagesWithACursor) {
  TestServer server([](const Request& req, int) {
    const std::string page = req.Param("page");
    if (page == "1") {
      return Reply::Json(R"({"items":[{"id":"a","u":5,"s":"x"},)"
                         R"({"id":"b","u":7,"s":"y"}]})");
    }
    return Reply::Json(R"({"items":[]})");
  });
  fbma_context* ctx = fbma_context_create_with(nullptr);
  ASSERT_NE(ctx, nullptr);
  const std::string url = server.Url("/x");
  const std::string host = server.host();
  const char* hosts[] = {host.c_str()};
  fbma_name_value header = {"Authorization", "Bearer t"};
  fbma_source src;
  fbma_source_init(&src);
  EXPECT_EQ(src.paging_first, 1);
  src.url = url.c_str();
  src.allowed_hosts = hosts;
  src.allowed_host_count = 1;
  src.http_hosts = hosts;
  src.http_host_count = 1;
  src.headers = &header;
  src.header_count = 1;
  src.records = "/items";
  src.paging = FBMA_PAGING_PAGE_NUMBER;
  src.paging_param = "page";
  src.cursor_field = "/u";
  src.id_field = "/id";
  fbma_limits limits;
  fbma_limits_init(&limits);
  EXPECT_EQ(limits.max_pages, 10000u);
  fbma_filter* f = fbma_filter_attribute("s", 1, "y", 1, 0);
  fbma_session* s = nullptr;
  ASSERT_EQ(fbma_session_create(ctx, &src, &limits, f, nullptr, 0, nullptr, 0,
                                FBMA_RAW_JSON, &s),
            FBMA_OK);
  fbma_results* r = fbma_session_read(s, nullptr);
  ASSERT_EQ(fbma_results_status(r), FBMA_OK);
  EXPECT_EQ(fbma_results_pages(r), 2u);
  EXPECT_EQ(fbma_results_records_seen(r), 2u);
  EXPECT_EQ(fbma_results_records_matched(r), 1u);
  ASSERT_EQ(fbma_results_batch_count(r), 1u);
  fbma_batch_view v;
  ASSERT_EQ(fbma_results_batch(r, 0, &v), FBMA_OK);
  ASSERT_EQ(v.count, 1u);
  EXPECT_EQ(std::string(v.heap + (v.raw[0].offset & 0x7FFFFFFFu),
                        v.raw[0].length),
            R"({"id":"b","u":7,"s":"y"})");
  fbma_str cursor;
  ASSERT_EQ(fbma_results_cursor(r, &cursor), 1);
  const std::string token(cursor.data, cursor.size);
  EXPECT_EQ(token, R"(i:["7","b"])");

  fbma_read_request req;
  fbma_read_request_init(&req);
  req.after = token.data();
  req.after_size = token.size();
  req.has_after = 1;
  int calls = 0;
  fbma_results* r2 = fbma_session_read_each(
      s, &req,
      [](void* user, const fbma_batch_view*, const uint64_t*, const uint64_t*,
         size_t) {
        ++*static_cast<int*>(user);
        return FBMA_CONTINUE;
      },
      &calls);
  EXPECT_EQ(fbma_results_status(r2), FBMA_OK);
  EXPECT_EQ(fbma_results_records_old(r2), 2u);
  EXPECT_EQ(calls, 0);

  fbma_results_destroy(r2);
  fbma_results_destroy(r);
  fbma_session_destroy(s);
  fbma_filter_destroy(f);

  // A bad source is refused.
  src.paging_param = nullptr;
  EXPECT_EQ(fbma_session_create(ctx, &src, nullptr, nullptr, nullptr, 0,
                                nullptr, 0, FBMA_RAW_JSON, &s),
            FBMA_INVALID_ARGUMENT);
  src.paging = 99;
  EXPECT_EQ(fbma_session_create(ctx, &src, nullptr, nullptr, nullptr, 0,
                                nullptr, 0, FBMA_RAW_JSON, &s),
            FBMA_INVALID_ARGUMENT);
  fbma_context_destroy(ctx);
}

TEST(CApiTest, ErrorsAndStatus) {
  TestServer server([](const Request&, int) { return Reply{.status = 403}; });
  fbma_context* ctx = fbma_context_create_with(nullptr);
  const std::string url = server.Url("/x");
  const std::string host = server.host();
  const char* hosts[] = {host.c_str()};
  fbma_source src;
  fbma_source_init(&src);
  src.url = url.c_str();
  src.allowed_hosts = hosts;
  src.allowed_host_count = 1;
  src.http_hosts = hosts;
  src.http_host_count = 1;
  fbma_session* s = nullptr;
  ASSERT_EQ(fbma_session_create(ctx, &src, nullptr, nullptr, nullptr, 0,
                                nullptr, 0, FBMA_RAW_NONE, &s),
            FBMA_OK);
  fbma_results* r = fbma_session_read(s, nullptr);
  EXPECT_EQ(fbma_results_status(r), FBMA_SOURCE_ERROR);
  EXPECT_EQ(fbma_results_http_status(r), 403);
  const fbma_str e = fbma_results_error(r);
  EXPECT_NE(std::string(e.data, e.size).find("HTTP 403"), std::string::npos);
  fbma_str c;
  EXPECT_EQ(fbma_results_cursor(r, &c), 0);
  fbma_results_destroy(r);
  fbma_session_destroy(s);
  fbma_context_destroy(ctx);
}

}  // namespace
}  // namespace fbma::test
