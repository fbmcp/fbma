# Author: Ioannis Brant-Ioannidis

include(FetchContent)
FetchContent_Declare(googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.17.0
  GIT_SHALLOW TRUE
  EXCLUDE_FROM_ALL)
set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
set(BUILD_GMOCK OFF CACHE BOOL "" FORCE)
FetchContent_MakeAvailable(googletest)

find_package(ZLIB REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

# A certificate for "localhost" and 127.0.0.1, for the TLS tests.
set(tls_dir "${CMAKE_CURRENT_BINARY_DIR}/tls")
if(NOT EXISTS "${tls_dir}/cert.pem")
  file(MAKE_DIRECTORY "${tls_dir}")
  find_program(FBMA_OPENSSL openssl REQUIRED)
  execute_process(
    COMMAND ${FBMA_OPENSSL} req -x509 -newkey rsa:2048 -nodes
            -keyout "${tls_dir}/key.pem" -out "${tls_dir}/cert.pem"
            -days 3650 -subj /CN=localhost
            -addext "subjectAltName=DNS:localhost,IP:127.0.0.1"
    RESULT_VARIABLE tls_result
    OUTPUT_QUIET ERROR_QUIET)
  if(NOT tls_result EQUAL 0)
    message(FATAL_ERROR "fbma: openssl could not make the test certificate")
  endif()
endif()

add_executable(fbma_tests
  capi_smoke.c
  capi_test.cc
  client_test.cc
  cursor_test.cc
  license_test.cc
  proxy_test.cc
  read_test.cc
  safety_test.cc
  time_test.cc)
target_link_libraries(fbma_tests PRIVATE fbma ZLIB::ZLIB GTest::gtest_main)
target_compile_definitions(fbma_tests PRIVATE
  FBMA_TESTDATA_DIR="${PROJECT_SOURCE_DIR}/testdata"
  FBMA_TEST_PYTHON="${Python3_EXECUTABLE}"
  FBMA_TEST_HTTPS_SCRIPT="${CMAKE_CURRENT_SOURCE_DIR}/https_server.py"
  FBMA_TEST_TLS_CERT="${tls_dir}/cert.pem"
  FBMA_TEST_TLS_KEY="${tls_dir}/key.pem")
if(FBMA_PCRE2_FOUND)
  target_compile_definitions(fbma_tests PRIVATE FBMA_WITH_PCRE2)
endif()

# A real license for the tests that need a usable one: FBMA_LICENSE at
# configure time (CI: a GitHub secret).
set(FBMA_TEST_LICENSE "$ENV{FBMA_LICENSE}")
if(NOT FBMA_TEST_LICENSE)
  message(WARNING "No real fbma license: set FBMA_LICENSE before configuring. Tests that need a usable license will fail.")
endif()

include(GoogleTest)
gtest_discover_tests(fbma_tests
  DISCOVERY_MODE PRE_TEST
  PROPERTIES ENVIRONMENT "FBMA_LICENSE=${FBMA_TEST_LICENSE}")
