#include "http_client_internal.h"

#include <curl/curl.h>

namespace api_client {
namespace internal {
namespace {

size_t WriteCallback(char* ptr, size_t size, size_t nmemb, void* userdata) {
  if (!userdata || !ptr) {
    return 0;
  }
  std::string* out = static_cast<std::string*>(userdata);
  out->append(ptr, size * nmemb);
  return size * nmemb;
}

}  // namespace

std::string TrimTrailingSlashes(const std::string& input) {
  std::string out = input;
  while (!out.empty() && out.back() == '/') {
    out.pop_back();
  }
  return out;
}

bool BuildUrlWithQuery(const std::string& base_url, const std::string& endpoint,
                       const QueryList& query, std::string* url, std::string* error) {
  if (url) {
    url->clear();
  }
  if (error) {
    error->clear();
  }

  std::string path = endpoint;
  if (!path.empty() && path.front() != '/') {
    path = "/" + path;
  }

  std::string result = TrimTrailingSlashes(base_url) + path;
  if (query.empty()) {
    if (url) {
      *url = result;
    }
    return true;
  }

  CURL* curl = curl_easy_init();
  if (!curl) {
    if (error) {
      *error = "curl init failed";
    }
    return false;
  }

  result += "?";
  for (size_t i = 0; i < query.size(); ++i) {
    if (i > 0) {
      result += "&";
    }
    char* key_escaped = curl_easy_escape(curl, query[i].first.c_str(), 0);
    char* value_escaped = curl_easy_escape(curl, query[i].second.c_str(), 0);
    if (key_escaped) {
      result += key_escaped;
      curl_free(key_escaped);
    }
    result += "=";
    if (value_escaped) {
      result += value_escaped;
      curl_free(value_escaped);
    }
  }

  curl_easy_cleanup(curl);
  if (url) {
    *url = result;
  }
  return true;
}

RawHttpResponse ExecuteHttpRequest(const RawHttpRequest& request) {
  RawHttpResponse response;
  if (request.url.empty()) {
    response.error = "url required";
    return response;
  }

  CURL* curl = curl_easy_init();
  if (!curl) {
    response.error = "curl init failed";
    return response;
  }

  curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
  curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
  curl_easy_setopt(curl, CURLOPT_TIMEOUT, request.timeout_seconds);
  curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
  curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response.body);

  struct curl_slist* curl_headers = nullptr;
  curl_headers = curl_slist_append(curl_headers, "Accept: application/json");
  if (!request.content_type.empty()) {
    curl_headers =
        curl_slist_append(curl_headers, ("Content-Type: " + request.content_type).c_str());
  }
  for (const auto& header : request.headers) {
    if (header.first.empty()) {
      continue;
    }
    curl_headers = curl_slist_append(curl_headers, (header.first + ": " + header.second).c_str());
  }
  curl_easy_setopt(curl, CURLOPT_HTTPHEADER, curl_headers);

  if (request.method == "POST") {
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.c_str());
  } else {
    curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
    if ((request.method == "PUT" || request.method == "PATCH" || request.method == "DELETE") &&
        !request.body.empty()) {
      curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.c_str());
    }
  }

  const CURLcode code = curl_easy_perform(curl);
  if (code != CURLE_OK) {
    response.error = curl_easy_strerror(code);
  }

  curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &response.http_code);

  curl_slist_free_all(curl_headers);
  curl_easy_cleanup(curl);

  response.ok = response.error.empty() && response.http_code >= 200 && response.http_code < 300;
  return response;
}

}  // namespace internal
}  // namespace api_client
