/* firmware/master/src/api_route.cpp
 *
 * Three defects live here, and all three answered with a success code:
 * a third path segment was dropped so deeper paths ran the parent's action,
 * "DELETE .../sms?index=3" erased the whole SIM, and an SMS number containing
 * ':' moved the split in the wire command and retargeted the message. */
#include "../../firmware/master/src/api_route.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static ApiRoute route(const char* method, const char* uri) {
  ApiPath p;
  apiParsePath(uri, &p);
  return apiRoute(method, &p);
}

static void routeIs(const char* method, const char* uri, ApiRoute want) {
  char what[120];
  snprintf(what, sizeof(what), "%s %s", method, uri);
  eqi(what, (int)route(method, uri), (int)want);
}

static void test_parse(void) {
  printf("--- path splitting ---\n");
  ApiPath p;

  ok("a bare slave path parses", apiParsePath("/api/v1/slaves/3", &p));
  eqi("  addr", p.addr, 3);
  eq("  no sub", p.sub, "");
  ok("  no query", !p.hasQuery);

  apiParsePath("/api/v1/slaves/12/sms", &p);
  eqi("two segments: addr", p.addr, 12);
  eq("  sub", p.sub, "sms");
  eq("  sub2 empty", p.sub2, "");

  apiParsePath("/api/v1/slaves/1/sms/7", &p);
  eq("three segments: sub2 is kept, not dropped", p.sub2, "7");

  apiParsePath("/api/v1/slaves/1/sms?index=3", &p);
  eq("the query is not part of the path", p.sub, "sms");
  ok("  but it is recorded", p.hasQuery);

  apiParsePath("/api/v1/slaves/1/sms?", &p);
  ok("an empty query does not count", !p.hasQuery);

  apiParsePath("/api/v1/slaves/1/sms/1/extra", &p);
  ok("a fourth segment is flagged", p.tooDeep);

  apiParsePath("/api/v1/slaves/abc/sms", &p);
  eqi("a non-numeric address is -1", p.addr, -1);

  apiParsePath("/api/v1/slaves/", &p);
  eqi("no address segment is -1", p.addr, -1);

  ok("a path outside the prefix is refused", !apiParsePath("/api/v1/system", &p));
  ok("  and a null uri", !apiParsePath(NULL, &p));

  char longSeg[200];
  snprintf(longSeg, sizeof(longSeg), "/api/v1/slaves/1/%.*s", 120, 
           "ssssssssssssssssssssssssssssssssssssssssssssssssssssssssssssssssssssssss");
  apiParsePath(longSeg, &p);
  ok("a segment too long to be a route name is flagged, not truncated", p.tooDeep);
}

static void test_routes(void) {
  printf("--- the routes that exist ---\n");
  routeIs("GET",    "/api/v1/slaves/3",           API_SLAVE);
  routeIs("GET",    "/api/v1/slaves/3/ping",      API_PING);
  routeIs("GET",    "/api/v1/slaves/3/modem",     API_MODEM);
  routeIs("GET",    "/api/v1/slaves/3/slot",      API_SLOT_GET);
  routeIs("GET",    "/api/v1/slaves/3/cards",     API_CARDS_GET);
  routeIs("GET",    "/api/v1/slaves/3/sms",       API_SMS_LIST);
  routeIs("GET",    "/api/v1/slaves/3/log",       API_LOG);
  routeIs("PUT",    "/api/v1/slaves/3/slot",      API_SLOT_PUT);
  routeIs("POST",   "/api/v1/slaves/3/sms",       API_SMS_SEND);
  routeIs("POST",   "/api/v1/slaves/3/cards",     API_CARDS_SCAN);
  routeIs("POST",   "/api/v1/slaves/3/reset",     API_RESET);
  routeIs("POST",   "/api/v1/slaves/3/at",        API_AT);
  routeIs("POST",   "/api/v1/slaves/3/command",   API_COMMAND);
  routeIs("DELETE", "/api/v1/slaves/3/sms",       API_SMS_DELETE_ALL);
  routeIs("DELETE", "/api/v1/slaves/3/sms/7",     API_SMS_DELETE_ONE);
}

/* A third segment used to be dropped, so the parent's action ran. Two of these
   are destructive: the card scan cuts the active SIM for ~1 ms and takes ~10 s,
   and reset restarts the modem. */
static void test_deeper_paths_are_not_the_parent(void) {
  printf("--- a third segment is an error, not a decoration ---\n");
  routeIs("POST", "/api/v1/slaves/1/cards/oops",   API_UNKNOWN);
  routeIs("POST", "/api/v1/slaves/1/reset/typo",   API_UNKNOWN);
  routeIs("POST", "/api/v1/slaves/1/at/extra",     API_UNKNOWN);
  routeIs("POST", "/api/v1/slaves/1/command/x",    API_UNKNOWN);
  routeIs("POST", "/api/v1/slaves/1/sms/5",        API_UNKNOWN);
  routeIs("GET",  "/api/v1/slaves/1/sms/5",        API_UNKNOWN);
  routeIs("GET",  "/api/v1/slaves/1/ping/again",   API_UNKNOWN);
  routeIs("PUT",  "/api/v1/slaves/1/slot/9",       API_UNKNOWN);
  routeIs("GET",  "/api/v1/slaves/1/log/tail",     API_UNKNOWN);

  ok("  none of them is the destructive card scan",
     route("POST", "/api/v1/slaves/1/cards/oops") != API_CARDS_SCAN);

  routeIs("DELETE", "/api/v1/slaves/1/sms/1/extra", API_UNKNOWN);
}

/* The one that erased data. The query was stripped before routing, so the URL
   landed on the collection route and answered 204. */
static void test_delete_sms_is_never_ambiguous(void) {
  printf("--- DELETE .../sms with a query must not wipe the sim ---\n");
  routeIs("DELETE", "/api/v1/slaves/1/sms?index=3", API_SMS_DELETE_AMBIGUOUS);
  routeIs("DELETE", "/api/v1/slaves/1/sms?i=1",     API_SMS_DELETE_AMBIGUOUS);
  routeIs("DELETE", "/api/v1/slaves/1/sms?all",     API_SMS_DELETE_AMBIGUOUS);

  ok("  and it is NOT the delete-everything route",
     route("DELETE", "/api/v1/slaves/1/sms?index=3") != API_SMS_DELETE_ALL);

  routeIs("DELETE", "/api/v1/slaves/1/sms",   API_SMS_DELETE_ALL);
  routeIs("DELETE", "/api/v1/slaves/1/sms?",  API_SMS_DELETE_ALL);
  ok("the documented single-message form is unaffected",
     route("DELETE", "/api/v1/slaves/1/sms/3") == API_SMS_DELETE_ONE);
  ok("  and keeps working with a query on it",
     route("DELETE", "/api/v1/slaves/1/sms/3?x=1") == API_SMS_DELETE_ONE);
}

static void test_bad_input(void) {
  printf("--- addresses and methods that do not route ---\n");
  routeIs("GET",   "/api/v1/slaves/abc/sms", API_UNKNOWN);
  routeIs("GET",   "/api/v1/slaves/",        API_UNKNOWN);
  routeIs("PATCH", "/api/v1/slaves/1/slot",  API_UNKNOWN);
  routeIs("GET",   "/api/v1/slaves/1/nope",  API_UNKNOWN);
  routeIs("PUT",   "/api/v1/slaves/1/sms",   API_UNKNOWN);
  routeIs("DELETE","/api/v1/slaves/1/cards", API_UNKNOWN);
  routeIs("get",   "/api/v1/slaves/1/ping",  API_UNKNOWN);

  ApiPath p;
  eqi("a null method routes nowhere", (int)apiRoute(NULL, &p), (int)API_UNKNOWN);
  eqi("a null path routes nowhere", (int)apiRoute("GET", NULL), (int)API_UNKNOWN);

  unsigned rs = 777;
  static const char PFX[] = "/api/v1/slaves/";
  int impossible = 0, reached = 0;
  /* Half the iterations carry the real prefix. Uniform random bytes never
     produce "/api/v1/slaves/" (95^-15), so without this the loop exits at
     apiParsePath's prefix test and the routing table is never reached -- the
     assertion below then holds no matter what the table does. */
  for (int it = 0; it < 20000; it++) {
    char uri[80];
    int n, off = 0;
    if (it & 1) { off = (int)strlen(PFX); memcpy(uri, PFX, off); }
    n = (int)(rs % (60 - off)) + 1;
    for (int i = 0; i < n; i++) { rs = rs * 1103515245u + 12345u; uri[off + i] = (char)(32 + (rs >> 16) % 95); }
    n += off;
    uri[n] = '\0';
    ApiPath q;
    apiParsePath(uri, &q);
    ApiRoute r = apiRoute("POST", &q);
    if (q.addr >= 0) reached++;
    if (r < API_UNKNOWN || r > API_SMS_DELETE_AMBIGUOUS) impossible++;
    /* Random junk must never reach a destructive route. */
    if (r == API_CARDS_SCAN || r == API_RESET) impossible++;
  }
  ok("20000 random uris route nowhere destructive", impossible == 0);
  ok("  and half of them really reached the routing table", reached > 0);
}

/* "sms:<number>:<text>" -- a ':' in the number moves the split. */
static void test_sms_number(void) {
  printf("--- sms number validation ---\n");
  ok("a plain number", apiValidSmsNumber("5321234567", 19));
  ok("an international number", apiValidSmsNumber("+447700900123", 19));
  ok("a single digit", apiValidSmsNumber("5", 19));
  ok("nineteen characters", apiValidSmsNumber("+123456789012345678", 19));

  ok("a ':' is refused -- it would retarget the message",
     !apiValidSmsNumber("+4477:00900123", 19));
  ok("twenty characters is refused", !apiValidSmsNumber("+1234567890123456789", 19));
  ok("letters are refused", !apiValidSmsNumber("+44abc", 19));
  ok("a '|' is refused", !apiValidSmsNumber("+44|123", 19));
  ok("spaces are refused", !apiValidSmsNumber("+44 7700 900123", 19));
  ok("dashes are refused", !apiValidSmsNumber("+44-7700-900123", 19));
  ok("a '+' alone is refused", !apiValidSmsNumber("+", 19));
  ok("a trailing '+' is refused", !apiValidSmsNumber("447700900123+", 19));
  ok("an inner '+' is refused", !apiValidSmsNumber("44+7700900123", 19));
  ok("an empty number is refused", !apiValidSmsNumber("", 19));
  ok("a null number is refused", !apiValidSmsNumber(NULL, 19));

  /* Nothing that passes may carry a wire separator. */
  const char* probes[] = { "+4477:0", "44:", ":44", "4|4", "4:4:4", "44\n55", "44\r55" };
  int leaked = 0;
  for (unsigned i = 0; i < sizeof(probes)/sizeof(probes[0]); i++)
    if (apiValidSmsNumber(probes[i], 19)) leaked++;
  ok("no accepted number contains a separator", leaked == 0);
}

/* A text of 232 to 255 characters used to pass the command pool and then be cut
   by the wire builder, so a partial message was really sent and the API
   answered 204 No Content. */
static void test_sms_text(void) {
  printf("--- sms text length ---\n");
  char t[512];

  printf("      SMS_TEXT_MAX = %d\n", SMS_TEXT_MAX);
  ok("a short text is accepted", apiValidSmsText("Hello", SMS_TEXT_MAX));

  memset(t, 'a', SMS_TEXT_MAX); t[SMS_TEXT_MAX] = '\0';
  ok("exactly SMS_TEXT_MAX is accepted", apiValidSmsText(t, SMS_TEXT_MAX));

  memset(t, 'a', SMS_TEXT_MAX + 1); t[SMS_TEXT_MAX + 1] = '\0';
  ok("one character more is refused", !apiValidSmsText(t, SMS_TEXT_MAX));

  /* The window that was actually broken. */
  memset(t, 'a', 240); t[240] = '\0';
  ok("a 240-character text is refused, not silently cut",
     !apiValidSmsText(t, SMS_TEXT_MAX));

  ok("an empty text is refused", !apiValidSmsText("", SMS_TEXT_MAX));
  ok("a null text is refused", !apiValidSmsText(NULL, SMS_TEXT_MAX));

  /* Separators are fine in a body: the wire format gives its length ahead of
     it, so the reader slices instead of searching. */
  ok("a body may contain '|' and ':'", apiValidSmsText("a|b:c", SMS_TEXT_MAX));
}

/* The limit has to be the frame's, not a round number: every accepted pair must
   build a legal command frame, and the first refused one must be where the
   frame would have failed. */
static void test_sms_command_fits_a_frame(void) {
  printf("--- the sms limit matches the frame ---\n");
  char number[SMS_NUMBER_MAX + 1], text[SMS_TEXT_MAX + 2];
  char wire[MAX_CMD_LEN], frame[CMD_FRAME_BUF_SIZE];

  number[0] = '+';
  memset(number + 1, '9', SMS_NUMBER_MAX - 1);
  number[SMS_NUMBER_MAX] = '\0';
  ok("the longest accepted number", apiValidSmsNumber(number, SMS_NUMBER_MAX));

  memset(text, 'x', SMS_TEXT_MAX); text[SMS_TEXT_MAX] = '\0';
  int n = snprintf(wire, sizeof(wire), "sms:%s:%s", number, text);
  ok("  with the longest accepted text still fits the command buffer",
     n > 0 && (size_t)n < sizeof(wire));
  ok("  and builds a legal frame at the worst-case header",
     protoBuildFrame(frame, sizeof(frame), PROTO_MAX_ADDR, 255, wire) > 0);

  memset(text, 'x', SMS_TEXT_MAX + 1); text[SMS_TEXT_MAX + 1] = '\0';
  snprintf(wire, sizeof(wire), "sms:%s:%s", number, text);
  ok("one character past the limit is where the frame fails",
     protoBuildFrame(frame, sizeof(frame), PROTO_MAX_ADDR, 255, wire) < 0);

  int broke = 0;
  for (int len = 1; len <= SMS_TEXT_MAX; len++) {
    memset(text, 'y', len); text[len] = '\0';
    if (!apiValidSmsText(text, SMS_TEXT_MAX)) { broke++; continue; }
    snprintf(wire, sizeof(wire), "sms:%s:%s", number, text);
    if (protoBuildFrame(frame, sizeof(frame), PROTO_MAX_ADDR, 255, wire) <= 0) broke++;
  }
  ok("every accepted length builds a frame; the limit never over-promises", broke == 0);
}

/* Found by make fuzz. A trailing slash on a path with three or more segments
   used to repoint the third segment at the end of the string while its recorded
   length stayed behind, and the copy then read that many bytes from there --
   past the caller's buffer, from a path that arrives off the network. */
static void test_trailing_slash_and_odd_paths(void) {
  printf("--- paths that end in a separator ---\n");
  struct { char uri[128]; char guard[64]; } g;
  ApiPath p;

  const char* odd[] = {
    "/api/v1/slaves/3/",
    "/api/v1/slaves/3/sms/",
    "/api/v1/slaves/3/sms/7/",
    "/api/v1/slaves/3//",
    "/api/v1/slaves/3///////",
    "/api/v1/slaves//",
    "/api/v1/slaves/",
    "/api/v1/slaves/3//v1/slaves/3/sms/",
  };
  int bad = 0;
  for (unsigned i = 0; i < sizeof(odd)/sizeof(odd[0]); i++) {
    memset(&g, 0x7E, sizeof(g));
    snprintf(g.uri, sizeof(g.uri), "%s", odd[i]);
    apiParsePath(g.uri, &p);
    for (int k = 0; k < 64; k++) if (g.guard[k] != 0x7E) { bad++; break; }
    if (strlen(p.sub) >= API_SEG_MAX || strlen(p.sub2) >= API_SEG_MAX) bad++;
    apiRoute("DELETE", &p);
    apiRoute("GET", &p);
  }
  ok("no trailing-separator path reads or writes past its buffer", bad == 0);

  apiParsePath("/api/v1/slaves/3/", &p);
  eqi("\"/slaves/3/\" still gives address 3", p.addr, 3);
  eq("  with an empty sub-resource", p.sub, "");

  apiParsePath("/api/v1/slaves/3/sms/", &p);
  eq("\"/slaves/3/sms/\" keeps the sub-resource", p.sub, "sms");
  eq("  and the empty index is empty, not stale", p.sub2, "");
  eqi("  so it is the collection delete, not a single one",
      (int)apiRoute("DELETE", &p), (int)API_SMS_DELETE_ALL);

  /* A long segment must still be refused rather than truncated into a match. */
  char deep[200];
  snprintf(deep, sizeof(deep), "/api/v1/slaves/3/%.*s/", 120,
           "cardscardscardscardscardscardscardscardscardscardscardscardscards");
  apiParsePath(deep, &p);
  ok("an over-long segment is flagged", p.tooDeep);
  eqi("  and routes nowhere", (int)apiRoute("POST", &p), (int)API_UNKNOWN);
}

int main(void) {
  RUN(test_parse);
  RUN(test_trailing_slash_and_odd_paths);
  RUN(test_routes);
  RUN(test_deeper_paths_are_not_the_parent);
  RUN(test_delete_sms_is_never_ambiguous);
  RUN(test_bad_input);
  RUN(test_sms_number);
  RUN(test_sms_text);
  RUN(test_sms_command_fits_a_frame);
  return H_REPORT();
}
