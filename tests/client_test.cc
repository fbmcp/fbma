// Author: Ioannis Brant-Ioannidis

// The HTTP layer: URLs, hosts, retries, limits, TLS, and what errors may
// say.

#include "src/http/client.h"

#include <chrono>
#include <string>

#include "fbma/fbma.h"
#include "gtest/gtest.h"
#include "tests/https_server.h"
#include "tests/test_server.h"
#include "tests/test_util.h"

namespace fbma::test {
namespace {

using internal::ClientOptions;
using internal::HostAllowed;
using internal::LinkNext;
using internal::ParseUrl;
using internal::Url;

TEST(UrlTest, ParsesAndResolves) {
  Url u, v;
  std::string err;
  ASSERT_TRUE(ParseUrl("HTTPS://Api.Example/v1/x?a=1", nullptr,
                       {{"b", "two words"}}, &u, &err));
  EXPECT_EQ(u.scheme, "https");
  EXPECT_EQ(u.host, "api.example");
  EXPECT_EQ(u.port, 443);
  EXPECT_EQ(u.path, "/v1/x");
  // The full URL keeps the host as written; checks use the lower case.
  EXPECT_EQ(u.full, "https://Api.Example/v1/x?a=1&b=two+words");
  EXPECT_EQ(u.Safe(), "https://api.example/v1/x");
  ASSERT_TRUE(ParseUrl("../y?p=2", &u, {}, &v, &err));
  EXPECT_EQ(v.full, "https://Api.Example/y?p=2");
  EXPECT_TRUE(v.SameOrigin(u));
  ASSERT_TRUE(ParseUrl("http://api.example:8080/z", &u, {}, &v, &err));
  EXPECT_FALSE(v.SameOrigin(u));
  EXPECT_EQ(v.Safe(), "http://api.example:8080/z");

  EXPECT_FALSE(ParseUrl("ftp://api.example/x", nullptr, {}, &u, &err));
  EXPECT_FALSE(ParseUrl("file:///etc/passwd", nullptr, {}, &u, &err));
  EXPECT_FALSE(ParseUrl("https://user:pw@api.example/", nullptr, {}, &u, &err));
  EXPECT_FALSE(ParseUrl("not a url", nullptr, {}, &u, &err));
}

TEST(UrlTest, OnlyMissingParams) {
  Url u;
  std::string err;
  ASSERT_TRUE(ParseUrl("https://a.example/x?key=theirs&b=1", nullptr,
                       {{"key", "mine"}, {"c", "3"}}, &u, &err,
                       /*only_missing=*/true));
  EXPECT_EQ(u.full, "https://a.example/x?key=theirs&b=1&c=3");
}

TEST(UrlTest, HostAllowList) {
  ClientOptions o;
  o.allowed_hosts = {"api.example", "Internal:5130", "[::1]:8080"};
  o.http_hosts = {"internal:5130"};
  std::string err;
  auto check = [&](const char* url) {
    Url u;
    EXPECT_TRUE(ParseUrl(url, nullptr, {}, &u, &err)) << url;
    return HostAllowed(o, u, &err);
  };
  EXPECT_TRUE(check("https://api.example/x"));
  EXPECT_TRUE(check("https://API.example:8443/x"));  // Any port.
  EXPECT_FALSE(check("http://api.example/x"));       // Not an http host.
  EXPECT_FALSE(check("https://evil.example/x"));
  EXPECT_FALSE(check("https://api.example.evil.example/x"));
  EXPECT_TRUE(check("http://internal:5130/x"));
  EXPECT_FALSE(check("http://internal:5131/x"));
  EXPECT_TRUE(check("https://[::1]:8080/x"));
  EXPECT_FALSE(check("https://[::1]:8081/x"));
}

TEST(UrlTest, LinkHeader) {
  EXPECT_EQ(LinkNext("<https://a/x?p=2>; rel=\"next\""), "https://a/x?p=2");
  EXPECT_EQ(LinkNext("<https://a/1>; rel=\"prev\", <https://a/3>; rel=next"),
            "https://a/3");
  EXPECT_EQ(LinkNext("<https://a/3>; rel=\"next last\""), "https://a/3");
  EXPECT_EQ(LinkNext("<https://a/3>; rel=\"nextish\""), "");
  EXPECT_EQ(LinkNext("<https://a/3>; REL=\"NEXT\""), "https://a/3");
  EXPECT_EQ(LinkNext(""), "");
}

TEST(ClientTest, RetriesAfter429WithRetryAfter) {
  TestServer server([](const Request&, int n) {
    if (n == 0) {
      Reply r{.status = 429};
      r.headers.push_back({"Retry-After", "1"});
      return r;
    }
    return Reply::Json("[{\"a\":1}]");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.limits.max_retry_wait_ms = 5000;
  const auto start = std::chrono::steady_clock::now();
  Results r = Make(spec)->Read();
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                      std::chrono::steady_clock::now() - start)
                      .count();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.requests(), 2u);
  EXPECT_EQ(r.pages(), 1u);
  EXPECT_GE(ms, 950);
}

TEST(ClientTest, RetryAfterIsCapped) {
  TestServer server([](const Request&, int n) {
    if (n == 0) {
      Reply r{.status = 503};
      r.headers.push_back({"Retry-After", "3600"});
      return r;
    }
    return Reply::Json("[]");
  });
  SessionSpec spec = Spec(server, "/x");
  spec.limits.max_retry_wait_ms = 100;
  const auto start = std::chrono::steady_clock::now();
  Results r = Make(spec)->Read();
  EXPECT_TRUE(r.ok());
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(3));
}

TEST(ClientTest, ServerErrorsRetryThenFail) {
  TestServer server([](const Request&, int n) {
    return n < 2 ? Reply{.status = 500} : Reply::Json("[{\"a\":1}]");
  });
  SessionSpec spec = Spec(server, "/x");
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.requests(), 3u);

  TestServer down([](const Request&, int) { return Reply{.status = 502}; });
  spec = Spec(down, "/x");
  spec.limits.max_tries = 3;
  r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(r.http_status(), 502);
  EXPECT_EQ(r.requests(), 3u);
  EXPECT_NE(r.error().find("HTTP 502 from http://127.0.0.1:"),
            std::string::npos)
      << r.error();
}

TEST(ClientTest, ClientErrorsDoNotRetry) {
  TestServer server([](const Request&, int) { return Reply{.status = 401}; });
  Results r = Make(Spec(server, "/x"))->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(r.http_status(), 401);
  EXPECT_EQ(r.requests(), 1u);
}

TEST(ClientTest, RedirectsAreNotFollowed) {
  TestServer server([](const Request& req, int) {
    if (req.path == "/x") {
      Reply r{.status = 302};
      r.headers.push_back({"Location", "http://169.254.169.254/latest"});
      return r;
    }
    return Reply::Json("[]");
  });
  Results r = Make(Spec(server, "/x"))->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(r.http_status(), 302);
  EXPECT_NE(r.error().find("redirects are not followed"), std::string::npos);
  EXPECT_EQ(server.requests().size(), 1u);
}

TEST(ClientTest, Timeout) {
  TestServer server([](const Request&, int) {
    Reply r = Reply::Json("[]");
    r.delay_ms = 3000;
    return r;
  });
  SessionSpec spec = Spec(server, "/x");
  spec.limits.request_timeout_ms = 200;
  spec.limits.max_tries = 1;
  const auto start = std::chrono::steady_clock::now();
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(2));
}

TEST(ClientTest, PageSizeLimitAndGzipBomb) {
  const std::string big(5u << 20, ' ');
  TestServer server([&big](const Request& req, int) {
    Reply r;
    if (req.path == "/bomb") {
      // 5 MiB of spaces, gzipped to a few KiB.
      r.headers.push_back({"Content-Encoding", "gzip"});
      r.body = Gzip("[" + big + "]");
    } else if (req.path == "/gzip") {
      r.headers.push_back({"Content-Encoding", "gzip"});
      r.body = Gzip(Items(0, 100));
    } else {
      r.body = "[" + big + "]";
    }
    return r;
  });
  SessionSpec spec = Spec(server, "/plain");
  spec.limits.max_page_bytes = 1u << 20;
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kLimitExceeded);
  EXPECT_LE(r.bytes(), 1u << 20);

  spec.source.url = server.Url("/bomb");
  r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kLimitExceeded);
  EXPECT_LE(r.bytes(), 1u << 20);

  spec.source.url = server.Url("/gzip");
  r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 100u);
  EXPECT_NE(server.requests().back().headers["accept-encoding"], "");
}

TEST(ClientTest, ErrorsNeverHoldSecrets) {
  TestServer server([](const Request&, int) { return Reply{.status = 500}; });
  SessionSpec spec = Spec(server, "/x/path?token=SECRETQ1");
  spec.source.query = {{"api_key", "SECRETQ2"}};
  spec.source.headers = {{"Authorization", "Bearer SECRETH1"},
                         {"X-Api-Key", "SECRETH2"}};
  spec.limits.max_tries = 2;
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(r.error().find("SECRET"), std::string::npos) << r.error();
  EXPECT_NE(r.error().find("/x/path"), std::string::npos) << r.error();
  // The headers and parameters were sent.
  const Request got = server.requests().front();
  EXPECT_EQ(got.headers.at("authorization"), "Bearer SECRETH1");
  EXPECT_EQ(got.Param("api_key"), "SECRETQ2");

  // A network error too: nothing listens on the port any more.
  int port;
  {
    TestServer gone([](const Request&, int) { return Reply{}; });
    port = gone.port();
  }
  spec.source.url = "http://127.0.0.1:" + std::to_string(port) +
                    "/x?token=SECRETQ3";
  spec.source.allowed_hosts = {"127.0.0.1"};
  spec.source.http_hosts = {"127.0.0.1"};
  r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(r.error().find("SECRET"), std::string::npos) << r.error();
  EXPECT_EQ(r.http_status(), 0);
}

TEST(ClientTest, LinkLocalAddressesAreNeverRequested) {
  for (const char* host :
       {"169.254.169.254", "[::ffff:169.254.169.254]", "[::169.254.169.254]",
        "100.100.100.200", "[fd00:ec2::254]", "0.0.0.0", "[fe80::1]",
        "[ff02::1]", "224.0.0.1"}) {
    SessionSpec spec;
    spec.source.url = std::string("http://") + host + "/latest/meta-data";
    spec.source.allowed_hosts = {host};
    spec.source.http_hosts = {host};
    spec.limits.connect_timeout_ms = 500;
    spec.limits.max_tries = 1;
    Results r = Make(spec)->Read();
    EXPECT_EQ(r.status().code(), StatusCode::kInvalidArgument) << host;
    EXPECT_NE(r.error().find("never requested"), std::string::npos)
        << host << ": " << r.error();
  }
}

TEST(ClientTest, HttpsWithTheTestCertificate) {
  HttpsServer server;
  ASSERT_NE(server.port(), 0);
  SessionSpec spec;
  spec.source.url = server.Url("/records");
  spec.source.allowed_hosts = {"localhost"};
  spec.source.ca_file = HttpsServer::CaFile();
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  ASSERT_EQ(r.record_count(), 1u);
  EXPECT_EQ(Records(r)[0].Attr("name"), "tls");

  // Without the test CA the certificate is not trusted.
  spec.source.ca_file.clear();
  spec.limits.max_tries = 1;
  r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);

  // Plain http to a host not listed for it is refused before sending.
  spec.source.url = "http://localhost:" + std::to_string(server.port()) +
                    "/records";
  EXPECT_EQ(Session::Create(Ctx(), spec).status().code(),
            StatusCode::kInvalidArgument);
}

}  // namespace
}  // namespace fbma::test
