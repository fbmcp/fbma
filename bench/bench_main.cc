// Author: Ioannis Brant-Ioannidis

// Reads pages of JSON records from a local HTTP server with fbma, and with
// a plain loop of libcurl and simdjson that only walks the fields, and
// prints records per second for each.
//
//   fbma_bench [records] [records per page]
//
// Defaults: 1,000,000 records, 1,000 per page. The server runs in this
// process on 127.0.0.1, so the numbers measure fbma, not a network. The
// license comes from FBMA_LICENSE or FBMA_LICENSE_FILE.

#include <curl/curl.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <string>
#include <vector>

#include "fbma/fbma.h"
#include "simdjson.h"
#include "tests/test_server.h"

namespace {

std::vector<std::string> MakePages(int64_t records, int64_t per_page) {
  const char* levels[] = {"INFO", "INFO", "INFO", "WARN", "ERROR"};
  const char* msgs[] = {"request served", "cache miss for key user:1234",
                        "slow query on orders", "connection reset by peer",
                        "user \\\"admin\\\" signed in"};
  std::vector<std::string> pages;
  std::string page = "[";
  char ts[40];
  char num[32];
  // The same rows as fbmq's benchmark: row g (1-based) is at 2026-11-01 plus
  // g/10 seconds and (g%10)*100 ms.
  for (int64_t i = 0; i < records; ++i) {
    const int64_t g = i + 1;
    const int64_t sec = g / 10;
    std::snprintf(ts, sizeof(ts), "2026-11-%02dT%02d:%02d:%02d.%03dZ",
                  static_cast<int>(1 + (sec / 86400) % 28),
                  static_cast<int>((sec / 3600) % 24),
                  static_cast<int>((sec / 60) % 60), static_cast<int>(sec % 60),
                  static_cast<int>((g % 10) * 100));
    std::snprintf(num, sizeof(num), "%.17g", static_cast<double>(g % 1000) / 7.0);
    if (page.size() > 1) page += ",";
    page += "{\"id\":" + std::to_string(g) + ",\"ts\":\"" + ts +
            "\",\"level\":\"" + levels[g % 5] + "\",\"host\":\"web-" +
            std::to_string(g % 37) + "\",\"msg\":\"" + msgs[(g * 7) % 5] +
            "\",\"latency_ms\":" + num + ",\"status\":" +
            std::to_string(g % 50 == 0 ? 500 : 200) + "}";
    if ((i + 1) % per_page == 0) {
      pages.push_back(page + "]");
      page = "[";
    }
  }
  if (page.size() > 1) pages.push_back(page + "]");
  pages.push_back("[]");  // The empty page that ends the paging.
  return pages;
}

size_t OnBody(char* data, size_t size, size_t n, void* user) {
  static_cast<std::string*>(user)->append(data, size * n);
  return size * n;
}

// The floor: fetch each page and touch every field of every record.
uint64_t Baseline(const std::string& base, size_t pages) {
  CURL* c = curl_easy_init();
  std::string body;
  curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, OnBody);
  curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
  simdjson::ondemand::parser parser;
  uint64_t records = 0, bytes = 0;
  for (size_t p = 1; p <= pages; ++p) {
    body.clear();
    const std::string url = base + "?page=" + std::to_string(p);
    curl_easy_setopt(c, CURLOPT_URL, url.c_str());
    curl_easy_perform(c);
    const size_t size = body.size();
    body.append(simdjson::SIMDJSON_PADDING, ' ');
    simdjson::ondemand::document doc;
    if (parser.iterate(simdjson::padded_string_view(body.data(), size,
                                                    body.size()))
            .get(doc)) {
      break;
    }
    simdjson::ondemand::array arr;
    if (doc.get_array().get(arr)) break;
    for (auto el : arr) {
      simdjson::ondemand::object obj;
      if (el.get_object().get(obj)) break;
      for (auto f : obj) {
        simdjson::ondemand::field field;
        if (std::move(f).get(field)) break;
        std::string_view raw;
        if (field.value().raw_json().get(raw)) break;
        bytes += raw.size();
      }
      ++records;
    }
  }
  curl_easy_cleanup(c);
  if (bytes == 0) std::printf("(nothing read)\n");
  return records;
}

double Seconds(const std::function<uint64_t()>& run, uint64_t* out) {
  double best = 1e9;
  for (int i = 0; i < 3; ++i) {
    const auto start = std::chrono::steady_clock::now();
    *out = run();
    best = std::min(best, std::chrono::duration<double>(
                              std::chrono::steady_clock::now() - start)
                              .count());
  }
  return best;
}

// Records per second counts the records read; kept says how many passed.
void Print(const char* name, double s, uint64_t read, uint64_t kept) {
  std::printf("%-36s %7.3f s  %6.2f M records/s  (%llu kept)\n", name, s,
              static_cast<double>(read) / s / 1e6,
              static_cast<unsigned long long>(kept));
}

}  // namespace

// fbma's largest page (the most limits.max_page_bytes may be).
constexpr uint64_t kMaxPage = uint64_t{256} << 20;

int main(int argc, char** argv) {
  const int64_t records = argc > 1 ? std::atoll(argv[1]) : 1000000;
  const int64_t per_page = argc > 2 ? std::atoll(argv[2]) : 1000;
  const std::vector<std::string> pages = MakePages(records, per_page);
  const std::vector<std::string> one = MakePages(records, records);
  uint64_t total_bytes = 0;
  for (const std::string& p : pages) total_bytes += p.size();
  std::printf("%lld records, %zu pages, %.1f MB of JSON\n",
              static_cast<long long>(records), pages.size() - 1,
              static_cast<double>(total_bytes) / 1e6);

  fbma::test::TestServer server(
      [&](const fbma::test::Request& req, int) {
        if (req.path == "/one") return fbma::test::Reply::Json(one[0]);
        const size_t p = std::strtoull(req.Param("page").c_str(), nullptr, 10);
        return fbma::test::Reply::Json(
            p >= 1 && p <= pages.size() ? pages[p - 1] : std::string("[]"));
      });

  // The floors need no license, so they run first.
  uint64_t n = 0;
  double s = Seconds([&] { return Baseline(server.Url("/p"), pages.size()); },
                     &n);
  Print("baseline: curl + simdjson, paged", s, n, n);
  s = Seconds([&] { return Baseline(server.Url("/one"), 1); }, &n);
  Print("baseline: curl + simdjson, one page", s, n, n);
  std::fflush(stdout);

  fbma::Context ctx;
  if (!ctx.license_status().ok()) {
    std::fprintf(stderr, "no usable fbma license\n");
    return 1;
  }
  auto spec_for = [&](const std::string& path, bool paged) {
    fbma::SessionSpec spec;
    spec.source.url = server.Url(path);
    spec.source.allowed_hosts = {server.host()};
    spec.source.http_hosts = {server.host()};
    spec.source.time_field = "/ts";
    if (paged) {
      spec.source.paging = {.kind = fbma::Paging::kPageNumber,
                            .param = "page"};
    }
    spec.limits.max_page_bytes = kMaxPage;
    return spec;
  };
  auto run = [&](fbma::SessionSpec spec) {
    auto s = fbma::Session::Create(ctx, std::move(spec));
    if (!s.ok()) {
      std::fprintf(stderr, "session refused: %s\n",
                   std::string(fbma::StatusCodeName(s.status().code())).c_str());
      std::exit(1);
    }
    uint64_t kept = 0;
    fbma::Results r = (*s)->Read({}, [&](const fbma::RecordBatch& b) {
      kept += b.size();
      return fbma::Action::kContinue;
    });
    if (!r.ok()) {
      std::fprintf(stderr, "read failed: %s\n", r.error().c_str());
      std::exit(1);  // A failed read has no speed.
    }
    return kept;
  };

  s = Seconds([&] { return run(spec_for("/p", true)); }, &n);
  Print("fbma: every record, paged", s, n, n);
  {
    fbma::SessionSpec spec = spec_for("/p", true);
    spec.raw = fbma::RawText::kNone;
    s = Seconds([&] { return run(spec); }, &n);
    Print("fbma: no raw text, paged", s, n, n);
  }
  {
    fbma::SessionSpec spec = spec_for("/p", true);
    spec.filter = fbma::Filter::AttrEquals("level", "ERROR") ||
                  fbma::Filter::AttrEquals("status", "500");
    s = Seconds([&] { return run(spec); }, &n);
    Print("fbma: filter, paged", s, static_cast<uint64_t>(records), n);
  }
  if (one[0].size() > kMaxPage) {
    std::printf("fbma: every record, one page          skipped: the page is %.0f MB,"
                " above fbma's 256 MB page limit\n",
                static_cast<double>(one[0].size()) / 1e6);
    return 0;
  }
  s = Seconds([&] { return run(spec_for("/one", false)); }, &n);
  Print("fbma: every record, one page", s, n, n);
  return 0;
}
