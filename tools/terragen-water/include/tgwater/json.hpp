// Minimal JSON value + parser: enough for JSON-RPC 2.0 replies.
#pragma once
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace tgw {

struct Json {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double n = 0;
    std::string s;
    std::vector<Json> a;
    std::vector<std::pair<std::string, Json>> o;

    const Json* find(const std::string& key) const;
    // Terragen replies carry ids/ints as strings or numbers; this renders either.
    std::string asText() const;
};

Json parseJson(const std::string& text);  // throws std::runtime_error
std::string jsonQuote(const std::string& s);

}  // namespace tgw
