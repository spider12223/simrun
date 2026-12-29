#pragma once
#include <nlohmann/json.hpp>

#include <string>

namespace simrun {

using json = nlohmann::ordered_json;  // keeps fields in the order we write them

// Like dump(2), but small values stay on one line, so results are short to read.
std::string pretty(const json& value);

}  // namespace simrun
