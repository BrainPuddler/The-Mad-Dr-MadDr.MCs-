#pragma once
#include <string>
#include "tgwater/recipe.hpp"

namespace tgw {
// Serialise a recipe as a Terragen clip (.tgc): XML, one element per node,
// element name = node class, params and links as attributes.
std::string toTgc(const Recipe&);
std::string xmlEscape(const std::string&);
}  // namespace tgw
