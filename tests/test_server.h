// Author: Ioannis Brant-Ioannidis

// A small HTTP/1.1 server inside the test process, on 127.0.0.1 with a
// free port. Each test gives it a handler that decides every reply, and
// reads back the requests it got. Plain HTTP only: the tests list
// 127.0.0.1 in http_hosts. HttpsServer (https_server.h) covers TLS.

#ifndef FBMA_TESTS_TEST_SERVER_H_
#define FBMA_TESTS_TEST_SERVER_H_

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <zlib.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fbma::test {

struct Request {
  std::string target;  // Path and query, as sent.
  std::string path;
  std::string query;
  std::map<std::string, std::string> headers;  // Names in lower case.

  // The value of query parameter `name`, still URL-encoded, or "".
  std::string Param(const std::string& name) const {
    const std::string q = "&" + query;
    const size_t at = q.find("&" + name + "=");
    if (at == std::string::npos) return {};
    const size_t start = at + name.size() + 2;
    const size_t end = q.find('&', start);
    return q.substr(start, end == std::string::npos ? std::string::npos
                                                    : end - start);
  }
};

struct Reply {
  int status = 200;
  std::vector<std::pair<std::string, std::string>> headers;
  std::string body;
  int delay_ms = 0;  // Wait this long before replying.

  static Reply Json(std::string body) {
    Reply r;
    r.headers.push_back({"Content-Type", "application/json"});
    r.body = std::move(body);
    return r;
  }
};

// gzip of `data`, for compressed replies.
inline std::string Gzip(const std::string& data) {
  z_stream z{};
  deflateInit2(&z, Z_BEST_COMPRESSION, Z_DEFLATED, 31, 9, Z_DEFAULT_STRATEGY);
  std::string out(deflateBound(&z, data.size()) + 64, '\0');
  z.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data.data()));
  z.avail_in = static_cast<uInt>(data.size());
  z.next_out = reinterpret_cast<Bytef*>(out.data());
  z.avail_out = static_cast<uInt>(out.size());
  deflate(&z, Z_FINISH);
  out.resize(z.total_out);
  deflateEnd(&z);
  return out;
}

class TestServer {
 public:
  // n counts the requests to the same path, from 0.
  using Handler = std::function<Reply(const Request& req, int n)>;

  explicit TestServer(Handler handler) : handler_(std::move(handler)) {
    listen_ = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    ::setsockopt(listen_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    ::bind(listen_, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    ::listen(listen_, 64);
    socklen_t len = sizeof(a);
    ::getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &len);
    port_ = ntohs(a.sin_port);
    accept_thread_ = std::thread([this] { AcceptLoop(); });
  }

  ~TestServer() {
    stopping_ = true;
    ::shutdown(listen_, SHUT_RDWR);
    ::close(listen_);
    accept_thread_.join();
    std::vector<std::thread> threads;
    {
      std::lock_guard<std::mutex> lock(mu_);
      for (int fd : clients_) ::shutdown(fd, SHUT_RDWR);
      threads = std::move(threads_);
    }
    for (std::thread& t : threads) t.join();
  }

  int port() const { return port_; }
  std::string host() const { return "127.0.0.1:" + std::to_string(port_); }
  std::string Url(const std::string& path) const {
    return "http://" + host() + path;
  }

  std::vector<Request> requests() const {
    std::lock_guard<std::mutex> lock(mu_);
    return requests_;
  }
  size_t connections() const {
    std::lock_guard<std::mutex> lock(mu_);
    return connections_;
  }

 private:
  void AcceptLoop() {
    while (!stopping_) {
      const int fd = ::accept(listen_, nullptr, nullptr);
      if (fd < 0) return;
#ifdef SO_NOSIGPIPE
      int one = 1;
      ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
      std::lock_guard<std::mutex> lock(mu_);
      ++connections_;
      clients_.push_back(fd);
      threads_.emplace_back([this, fd] { Serve(fd); });
    }
  }

  void Serve(int fd) {
    std::string buf;
    char chunk[8192];
    while (!stopping_) {
      size_t end;
      while ((end = buf.find("\r\n\r\n")) == std::string::npos) {
        const ssize_t n = ::recv(fd, chunk, sizeof(chunk), 0);
        if (n <= 0) return Close(fd);
        buf.append(chunk, static_cast<size_t>(n));
      }
      Request req;
      const std::string head = buf.substr(0, end);
      buf.erase(0, end + 4);
      const size_t line_end = head.find("\r\n");
      const std::string line = head.substr(0, line_end);
      const size_t sp1 = line.find(' ');
      const size_t sp2 = line.find(' ', sp1 + 1);
      req.target = line.substr(sp1 + 1, sp2 - sp1 - 1);
      const size_t q = req.target.find('?');
      req.path = req.target.substr(0, q);
      if (q != std::string::npos) req.query = req.target.substr(q + 1);
      size_t pos = line_end == std::string::npos ? head.size() : line_end + 2;
      while (pos < head.size()) {
        size_t e = head.find("\r\n", pos);
        if (e == std::string::npos) e = head.size();
        const std::string h = head.substr(pos, e - pos);
        const size_t colon = h.find(':');
        if (colon != std::string::npos) {
          std::string name = h.substr(0, colon);
          for (char& c : name) c = static_cast<char>(std::tolower(c));
          size_t v = colon + 1;
          while (v < h.size() && h[v] == ' ') ++v;
          req.headers[name] = h.substr(v);
        }
        pos = e + 2;
      }
      int n;
      {
        std::lock_guard<std::mutex> lock(mu_);
        requests_.push_back(req);
        n = per_path_[req.path]++;
      }
      const Reply reply = handler_(req, n);
      for (int waited = 0; waited < reply.delay_ms && !stopping_;
           waited += 10) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
      std::string out = "HTTP/1.1 " + std::to_string(reply.status) +
                        " Reply\r\nContent-Length: " +
                        std::to_string(reply.body.size()) + "\r\n";
      for (const auto& [k, v] : reply.headers) out += k + ": " + v + "\r\n";
      out += "\r\n";
      out += reply.body;
      size_t sent = 0;
      while (sent < out.size()) {
#ifdef MSG_NOSIGNAL
        const int flags = MSG_NOSIGNAL;
#else
        const int flags = 0;
#endif
        const ssize_t n2 =
            ::send(fd, out.data() + sent, out.size() - sent, flags);
        if (n2 <= 0) return Close(fd);
        sent += static_cast<size_t>(n2);
      }
    }
    Close(fd);
  }

  void Close(int fd) {
    std::lock_guard<std::mutex> lock(mu_);
    for (size_t i = 0; i < clients_.size(); ++i) {
      if (clients_[i] == fd) {
        clients_.erase(clients_.begin() + static_cast<ptrdiff_t>(i));
        break;
      }
    }
    ::close(fd);
  }

  Handler handler_;
  int listen_ = -1;
  int port_ = 0;
  std::atomic<bool> stopping_{false};
  std::thread accept_thread_;
  mutable std::mutex mu_;
  std::vector<std::thread> threads_;
  std::vector<int> clients_;
  std::vector<Request> requests_;
  std::map<std::string, int> per_path_;
  size_t connections_ = 0;
};

}  // namespace fbma::test

#endif  // FBMA_TESTS_TEST_SERVER_H_
