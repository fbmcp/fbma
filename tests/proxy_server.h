// Author: Ioannis Brant-Ioannidis

// A small CONNECT proxy for the tests, on 127.0.0.1 with a free port. It
// records each CONNECT request and its headers, then relays bytes both
// ways. With refuse set it answers 403 instead.

#ifndef FBMA_TESTS_PROXY_SERVER_H_
#define FBMA_TESTS_PROXY_SERVER_H_

#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fbma::test {

class ProxyServer {
 public:
  explicit ProxyServer(bool refuse = false) : refuse_(refuse) {
    listen_ = ::socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    ::setsockopt(listen_, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    ::bind(listen_, reinterpret_cast<sockaddr*>(&a), sizeof(a));
    ::listen(listen_, 16);
    socklen_t len = sizeof(a);
    ::getsockname(listen_, reinterpret_cast<sockaddr*>(&a), &len);
    port_ = ntohs(a.sin_port);
    accept_ = std::thread([this] { AcceptLoop(); });
  }

  ~ProxyServer() {
    stopping_ = true;
    ::shutdown(listen_, SHUT_RDWR);
    ::close(listen_);
    accept_.join();
    std::vector<std::thread> threads;
    {
      std::lock_guard<std::mutex> lock(mu_);
      threads = std::move(threads_);
    }
    for (std::thread& t : threads) t.join();
  }

  std::string Url() const {
    return "http://127.0.0.1:" + std::to_string(port_);
  }
  // Each CONNECT request: its request line and headers, as received.
  std::vector<std::string> requests() const {
    std::lock_guard<std::mutex> lock(mu_);
    return requests_;
  }

 private:
  void AcceptLoop() {
    while (!stopping_) {
      const int fd = ::accept(listen_, nullptr, nullptr);
      if (fd < 0) return;
      std::lock_guard<std::mutex> lock(mu_);
      threads_.emplace_back([this, fd] { Serve(fd); });
    }
  }

  static void SendAll(int fd, const std::string& s) {
    size_t sent = 0;
    while (sent < s.size()) {
      const ssize_t n = ::send(fd, s.data() + sent, s.size() - sent, 0);
      if (n <= 0) return;
      sent += static_cast<size_t>(n);
    }
  }

  void Serve(int fd) {
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif
    std::string head;
    char c;
    while (head.find("\r\n\r\n") == std::string::npos) {
      if (::recv(fd, &c, 1, 0) != 1) {
        ::close(fd);
        return;
      }
      head.push_back(c);
    }
    {
      std::lock_guard<std::mutex> lock(mu_);
      requests_.push_back(head);
    }
    // "CONNECT 127.0.0.1:1234 HTTP/1.1": only loopback targets.
    const size_t sp = head.find(' ');
    const std::string target =
        head.substr(sp + 1, head.find(' ', sp + 1) - sp - 1);
    const size_t colon = target.rfind(':');
    const bool loopback = target.substr(0, colon) == "127.0.0.1" ||
                          target.substr(0, colon) == "localhost";
    if (refuse_ || head.rfind("CONNECT ", 0) != 0 || !loopback) {
      SendAll(fd, "HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\n\r\n");
      ::close(fd);
      return;
    }
    const int up = ::socket(AF_INET, SOCK_STREAM, 0);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port =
        htons(static_cast<uint16_t>(std::stoi(target.substr(colon + 1))));
    if (::connect(up, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0) {
      SendAll(fd, "HTTP/1.1 502 Bad Gateway\r\nContent-Length: 0\r\n\r\n");
      ::close(up);
      ::close(fd);
      return;
    }
    SendAll(fd, "HTTP/1.1 200 Connection established\r\n\r\n");
    pollfd p[2] = {{fd, POLLIN, 0}, {up, POLLIN, 0}};
    char buf[16384];
    while (!stopping_) {
      if (::poll(p, 2, 100) < 0) break;
      bool done = false;
      for (int i = 0; i < 2 && !done; ++i) {
        if ((p[i].revents & (POLLIN | POLLHUP | POLLERR)) == 0) continue;
        const ssize_t n = ::recv(p[i].fd, buf, sizeof(buf), 0);
        if (n <= 0) {
          done = true;
        } else {
          SendAll(p[1 - i].fd, std::string(buf, static_cast<size_t>(n)));
        }
      }
      if (done) break;
    }
    ::close(up);
    ::close(fd);
  }

  bool refuse_;
  int listen_ = -1;
  int port_ = 0;
  std::atomic<bool> stopping_{false};
  std::thread accept_;
  mutable std::mutex mu_;
  std::vector<std::thread> threads_;
  std::vector<std::string> requests_;
};

}  // namespace fbma::test

#endif  // FBMA_TESTS_PROXY_SERVER_H_
