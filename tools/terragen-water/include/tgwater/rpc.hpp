// Terragen RPC client. Wire format (from Planetside's terragen_rpc 0.9.x):
// JSON-RPC 2.0, one TCP connection per call to localhost:36971, request
// framed as 4-byte little-endian length + UTF-8 JSON, reply = bytes until close.
#pragma once
#include <stdexcept>
#include <string>
#include <vector>
#include "tgwater/json.hpp"
#include "tgwater/recipe.hpp"

namespace tgw {

struct RpcError : std::runtime_error { using std::runtime_error::runtime_error; };

class RpcClient {
public:
    std::string host = "127.0.0.1";
    int port = 36971;
    int timeoutSec = 10;

    // paramsJson must be a JSON array literal, e.g. "[\"abc\"]".
    Json call(const std::string& method, const std::string& paramsJson = "[]");

    std::string root();
    std::string createChild(const std::string& parentId, const std::string& cls);  // "" on failure
    void setParam(const std::string& id, const std::string& param, const std::string& value);
    std::vector<std::string> paramNames(const std::string& id);
    bool insertClipFile(const std::string& path);

private:
    long nextId_ = 1;
};

struct ApplyReport {
    int created = 0;
    std::vector<std::string> failedNodes;      // class could not be created
    std::vector<std::string> unknownParams;    // "Node.param" Terragen did not list
    int paramsSet = 0, linksSet = 0;
};

// Builds the recipe in the open project under root(). With validate=true,
// params/links Terragen does not list in param_names are skipped and reported.
ApplyReport applyRecipe(RpcClient&, const Recipe&, bool validate);

}  // namespace tgw
