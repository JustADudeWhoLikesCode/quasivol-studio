// A small web server for the app's own page. It listens on this computer only.
#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>

namespace qv {

struct HttpRequest {
  std::string method, path, query, body;
  std::map<std::string, std::string> headers;  // names in lower case
  std::string header(const char* name) const;
  std::string param(const char* name) const;   // from the query, decoded
};
struct HttpResponse {
  int status = 200;
  std::string type = "application/json", body;
  std::map<std::string, std::string> headers;
};

class HttpServer {
 public:
  using Handler = std::function<HttpResponse(const HttpRequest&)>;
  // port 0 picks a free one. Returns the port, or 0 with a message.
  int listen(int port, std::string& err);
  void run(Handler h);  // never returns while the program lives
  static constexpr size_t kMaxBody = 64u << 20;

 private:
  void serve(intptr_t socket);
  intptr_t listener_ = -1;
  int port_ = 0;
  Handler handler_;
};

}  // namespace qv
