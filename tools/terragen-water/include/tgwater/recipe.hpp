// A recipe is a plain node-graph description. The same recipe feeds both the
// .tgc writer and the live RPC builder, so the two outputs cannot drift apart.
#pragma once
#include <string>
#include <utility>
#include <vector>
#include "tgwater/hydro.hpp"

namespace tgw {

struct NodeSpec {
    std::string cls;   // Terragen node class (= XML element name in .tgc)
    std::string name;  // unique node name
    std::vector<std::pair<std::string, std::string>> params;  // value strings, TG XML rules
    // Connections: param name -> name of another node in this recipe.
    std::vector<std::pair<std::string, std::string>> links;
    std::string note;  // human-readable purpose (goes into the report, not the file)
};

struct Recipe {
    std::string name;
    std::vector<NodeSpec> nodes;
    std::vector<std::string> report;  // derived numbers, for the user
};

struct Options {
    StreamSpec stream;
    FallSpec fall;
    LakeSpec lake;
    unsigned seed = 1;
};

Recipe buildStream(const Options&);     // fast, steep, white-water stream
Recipe buildWaterfall(const Options&);  // sheet + streaks + plunge pool + mist
Recipe buildRiver(const Options&);      // wide, slower, still directional
Recipe buildLake(const Options&);       // wind-driven, non-directional

std::string fmt(double v);  // shortest sane decimal, locale independent

}  // namespace tgw
