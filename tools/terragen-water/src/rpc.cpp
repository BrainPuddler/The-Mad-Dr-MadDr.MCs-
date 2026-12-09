#include "tgwater/rpc.hpp"
#include <algorithm>
#include <cstdint>
#include <cstring>

#ifdef _WIN32
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using sock_t = SOCKET;
  static const sock_t kBad = INVALID_SOCKET;
  static void closeSock(sock_t s) { closesocket(s); }
#else
  #include <arpa/inet.h>
  #include <netdb.h>
  #include <sys/socket.h>
  #include <sys/time.h>
  #include <unistd.h>
  using sock_t = int;
  static const sock_t kBad = -1;
  static void closeSock(sock_t s) { ::close(s); }
#endif

namespace tgw {

namespace {
struct WsaInit {
#ifdef _WIN32
    WsaInit() { WSADATA d; WSAStartup(MAKEWORD(2, 2), &d); }
    ~WsaInit() { WSACleanup(); }
#endif
};
bool sendAll(sock_t s, const char* p, size_t n) {
    while (n) {
        int k = (int)::send(s, p, (int)std::min<size_t>(n, 1 << 20), 0);
        if (k <= 0) return false;
        p += k; n -= (size_t)k;
    }
    return true;
}
}  // namespace

Json RpcClient::call(const std::string& method, const std::string& paramsJson) {
    static WsaInit wsa; (void)wsa;
    const long id = nextId_++;
    const std::string msg = "{\"jsonrpc\":\"2.0\",\"method\":" + jsonQuote(method) +
                            ",\"params\":" + paramsJson + ",\"id\":" + std::to_string(id) + "}";

    addrinfo hints{}, *res = nullptr;
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &res) != 0 || !res)
        throw RpcError("cannot resolve " + host);
    sock_t s = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s == kBad) { freeaddrinfo(res); throw RpcError("socket() failed"); }
#ifdef _WIN32
    DWORD tv = (DWORD)timeoutSec * 1000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, (const char*)&tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, (const char*)&tv, sizeof tv);
#else
    timeval tv{timeoutSec, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
#endif
    if (::connect(s, res->ai_addr, (int)res->ai_addrlen) != 0) {
        freeaddrinfo(res); closeSock(s);
        throw RpcError("cannot connect to Terragen RPC at " + host + ":" + std::to_string(port) +
                       " (is Terragen running with RPC enabled?)");
    }
    freeaddrinfo(res);

    const uint32_t len = (uint32_t)msg.size();
    const char hdr[4] = {(char)(len & 255), (char)((len >> 8) & 255), (char)((len >> 16) & 255), (char)(len >> 24)};
    if (!sendAll(s, hdr, 4) || !sendAll(s, msg.data(), msg.size())) { closeSock(s); throw RpcError("send failed"); }

    std::string reply; char buf[4096];
    for (;;) {
        int k = (int)::recv(s, buf, sizeof buf, 0);
        if (k < 0) { closeSock(s); throw RpcError("receive failed or timed out"); }
        if (k == 0) break;
        reply.append(buf, (size_t)k);
        if (reply.size() > (64u << 20)) { closeSock(s); throw RpcError("reply too large"); }
    }
    closeSock(s);

    Json j;
    try { j = parseJson(reply); } catch (std::exception& e) { throw RpcError(std::string("bad reply: ") + e.what()); }
    if (const Json* e = j.find("error")) {
        const Json* m = e->find("message");
        throw RpcError("Terragen error calling " + method + ": " + (m ? m->asText() : "unknown"));
    }
    const Json* r = j.find("result");
    if (!r) throw RpcError("reply has no result");
    return *r;
}

static std::string idParam(const std::string& id) { return jsonQuote(id); }

std::string RpcClient::root() {
    std::string v = call("root").asText();
    return v == "0" ? "" : v;
}
std::string RpcClient::createChild(const std::string& parent, const std::string& cls) {
    std::string v = call("create_child", "[" + idParam(parent) + "," + jsonQuote(cls) + "]").asText();
    return (v == "0") ? "" : v;
}
void RpcClient::setParam(const std::string& id, const std::string& p, const std::string& v) {
    call("set_param_from_string", "[" + idParam(id) + "," + jsonQuote(p) + "," + jsonQuote(v) + "]");
}
std::vector<std::string> RpcClient::paramNames(const std::string& id) {
    Json r = call("param_names", "[" + idParam(id) + "]");
    std::vector<std::string> out;
    for (auto& e : r.a) out.push_back(e.asText());
    return out;
}
bool RpcClient::insertClipFile(const std::string& path) {
    Json r = call("insert_clip_file", "[" + jsonQuote(path) + "]");
    return r.type == Json::Bool ? r.b : r.asText() != "0";
}

ApplyReport applyRecipe(RpcClient& c, const Recipe& rc, bool validate) {
    ApplyReport rep;
    const std::string root = c.root();
    if (root.empty()) throw RpcError("no open project (root() returned nothing)");
    std::vector<std::pair<const NodeSpec*, std::string>> made;

    for (const NodeSpec& n : rc.nodes) {
        std::string id = c.createChild(root, n.cls);
        if (id.empty()) { rep.failedNodes.push_back(n.name + " (" + n.cls + ")"); continue; }
        ++rep.created; made.emplace_back(&n, id);
        c.setParam(id, "name", n.name);
    }
    for (auto& [n, id] : made) {
        std::vector<std::string> known;
        if (validate) known = c.paramNames(id);
        auto ok = [&](const std::string& p) {
            if (!validate) return true;
            if (std::find(known.begin(), known.end(), p) != known.end()) return true;
            rep.unknownParams.push_back(n->name + "." + p);
            return false;
        };
        for (auto& p : n->params) if (ok(p.first)) { c.setParam(id, p.first, p.second); ++rep.paramsSet; }
        for (auto& l : n->links) if (ok(l.first)) { c.setParam(id, l.first, l.second); ++rep.linksSet; }
    }
    return rep;
}

}  // namespace tgw
