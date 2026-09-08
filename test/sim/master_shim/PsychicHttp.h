#pragma once
/* The HTTP server, as a routing table.
 *
 * TCP and the HTTP wire format are not simulated -- what matters here is what
 * happens after a request is parsed: which handler a method and a path reach,
 * what it does to the slave over RS-485, and what JSON and status code come
 * back. So a request is a method, a uri and a body, and a response records the
 * status, the content type and the payload.
 */
#include "Arduino.h"
#include <vector>

enum PsychicHttpMethod { HTTP_GET = 0, HTTP_POST, HTTP_PUT, HTTP_DELETE };

class PsychicRequest {
 public:
  PsychicRequest(const char* u, const char* b) : _uri(u), _body(b ? b : "") {}
  String uri() const  { return _uri; }
  String body() const { return _body; }
 private:
  String _uri, _body;
};

class PsychicResponse {
 public:
  void addHeader(const char* k, const char* v) { headers.push_back(String(k)); headers.push_back(String(v)); }
  esp_err_t send(int code) { return send(code, "", ""); }
  esp_err_t send(int code, const char* type, const char* content) {
    status = code;
    contentType = type ? type : "";
    body = content ? content : "";
    sent = true;
    return ESP_OK;
  }
  int    status = 0;
  String contentType, body;
  bool   sent = false;
  std::vector<String> headers;
};

typedef esp_err_t (*PsychicHandler)(PsychicRequest*, PsychicResponse*);


class PsychicUploadHandler {
 public:
  template <typename F> void onUpload(F) {}
  template <typename F> void onRequest(F) {}
};

/* serveStatic returns something chainable; nothing is served here. */
struct PsychicStaticRoute { PsychicStaticRoute* setDefaultFile(const char*) { return this; } };

/* The firmware's server object is file-static, so the routes are mirrored into
   a registry the harness can read. Nothing in the firmware changes for it. */
struct PsychicRoute;
std::vector<PsychicRoute>& psychicRoutes();
PsychicHandler& psychicNotFound();

struct PsychicRoute {
  String            path;
  PsychicHttpMethod method;
  PsychicHandler    fn;
};

class PsychicHttpServer {
 public:
  struct { int max_uri_handlers = 8; } config;

  void on(const char* path, PsychicHttpMethod m, PsychicHandler fn) {
    routes.push_back(PsychicRoute{ String(path), m, fn });
    psychicRoutes().push_back(routes.back());
  }
  void on(const char*, PsychicHttpMethod, PsychicUploadHandler*) {}
  template <typename FS>
  PsychicStaticRoute* serveStatic(const char*, FS&, const char*) { return &staticRoute; }
  PsychicStaticRoute staticRoute;
  void onNotFound(PsychicHandler fn) { notFound = fn; psychicNotFound() = fn; }
  void begin(...) {}

  std::vector<PsychicRoute> routes;
  PsychicHandler notFound = 0;
};
