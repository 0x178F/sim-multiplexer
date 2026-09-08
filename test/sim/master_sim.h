#pragma once
/* Drives the master firmware: brings its four subsystems up, carries bytes
 * between the two boards, and turns a method plus a uri into the response the
 * matching handler produced. */
#include <stddef.h>

typedef struct {
  int  status;
  char contentType[64];
  char body[4096];
} SimHttpResult;

void masterSimInit(void);

/* Runs the master and the slave for ms of virtual time. */
void masterSimRun(unsigned long ms);

/* Returns 1 when a route matched and answered, 0 when nothing did. */
int simHttp(const char* method, const char* uri, const char* body, SimHttpResult* out);
