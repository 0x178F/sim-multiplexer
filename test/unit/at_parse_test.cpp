/* firmware/slave/src/at_parse.cpp
 *
 * parseSmsHeader runs on input an outside party controls: the sender name of
 * an incoming sms. The bounds are tested before the happy path. */
#include "../../firmware/slave/src/at_parse.h"
#include <stdio.h>
#include <string.h>
#include "../harness.h"

static void test_trimRight(void) {
  printf("--- trimRight ---\n");
  char a[] = "abc   ";      int la = 6; trimRight(a, la);
  eq("trailing spaces removed", a, "abc");   ok("len updated", la == 3);

  char b[] = "abc\r\n";     int lb = 5; trimRight(b, lb);
  eq("CR LF removed", b, "abc");               ok("len updated (CRLF)", lb == 3);

  char c[] = "abc \r\n \r"; int lc = 8; trimRight(c, lc);
  eq("mixed trailing run removed", c, "abc");       ok("len updated (mixed)", lc == 3);

  char d[] = "   ";         int ld = 3; trimRight(d, ld);
  eq("all whitespace -> empty", d, "");           ok("len goes to zero", ld == 0);

  char e[] = "";            int le = 0; trimRight(e, le);
  eq("empty input stays empty", e, "");            ok("len stays 0", le == 0);

  /* The len > 0 guard, pinned. With an empty string the loop must not run at
     all; one relational operator out and it reads str[-1], and if the byte
     before happens to be whitespace it writes there and drives len negative.
     A plain empty-string case cannot show that -- whatever precedes it is
     luck -- so put a space there deliberately. */
  struct { char before[4]; char str[4]; } guard;
  memset(guard.before, ' ', sizeof(guard.before));
  guard.str[0] = '\0';
  int lguard = 0;
  trimRight(guard.str, lguard);
  ok("an empty string does not read before the buffer", guard.before[3] == ' ');
  ok("  and len never goes negative", lguard == 0);

  char f[] = "abc";         int lf = 3; trimRight(f, lf);
  eq("untouched when there is no trailing run", f, "abc");        ok("len unchanged", lf == 3);

  char g[] = "a b c  ";     int lg = 7; trimRight(g, lg);
  eq("inner spaces kept", g, "a b c");         ok("len reflects the inner spaces", lg == 5);
}

static void test_extractQuotedString(void) {
  printf("--- extractQuotedString ---\n");
  char out[32];

  ok("first pair found",
     extractQuotedString("+COPS: 0,0,\"Turkcell\"", 0, out, sizeof(out)));
  eq("  content correct", out, "Turkcell");

  ok("second pair found (startQuote=1)",
     extractQuotedString("\"a\",\"bb\"", 1, out, sizeof(out)));
  eq("  content correct", out, "bb");

  ok("false when there is no quote", !extractQuotedString("+COPS: 0", 0, out, sizeof(out)));
  eq("  out is emptied", out, "");

  ok("false on an unterminated quote", !extractQuotedString("\"acik", 0, out, sizeof(out)));
  eq("  out is emptied", out, "");

  ok("false on an empty quoted pair", !extractQuotedString("\"\"", 0, out, sizeof(out)));

  ok("false when the requested pair does not exist",
     !extractQuotedString("\"a\"", 2, out, sizeof(out)));

  char small[5];
  ok("a value as long as maxLen is REJECTED, not truncated",
     !extractQuotedString("\"abcde\"", 0, small, sizeof(small)));
  eq("  out is empty on rejection", small, "");
  ok("maxLen-1 is accepted",
     extractQuotedString("\"abc\"", 0, small, sizeof(small)));
  eq("  content correct", small, "abc");

  struct { char buf[5]; char canary[4]; } g;
  memset(&g, 0x7E, sizeof(g));
  g.buf[0] = '\0';
  extractQuotedString("\"abcdefghij\"", 0, g.buf, sizeof(g.buf));
  ok("never writes past the buffer on long input",
     g.canary[0] == 0x7E && g.canary[1] == 0x7E &&
     g.canary[2] == 0x7E && g.canary[3] == 0x7E);
}

static void test_extractDigits(void) {
  printf("--- extractDigits ---\n");
  char out[32];

  ok("reads a CCID reply",
     extractDigits("\r\n8990011234567890123\r\n\r\nOK\r\n", out, 21, 10));
  eq("  digits correct", out, "8990011234567890123");

  ok("reads an IMEI reply", extractDigits("\r\n358901234567890\r\nOK\r\n", out, 16, 14));
  eq("  digits correct", out, "358901234567890");

  ok("a line starting with '+' is skipped, no digits found",
     !extractDigits("\r\n+CCID: 8990011234\r\n\r\nOK\r\n", out, 21, 10));

  ok("false below minLen",
     !extractDigits("\r\n123\r\nOK\r\n", out, 21, 10));

  ok("false on empty input", !extractDigits("", out, 21, 10));
  eq("  out is emptied", out, "");

  ok("false when only OK comes back", !extractDigits("\r\nOK\r\n", out, 21, 10));

  ok("separators inside the line are dropped",
     extractDigits("\r\n89-90 01.1234567890\r\nOK\r\n", out, 21, 10));
  eq("  digits only", out, "8990011234567890");

  struct { char buf[8]; char canary[4]; } g;
  memset(&g, 0x7E, sizeof(g));
  ok("stops at maxLen digits",
     extractDigits("\r\n123456789012345\r\nOK\r\n", g.buf, 7, 5));
  eq("  exactly maxLen digits", g.buf, "1234567");
  ok("  terminator sits at out[maxLen]", g.buf[7] == '\0');
  ok("  never writes past the buffer",
     g.canary[0] == 0x7E && g.canary[1] == 0x7E &&
     g.canary[2] == 0x7E && g.canary[3] == 0x7E);

  /* A short read must not be left in out: all three callers -- readIccid,
     readImsi, readImei -- drop the return value and treat a non-empty buffer as
     a good read, so a clipped "8990" became the slot's cached iccid. */
  char partial[32];
  memset(partial, 'Z', sizeof(partial) - 1); partial[sizeof(partial) - 1] = '\0';
  ok("false when minLen is not met", !extractDigits("\r\n123\r\n", partial, 21, 10));

  ok("exactly minLen digits is accepted",
     extractDigits("\r\n1234567890\r\n", partial, 21, 10));
  eq("  and all of them are kept", partial, "1234567890");
  ok("one digit short is refused",
     !extractDigits("\r\n123456789\r\n", partial, 21, 10));
  eq("  and out is EMPTY, not a partial result", partial, "");

  ok("a clipped CCID reply is refused", !extractDigits("\r\n8990\r\n", partial, 21, 10));
  eq("  leaving nothing for a caller that ignores the return", partial, "");

  int leaked = 0;
  for (int n = 0; n < 10; n++) {
    char in[32], out2[32];
    int p2 = snprintf(in, sizeof(in), "\r\n");
    for (int i = 0; i < n; i++) in[p2++] = (char)('0' + i);
    snprintf(in + p2, sizeof(in) - p2, "\r\nOK\r\n");
    if (!extractDigits(in, out2, 21, 10) && out2[0] != '\0') leaked++;
  }
  ok("no refused length leaves digits behind", leaked == 0);
}

static void test_parseSmsHeader(void) {
  printf("--- parseSmsHeader ---\n");
  char sender[20], date[24], status[16];

  parseSmsHeader("+CMGL: 1,\"REC READ\",\"+447700900123\",,\"24/01/15,10:30:00+08\"",
                 sender, date, status);
  eq("status from a real header", status, "REC READ");
  eq("sender from a real header", sender, "+447700900123");
  eq("date from a real header",   date,   "24/01/15,10:30:00+08");

  parseSmsHeader("+CMGL: 2,\"REC UNREAD\",\"+447700900\",\"Operator\",\"24/02/01,08:00:00+08\"",
                 sender, date, status);
  eq("date is the last quoted field even with an alphanumeric one before it",
     date, "24/02/01,08:00:00+08");
  eq("  sender is still the second field", sender, "+447700900");

  parseSmsHeader("+CMGL: 3, no quotes here", sender, date, status);
  eq("header without quotes: status empty", status, "");
  eq("  sender empty", sender, "");
  eq("  date empty", date, "");

  parseSmsHeader("+CMGL: 4,\"REC READ\"", sender, date, status);
  eq("one pair: status is filled", status, "REC READ");
  eq("  sender stays empty", sender, "");
  eq("  date stays empty", date, "");

  parseSmsHeader("+CMGL: 5,\"REC READ\",\"+9055\"", sender, date, status);
  eq("two pairs: date stays empty (lastQ == q4)", date, "");
  eq("  sender is filled", sender, "+9055");

  parseSmsHeader("+CMGL: 6,\"THIS STATUS IS OVER SIXTEEN\",\"+9055\",\"24/01/01,00:00:00+08\"",
                 sender, date, status);
  eq("a status of 16+ chars is left EMPTY", status, "");
  eq("  the later fields are still read", sender, "+9055");

  parseSmsHeader("+CMGL: 7,\"REC READ\",\"THIS SENDER IS OVER TWENTY\",\"24/01/01,00:00:00+08\"",
                 sender, date, status);
  eq("a sender of 20+ chars is left EMPTY", sender, "");

  parseSmsHeader("+CMGL: 8,\"REC READ\",\"+9055\",\"THIS DATE IS WELL OVER TWENTY-FOUR\"",
                 sender, date, status);
  eq("a date of 24+ chars is left EMPTY", date, "");

  parseSmsHeader("+CMGL: 9,\"REC READ\",\"A|B:C\",\"24/01/01,00:00:00+08\"",
                 sender, date, status);
  eq("'|' and ':' in the sender pass through -- stripping is the caller's job",
     sender, "A|B:C");

  struct { char s[20]; char d[24]; char st[16]; char canary[4]; } g;
  memset(&g, 0x7E, sizeof(g));
  parseSmsHeader("+CMGL: 10,\"AAAAAAAAAAAAAAAAAAAAAAAAAAAAAA\",\"BBBBBBBBBBBBBBBBBBBBBBBBBBBB\","
                 "\"CCCCCCCCCCCCCCCCCCCCCCCCCCCCCCCC\"", g.s, g.d, g.st);
  ok("never writes past the buffers on oversized fields",
     g.canary[0] == 0x7E && g.canary[1] == 0x7E &&
     g.canary[2] == 0x7E && g.canary[3] == 0x7E);
}

/* Free-form operator text. The old scan skipped non-digits and kept collecting,
   so digits from unrelated parts of the reply were spliced into one "number"
   that was then written to eeprom and never re-queried. */
static void test_extractUssdPhone(void) {
  printf("--- extractUssdPhone ---\n");
  char out[16];
  const int L = 10;

  ok("a bare number is found", extractUssdPhone("5321234567", out, L));
  eq("  digits correct", out, "5321234567");

  ok("a leading 0 is skipped", extractUssdPhone("05321234567", out, L));
  eq("  digits correct", out, "5321234567");

  ok("a country prefix is skipped", extractUssdPhone("+905321234567", out, L));
  eq("  digits correct", out, "5321234567");

  ok("surrounding words do not matter",
     extractUssdPhone("Numaraniz: 5321234567 dir", out, L));
  eq("  digits correct", out, "5321234567");

  /* The bug: 5s from the balance were spliced onto the front of the number. */
  ok("a balance before the number does not poison it",
     extractUssdPhone("Bakiye 55.5 TL, numaraniz 05321234567", out, L));
  eq("  the balance digits are NOT spliced in", out, "5321234567");
  ok("  and the fabricated value is gone", strcmp(out, "5550532123") != 0);

  ok("digits split by punctuation are not joined",
     !extractUssdPhone("5.5.5.5.5.5.5.5.5.5", out, L));
  eq("  out is empty", out, "");

  ok("digits split by spaces are not joined",
     !extractUssdPhone("5 3 2 1 2 3 4 5 6 7", out, L));

  ok("a run of nine digits is refused", !extractUssdPhone("532123456", out, L));
  ok("a run of eleven digits is refused", !extractUssdPhone("53212345678", out, L));
  eq("  out is empty", out, "");

  ok("a run not starting with 5 is refused", !extractUssdPhone("4321234567", out, L));
  ok("no digits at all", !extractUssdPhone("Bakiyeniz yetersiz", out, L));
  ok("empty input", !extractUssdPhone("", out, L));
  ok("a null pointer is refused, not dereferenced", !extractUssdPhone(NULL, out, L));

  ok("the first qualifying run wins",
     extractUssdPhone("aa 5321234567 bb 5559998877", out, L));
  eq("  the first one", out, "5321234567");

  /* An 8-bit byte in the operator's reply must not index the ctype table with a
     negative value. UBSan in make test-san is what would report it. */
  ok("a high-bit byte in the reply is handled",
     extractUssdPhone("\xC3\xBC\xC3\xB6 5321234567", out, L));
  eq("  and the number is still found", out, "5321234567");

  struct { char buf[11]; char canary[4]; } g;
  memset(&g, 0x7E, sizeof(g));
  extractUssdPhone("aaaa5321234567bbbb", g.buf, L);
  ok("never writes past the buffer",
     g.canary[0] == 0x7E && g.canary[1] == 0x7E &&
     g.canary[2] == 0x7E && g.canary[3] == 0x7E);
}

int main(void) {
  RUN(test_trimRight);
  RUN(test_extractQuotedString);
  RUN(test_extractDigits);
  RUN(test_parseSmsHeader);
  RUN(test_extractUssdPhone);
  return H_REPORT();
}
