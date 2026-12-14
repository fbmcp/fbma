/* Author: Ioannis Brant-Ioannidis */

/* Compiled as C: the C API header must be plain C11. */

#include "fbma/fbma_c.h"

int fbma_capi_smoke(void) {
  fbma_source src;
  fbma_limits limits;
  fbma_read_request req;
  fbma_name_value header = {"Authorization", "Bearer x"};
  fbma_filter* f = fbma_filter_text(0, "x", 1, 0);
  fbma_source_init(&src);
  fbma_limits_init(&limits);
  fbma_read_request_init(&req);
  src.headers = &header;
  src.header_count = 1;
  src.paging = FBMA_PAGING_LINK_HEADER;
  src.format = FBMA_FORMAT_NDJSON;
  if (f == NULL) return 1;
  fbma_filter_destroy(f);
  return fbma_version()[0] == '4' ? 0 : 2;
}
