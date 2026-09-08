/* Request paths and field values, straight off the network. */
#include "../../firmware/master/src/api_route.h"
#include <stdint.h>
#include <string.h>

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  char uri[512];
  size_t n = size < sizeof(uri) - 1 ? size : sizeof(uri) - 1;
  memcpy(uri, data, n); uri[n] = '\0';

  ApiPath p;
  apiParsePath(uri, &p);

  const char* methods[] = { "GET", "PUT", "POST", "DELETE", "PATCH" };
  for (unsigned i = 0; i < sizeof(methods)/sizeof(methods[0]); i++) {
    ApiRoute r = apiRoute(methods[i], &p);
    if (r < API_UNKNOWN || r > API_SMS_DELETE_AMBIGUOUS) __builtin_trap();
    /* Nothing arbitrary may reach a destructive route. */
    if (p.addr < 0 && (r == API_CARDS_SCAN || r == API_RESET ||
                       r == API_SMS_DELETE_ALL)) __builtin_trap();
  }

  apiValidSmsNumber(uri, SMS_NUMBER_MAX);
  apiValidSmsText(uri, SMS_TEXT_MAX);
  return 0;
}
