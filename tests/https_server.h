// Author: Ioannis Brant-Ioannidis

// Starts tests/https_server.py for one test: HTTPS on 127.0.0.1 with a
// certificate for "localhost" made at configure time. It stops when this
// object goes away.

#ifndef FBMA_TESTS_HTTPS_SERVER_H_
#define FBMA_TESTS_HTTPS_SERVER_H_

#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <string>

extern char** environ;

namespace fbma::test {

class HttpsServer {
 public:
  HttpsServer() {
    int in[2], out[2];
    if (::pipe(in) != 0 || ::pipe(out) != 0) return;
    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, in[0], 0);
    posix_spawn_file_actions_adddup2(&fa, out[1], 1);
    posix_spawn_file_actions_addclose(&fa, in[1]);
    posix_spawn_file_actions_addclose(&fa, out[0]);
    std::string py = FBMA_TEST_PYTHON, script = FBMA_TEST_HTTPS_SCRIPT,
                cert = FBMA_TEST_TLS_CERT, key = FBMA_TEST_TLS_KEY;
    char* argv[] = {py.data(), script.data(), cert.data(), key.data(),
                    nullptr};
    if (posix_spawn(&pid_, py.c_str(), &fa, nullptr, argv, environ) != 0) {
      pid_ = -1;
    }
    posix_spawn_file_actions_destroy(&fa);
    ::close(in[0]);
    ::close(out[1]);
    stdin_ = in[1];
    std::string line;
    char c;
    while (::read(out[0], &c, 1) == 1 && c != '\n') line.push_back(c);
    ::close(out[0]);
    port_ = line.empty() ? 0 : std::stoi(line);
  }

  ~HttpsServer() {
    if (stdin_ >= 0) ::close(stdin_);
    if (pid_ > 0) {
      int status = 0;
      ::waitpid(pid_, &status, 0);
    }
  }

  int port() const { return port_; }
  std::string Url(const std::string& path) const {
    return "https://localhost:" + std::to_string(port_) + path;
  }
  static std::string CaFile() { return FBMA_TEST_TLS_CERT; }

 private:
  pid_t pid_ = -1;
  int stdin_ = -1;
  int port_ = 0;
};

}  // namespace fbma::test

#endif  // FBMA_TESTS_HTTPS_SERVER_H_
