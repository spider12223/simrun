#pragma once
#include "core/module.hpp"

namespace simrun {

// Runs the module once per value of one or two parameters ("path=from:to:step") and returns a table.
json sweep(const Module& module, const json& raw, const std::function<json(const json&)>& validated,
           const std::vector<std::string>& params, Job& job);

}  // namespace simrun
