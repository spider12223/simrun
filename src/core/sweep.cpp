#include "core/sweep.hpp"

namespace simrun {

json sweep(const Module&, const json&, const std::function<json(const json&)>&, const std::vector<std::string>&, Job&) {
  throw ScenarioError("sweep", "is not part of this version yet", "run");
}

}  // namespace simrun
