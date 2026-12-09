#include "tgwater/json.hpp"
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tgw {

const Json* Json::find(const std::string& key) const {
    for (auto& kv : o) if (kv.first == key) return &kv.second;
    return nullptr;
}

std::string Json::asText() const {
    switch (type) {
        case Str: return s;
        case Bool: return b ? "true" : "false";
        case Num: { char buf[64]; std::snprintf(buf, sizeof buf, "%.17g", n); return buf; }
        default: return "";
    }
}

namespace {
struct P {
    const std::string& t; size_t i = 0;
    [[noreturn]] void fail(const char* m) { throw std::runtime_error(std::string("json: ") + m); }
    void ws() { while (i < t.size() && (t[i]==' '||t[i]=='\n'||t[i]=='\t'||t[i]=='\r')) ++i; }
    bool lit(const char* w) { size_t l = std::strlen(w); if (t.compare(i, l, w) == 0) { i += l; return true; } return false; }
    std::string str() {
        if (t[i] != '"') fail("expected string");
        ++i; std::string r;
        while (i < t.size() && t[i] != '"') {
            char c = t[i++];
            if (c != '\\') { r += c; continue; }
            if (i >= t.size()) fail("bad escape");
            char e = t[i++];
            switch (e) {
                case 'n': r += '\n'; break; case 't': r += '\t'; break; case 'r': r += '\r'; break;
                case 'b': r += '\b'; break; case 'f': r += '\f'; break;
                case 'u': {
                    if (i + 4 > t.size()) fail("bad \\u");
                    unsigned cp = (unsigned)std::strtoul(t.substr(i, 4).c_str(), nullptr, 16); i += 4;
                    if (cp < 0x80) r += (char)cp;
                    else if (cp < 0x800) { r += (char)(0xC0|(cp>>6)); r += (char)(0x80|(cp&63)); }
                    else { r += (char)(0xE0|(cp>>12)); r += (char)(0x80|((cp>>6)&63)); r += (char)(0x80|(cp&63)); }
                    break; }
                default: r += e;
            }
        }
        if (i >= t.size()) fail("unterminated string");
        ++i; return r;
    }
    Json val(int depth) {
        if (depth > 64) fail("too deep");
        ws(); if (i >= t.size()) fail("unexpected end");
        Json j; char c = t[i];
        if (c == '{') {
            ++i; j.type = Json::Obj; ws();
            if (t[i] == '}') { ++i; return j; }
            for (;;) {
                ws(); std::string k = str(); ws();
                if (t[i++] != ':') fail("expected :");
                j.o.emplace_back(k, val(depth + 1)); ws();
                if (t[i] == ',') { ++i; continue; }
                if (t[i] == '}') { ++i; return j; }
                fail("expected , or }");
            }
        }
        if (c == '[') {
            ++i; j.type = Json::Arr; ws();
            if (t[i] == ']') { ++i; return j; }
            for (;;) {
                j.a.push_back(val(depth + 1)); ws();
                if (t[i] == ',') { ++i; continue; }
                if (t[i] == ']') { ++i; return j; }
                fail("expected , or ]");
            }
        }
        if (c == '"') { j.type = Json::Str; j.s = str(); return j; }
        if (lit("true")) { j.type = Json::Bool; j.b = true; return j; }
        if (lit("false")) { j.type = Json::Bool; return j; }
        if (lit("null")) return j;
        char* end = nullptr; double d = std::strtod(t.c_str() + i, &end);
        if (end == t.c_str() + i) fail("bad value");
        i = (size_t)(end - t.c_str()); j.type = Json::Num; j.n = d; return j;
    }
};
}  // namespace

Json parseJson(const std::string& text) {
    P p{text}; Json j = p.val(0); p.ws();
    if (p.i != text.size()) p.fail("trailing data");
    return j;
}

std::string jsonQuote(const std::string& s) {
    std::string r = "\"";
    for (unsigned char c : s) {
        switch (c) {
            case '"': r += "\\\""; break; case '\\': r += "\\\\"; break;
            case '\n': r += "\\n"; break; case '\r': r += "\\r"; break; case '\t': r += "\\t"; break;
            default:
                if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); r += b; }
                else r += (char)c;
        }
    }
    return r + "\"";
}

}  // namespace tgw
