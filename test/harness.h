#ifndef TEST_HARNESS_H
#define TEST_HARNESS_H

/* Assertion helpers and the process-per-test runner shared by the host suites.
 *
 * One copy, for the same reason firmware/shared/ exists: helpers duplicated
 * per suite drift, and the same failure then prints differently depending on
 * which file you are reading.
 *
 * RUN() forks. A test that dereferences a null pointer, trips a stack canary
 * or hits an AddressSanitizer report takes down only its own process; the
 * tests after it still run and the runner names the casualty. Mutation runs
 * hit exactly this -- a killed mutant left the binary dying on a signal part
 * way through and every later result went with it, so the surviving mutants
 * could not be told apart from the ones that were never reached. */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

/* Failures inside the running test. Reset per child, so a test only ever sees
   its own. */
static int h_fails = 0;

/* Failures across the whole suite, accumulated by the parent from child exit
   codes. */
static int h_total = 0;

static inline void ok(const char* what, int cond) {
  printf("  %-58s %s\n", what, cond ? "OK" : "FAIL");
  if (!cond) h_fails++;
}

static inline void eq(const char* what, const char* got, const char* want) {
  int c = got && strcmp(got, want) == 0;
  printf("  %-58s %s\n", what, c ? "OK" : "FAIL");
  if (!c) {
    printf("      expected \"%s\"\n      got      \"%s\"\n", want, got ? got : "(null)");
    h_fails++;
  }
}

static inline void eqi(const char* what, int got, int want) {
  int c = (got == want);
  printf("  %-58s %s\n", what, c ? "OK" : "FAIL");
  if (!c) { printf("      expected %d, got %d\n", want, got); h_fails++; }
}

/* Runs fn() in a child and returns the number of assertions that failed there.
   A child killed by a signal counts as one failure and is reported by name.
   The exit status carries only 8 bits, so the count saturates at 100 -- a
   suite failing that hard is read from the log, not from the number. */
static inline int h_run_test(const char* name, void (*fn)(void)) {
  fflush(stdout);  /* unflushed bytes would be duplicated by every child */
  pid_t pid = fork();
  if (pid < 0) { printf("  fork failed for %s: %s\n", name, strerror(errno)); return 1; }
  if (pid == 0) {
    h_fails = 0;
    fn();
    fflush(stdout);
    /* cppcheck cannot see fn() raise h_fails through the pointer and calls the
       clamp dead. It is not: a loop that counts one failure per iteration would
       otherwise wrap the 8-bit status round to zero and report a pass. */
    /* cppcheck-suppress knownConditionTrueFalse */
    exit(h_fails > 100 ? 100 : h_fails);
  }
  int status = 0;
  while (waitpid(pid, &status, 0) < 0) {
    if (errno == EINTR) continue;
    printf("  waitpid failed for %s: %s\n", name, strerror(errno));
    return 1;
  }
  if (WIFSIGNALED(status)) {
    printf("  *** %s CRASHED (signal %d), the rest of the suite still ran ***\n",
           name, WTERMSIG(status));
    return 1;
  }
  return WIFEXITED(status) ? WEXITSTATUS(status) : 1;
}

#define RUN(fn) (h_total += h_run_test(#fn, fn))

#define H_REPORT() (printf("\n%s\n", h_total ? "FAILURES" : "ALL TESTS PASSED"), \
                    h_total ? 1 : 0)

#endif
