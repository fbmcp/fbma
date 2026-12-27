# Author: Ioannis Brant-Ioannidis

find_package(ZLIB REQUIRED)

add_executable(fbma_bench bench_main.cc)
target_link_libraries(fbma_bench PRIVATE fbma fbma_simdjson CURL::libcurl
                      ZLIB::ZLIB)
fbma_set_ipo(fbma_bench)
target_compile_options(fbma_bench PRIVATE
  $<$<CONFIG:Release,RelWithDebInfo>:-O3>)
