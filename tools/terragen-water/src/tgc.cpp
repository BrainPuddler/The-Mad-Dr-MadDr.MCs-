#include "tgwater/tgc.hpp"

namespace tgw {

std::string xmlEscape(const std::string& s) {
    std::string r;
    for (char c : s) {
        switch (c) {
            case '&': r += "&amp;"; break; case '<': r += "&lt;"; break; case '>': r += "&gt;"; break;
            case '"': r += "&quot;"; break; case '\'': r += "&apos;"; break; default: r += c;
        }
    }
    return r;
}

std::string toTgc(const Recipe& rc) {
    std::string o = "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<terragen_clip>\n";
    for (const NodeSpec& n : rc.nodes) {
        o += "  <" + n.cls + " name=\"" + xmlEscape(n.name) + "\"";
        for (auto& p : n.params) o += " " + p.first + "=\"" + xmlEscape(p.second) + "\"";
        for (auto& l : n.links) o += " " + l.first + "=\"" + xmlEscape(l.second) + "\"";
        o += "/>\n";
    }
    return o + "</terragen_clip>\n";
}

}  // namespace tgw
