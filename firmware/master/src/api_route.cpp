#include "api_route.h"
#include <string.h>

static const char* PREFIX = "/api/v1/slaves/";

/* Copies one path segment. False when it does not fit -- a segment longer than
   any route name cannot match one, and truncating it could make it match. */
static bool copySeg(char* dst, const char* src, int len) {
  if (len < 0 || len >= API_SEG_MAX) { dst[0] = '\0'; return false; }
  memcpy(dst, src, (size_t)len);
  dst[len] = '\0';
  return true;
}

bool apiParsePath(const char* uri, ApiPath* out) {
  if (!out) return false;
  out->addr = -1;
  out->sub[0] = '\0';
  out->sub2[0] = '\0';
  out->hasQuery = false;
  out->tooDeep = false;
  if (!uri) return false;

  const char* q = strchr(uri, '?');
  size_t pathLen = q ? (size_t)(q - uri) : strlen(uri);
  if (q && q[1] != '\0') out->hasQuery = true;

  size_t prefixLen = strlen(PREFIX);
  if (pathLen < prefixLen || strncmp(uri, PREFIX, prefixLen) != 0) return false;

  /* One pass, no special case for a trailing slash: with p <= end the empty
     segment after it is scanned like any other. The version that special-cased
     it repointed seg[2] at the end of the string while segLen[2] kept the
     previous segment's length, and copySeg then read that many bytes from
     there -- past the caller's buffer, from a path off the network. */
  const char* seg[3] = { 0, 0, 0 };
  int segLen[3] = { 0, 0, 0 };
  int segs = 0;

  const char* p   = uri + prefixLen;
  const char* end = uri + pathLen;

  while (p <= end) {
    const char* slash = static_cast<const char*>(memchr(p, '/', (size_t)(end - p)));
    const char* stop = slash ? slash : end;
    if (segs < 3) { seg[segs] = p; segLen[segs] = (int)(stop - p); }
    segs++;
    if (!slash) break;
    p = slash + 1;
  }

  if (segs == 0 || segLen[0] == 0) return true;   /* no address segment */
  if (segs > 3) out->tooDeep = true;

  for (int i = 0; i < segLen[0]; i++)
    if (seg[0][i] < '0' || seg[0][i] > '9') return true;   /* addr stays -1 */

  int a = 0;
  for (int i = 0; i < segLen[0]; i++) {
    a = a * 10 + (seg[0][i] - '0');
    if (a > 99999) return true;
  }
  out->addr = a;

  if (segs >= 2 && !copySeg(out->sub, seg[1], segLen[1])) out->tooDeep = true;
  if (segs >= 3 && !copySeg(out->sub2, seg[2], segLen[2])) out->tooDeep = true;
  return true;
}

static bool is(const char* a, const char* b) { return strcmp(a, b) == 0; }

ApiRoute apiRoute(const char* method, const ApiPath* p) {
  if (!method || !p || p->addr < 0 || p->tooDeep) return API_UNKNOWN;

  const bool hasSub2 = p->sub2[0] != '\0';

  /* The one route that takes a third segment. */
  if (is(method, "DELETE") && is(p->sub, "sms")) {
    if (hasSub2) return API_SMS_DELETE_ONE;
    /* A query string on the collection route means the caller was aiming at a
       single message. Wiping the SIM is not a reasonable reading of that. */
    return p->hasQuery ? API_SMS_DELETE_AMBIGUOUS : API_SMS_DELETE_ALL;
  }

  /* Every other route consumes exactly two segments. A third is a path that
     does not exist, not a decoration to be dropped. */
  if (hasSub2) return API_UNKNOWN;

  if (is(method, "GET")) {
    if (is(p->sub, ""))      return API_SLAVE;
    if (is(p->sub, "ping"))  return API_PING;
    if (is(p->sub, "modem")) return API_MODEM;
    if (is(p->sub, "slot"))  return API_SLOT_GET;
    if (is(p->sub, "cards")) return API_CARDS_GET;
    if (is(p->sub, "sms"))   return API_SMS_LIST;
    if (is(p->sub, "log"))   return API_LOG;
    return API_UNKNOWN;
  }

  if (is(method, "PUT")) {
    if (is(p->sub, "slot")) return API_SLOT_PUT;
    return API_UNKNOWN;
  }

  if (is(method, "POST")) {
    if (is(p->sub, "sms"))     return API_SMS_SEND;
    if (is(p->sub, "cards"))   return API_CARDS_SCAN;
    if (is(p->sub, "reset"))   return API_RESET;
    if (is(p->sub, "at"))      return API_AT;
    if (is(p->sub, "command")) return API_COMMAND;
    return API_UNKNOWN;
  }

  return API_UNKNOWN;
}

bool apiValidSmsNumber(const char* s, int maxLen) {
  if (!s || !*s || maxLen <= 0) return false;

  const char* p = s;
  if (*p == '+') p++;
  if (!*p) return false;

  int digits = 0;
  for (; *p; p++) {
    if (*p < '0' || *p > '9') return false;
    digits++;
  }

  return digits > 0 && (int)strlen(s) <= maxLen;
}

bool apiValidSmsText(const char* s, int maxLen) {
  if (!s || !*s || maxLen <= 0) return false;
  return (int)strlen(s) <= maxLen;
}
