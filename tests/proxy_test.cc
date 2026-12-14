// Author: Ioannis Brant-Ioannidis

// Reading through an explicit CONNECT proxy, and never through one from
// the environment.

#include <cstdlib>
#include <string>

#include "fbma/fbma.h"
#include "gtest/gtest.h"
#include "tests/https_server.h"
#include "tests/proxy_server.h"
#include "tests/test_server.h"
#include "tests/test_util.h"

namespace fbma::test {
namespace {

TEST(ProxyTest, TunnelsAndKeepsHeadersApart) {
  TestServer server([](const Request& req, int) {
    if (req.Param("page") == "2") return Reply::Json("[]");
    return Reply::Json(R"([{"a":1},{"a":2}])");
  });
  ProxyServer proxy;
  SessionSpec spec = Spec(server, "/x");
  spec.source.proxy = proxy.Url();
  spec.source.proxy_authorization = "Basic UFJPWFlTRUNSRVQ=";
  spec.source.headers = {{"Authorization", "Bearer APISECRET"}};
  spec.source.paging = {.kind = Paging::kPageNumber, .param = "page"};
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 2u);
  EXPECT_EQ(r.pages(), 2u);

  const std::vector<std::string> tunnels = proxy.requests();
  ASSERT_EQ(tunnels.size(), 1u);  // One tunnel, kept for both pages.
  EXPECT_EQ(tunnels[0].rfind("CONNECT " + server.host() + " ", 0), 0u)
      << tunnels[0];
  EXPECT_NE(tunnels[0].find("Proxy-Authorization: Basic UFJPWFlTRUNSRVQ="),
            std::string::npos);
  EXPECT_EQ(tunnels[0].find("APISECRET"), std::string::npos);
  for (const Request& req : server.requests()) {
    EXPECT_EQ(req.headers.count("proxy-authorization"), 0u);
    EXPECT_EQ(req.headers.at("authorization"), "Bearer APISECRET");
  }
}

TEST(ProxyTest, HttpsEndToEndThroughTheTunnel) {
  HttpsServer server;
  ASSERT_NE(server.port(), 0);
  ProxyServer proxy;
  SessionSpec spec;
  spec.source.url = server.Url("/records");
  spec.source.allowed_hosts = {"localhost"};
  spec.source.ca_file = HttpsServer::CaFile();
  spec.source.proxy = proxy.Url();
  Results r = Make(spec)->Read();
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_EQ(r.record_count(), 1u);
  ASSERT_EQ(proxy.requests().size(), 1u);
  EXPECT_EQ(proxy.requests()[0].rfind(
                "CONNECT localhost:" + std::to_string(server.port()), 0),
            0u);
}

TEST(ProxyTest, RefusedTunnelFailsWithoutSecrets) {
  TestServer server([](const Request&, int) { return Reply::Json("[]"); });
  ProxyServer proxy(/*refuse=*/true);
  SessionSpec spec = Spec(server, "/x?token=QSECRET");
  spec.source.proxy = proxy.Url();
  spec.source.proxy_authorization = "Basic PSECRET";
  spec.source.headers = {{"Authorization", "Bearer HSECRET"}};
  spec.limits.max_tries = 1;
  Results r = Make(spec)->Read();
  EXPECT_EQ(r.status().code(), StatusCode::kSourceError);
  EXPECT_EQ(r.error().find("SECRET"), std::string::npos) << r.error();
  EXPECT_TRUE(server.requests().empty());
}

TEST(ProxyTest, EnvironmentProxiesAreIgnored) {
  TestServer server([](const Request&, int) { return Reply::Json("[{}]"); });
  ProxyServer trap;
  for (const char* name : {"http_proxy", "HTTP_PROXY", "https_proxy",
                           "HTTPS_PROXY", "ALL_PROXY", "all_proxy"}) {
    ::setenv(name, trap.Url().c_str(), 1);
  }
  ::setenv("NO_PROXY", "", 1);
  Results r = Make(Spec(server, "/x"))->Read();
  for (const char* name : {"http_proxy", "HTTP_PROXY", "https_proxy",
                           "HTTPS_PROXY", "ALL_PROXY", "all_proxy",
                           "NO_PROXY"}) {
    ::unsetenv(name);
  }
  ASSERT_TRUE(r.ok()) << r.error();
  EXPECT_TRUE(trap.requests().empty());
  EXPECT_EQ(server.requests().size(), 1u);
}

TEST(ProxyTest, BadProxySettingsAreRefused) {
  SessionSpec base;
  base.source.url = "https://api.example/x";
  base.source.allowed_hosts = {"api.example"};
  for (const char* proxy :
       {"ftp://proxy:21", "http://user:pw@proxy:3128", "http://proxy:3128/path",
        "http://proxy:3128/?x=1", "proxy:3128x", "socks5://proxy:1080"}) {
    SessionSpec spec = base;
    spec.source.proxy = proxy;
    EXPECT_EQ(Session::Create(Ctx(), spec).status().code(),
              StatusCode::kInvalidArgument)
        << proxy;
  }
  SessionSpec spec = base;
  spec.source.proxy_authorization = "Basic x";  // Without a proxy.
  EXPECT_EQ(Session::Create(Ctx(), spec).status().code(),
            StatusCode::kInvalidArgument);
  spec.source.proxy = "http://proxy:3128";
  spec.source.proxy_authorization = "Basic x\r\nX-Evil: 1";
  EXPECT_EQ(Session::Create(Ctx(), spec).status().code(),
            StatusCode::kInvalidArgument);
  spec.source.proxy_authorization = "Basic x";
  EXPECT_EQ(Session::Create(Ctx(), spec).status().code(), StatusCode::kOk);
}

}  // namespace
}  // namespace fbma::test
