#include "cli.hpp"

#include "core/lua.hpp"
#include "core/module.hpp"
#include "core/process.hpp"
#include "core/scenario.hpp"
#include "core/stats.hpp"
#include "core/sweep.hpp"

#include <charconv>
#include <chrono>
#include <cstdio>
#include <format>
#include <fstream>
#include <new>
#include <sstream>
#include <thread>
#include <type_traits>

namespace simrun {

namespace fs = std::filesystem;

static const std::vector<std::string> kUsage{
    "simrun list",
    "simrun schema <module>",
    "simrun example <module> [--out FILE]",
    "simrun validate <scenario.toml>",
    "simrun run <scenario.toml> [--seed N] [--runs N] [--threads N] [--timeout SEC] [--max-mem MB] [--json FILE] [--trace FILE]",
    "simrun sweep <scenario.toml> --param player.attack.crit_chance=0.05:0.50:0.05 [--param ...] [same options as run]",
};
static constexpr double kMaxRuns = 1e9;

// Every reply has the same fields in the same order, whatever happened.
static json reply_body(const std::string& status, const json& facts) {
  json body{{"status", status}, {"engine_version", SIMRUN_VERSION}};
  for (const char* key : {"module", "scenario_hash"}) body[key] = facts.value(key, json());
  for (const char* key : {"game", "game_version", "notes"})
    if (facts.contains(key)) body[key] = facts[key];
  for (const char* key : {"seed", "runs"}) body[key] = facts.value(key, json());
  body["elapsed_ms"] = 0;
  return body;
}

static json failure(const std::string& status, const json& facts, const std::vector<Problem>& problems) {
  json body = reply_body(status, facts);
  body["errors"] = json::array();
  for (const Problem& p : problems) {
    json entry{{"field", p.field}, {"problem", p.problem}};
    if (!p.expected.empty()) entry["expected"] = p.expected;
    body["errors"].push_back(entry);
  }
  body["results"] = nullptr;
  body["warnings"] = json::array();
  return body;
}

static std::string module_names() {
  std::string names;
  for (const Module& m : modules()) names += (names.empty() ? "" : ", ") + m.name;
  return names;
}

static const Module* module_or_error(const std::string& field, const std::string& name) {
  if (const Module* m = find_module(name)) return m;
  throw ScenarioError(field, "unknown module \"" + name + "\"", "one of: " + module_names());
}

static Field full_schema(const Module& m) {
  std::vector<Field> fields{
      text("module", "Which simulation to run."),
      integer("runs", "How many times to repeat it.").range(1, kMaxRuns).def(m.default_runs),
      integer("seed", "Same seed, same random numbers.").range(0, 9e15).def(1),
      text("game", "Copied into the result.").optional(),
      text("game_version", "Copied into the result.").optional(),
      text("notes", "Copied into the result.").optional(),
  };
  fields.insert(fields.end(), m.fields.begin(), m.fields.end());
  return table("", "", std::move(fields));
}

// --- the job itself ---------------------------------------------------------

Reply execute(const Options& options, const std::string& toml, const fs::path& base_dir,
              const std::function<void(const json&)>& announce) {
  json facts{{"scenario_hash", hash_text(toml)}};
  try {
    json raw = parse_toml(toml);
    if (options.seed) raw["seed"] = *options.seed;
    if (options.runs) raw["runs"] = *options.runs;
    for (const char* key : {"module", "seed", "runs", "game", "game_version", "notes"})
      if (raw.contains(key) && raw[key].is_primitive()) facts[key] = raw[key];
    if (!raw.contains("module")) throw ScenarioError("module", "is missing", "one of: " + module_names());
    if (!raw["module"].is_string()) throw ScenarioError("module", "is not text", "one of: " + module_names());

    const Module& module = *module_or_error("module", raw["module"]);
    const Field schema = full_schema(module);
    const json cfg = validate(raw, schema, base_dir);
    module.check(cfg);
    for (const char* key : {"seed", "runs"}) facts[key] = cfg[key];
    if (const auto files = files_in(cfg, schema); !files.empty()) {
      std::string all = toml;
      for (const auto& file : files) all += read_file(file);
      facts["scenario_hash"] = hash_text(all);
    }
    if (announce) announce(facts);

    std::vector<std::string> warnings;
    if (!module.repeats && cfg["runs"] != 1) warnings.push_back(module.name + " has nothing random: runs has no effect");
    json results;
    if (options.command == "validate") {
      results = {{"valid", true}};
    } else {
      std::ofstream trace;
      if (!options.trace_file.empty()) {
        trace.open(options.trace_file, std::ios::binary);
        if (!trace) throw ScenarioError("--trace", "cannot write to " + options.trace_file, "a writable file path");
        trace << facts.dump() << "\n";
      }
      Job job{cfg, cfg["seed"].get<std::uint64_t>(), cfg["runs"], options.threads, trace.is_open() ? &trace : nullptr, warnings};
      if (job.threads == 0) job.threads = std::max(1u, std::thread::hardware_concurrency());
      results = options.command == "sweep"
                    ? sweep(module, raw, [&](const json& changed) { return validate(changed, schema, base_dir); }, options.params, job)
                    : module.run(job);
      if (trace.is_open() && !trace.flush()) throw std::runtime_error("could not write all of " + options.trace_file);
    }
    json body = reply_body("ok", facts);
    body["results"] = std::move(results);
    body["warnings"] = warnings;
    return {kOk, body};
  } catch (const ScenarioError& e) {
    return {kInvalid, failure("invalid_scenario", facts, e.problems)};
  } catch (const ScriptError& e) {
    const std::string message = e.what();
    const auto colon = message.find(':');
    return {kRuntime, failure("script_error", facts, {{message.substr(0, colon), message, ""}})};
  } catch (const std::bad_alloc&) {
    return {kMemory, failure("memory_limit", facts, {{"--max-mem", "ran out of memory", "fewer runs, a smaller scenario or a higher --max-mem"}})};
  } catch (const std::exception& e) {
    return {kRuntime, failure("runtime_error", facts, {{"(engine)", e.what(), ""}})};
  }
}

// --- command line -----------------------------------------------------------

template <class T>
static T parse_number(const std::string& name, const std::string& value, double low, double high) {
  T out{};
  bool ok = false;
  if constexpr (std::is_floating_point_v<T>) {
    const std::optional<double> x = read_number(value);
    ok = x.has_value();
    out = x.value_or(0);
  } else {
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), out);
    ok = error == std::errc{} && end == value.data() + value.size();
  }
  if (!ok || static_cast<double>(out) < low || static_cast<double>(out) > high)
    throw ScenarioError(name, "\"" + value + "\" is not usable", std::format("a number from {} to {}", tidy(low), tidy(high)));
  return out;
}

static Options parse_options(const std::vector<std::string>& args) {
  Options o;
  o.command = args.at(0);
  const bool runs_scenario = o.command == "run" || o.command == "sweep" || o.command == "validate";
  for (std::size_t i = 1; i < args.size(); ++i) {
    if (!args[i].starts_with("--")) {
      if (!o.target.empty()) throw ScenarioError(args[i], "is one argument too many", "options start with --");
      o.target = args[i];
      continue;
    }
    std::string name = args[i], value;
    const auto equals = name.find('=');
    if (equals != std::string::npos) {
      value = name.substr(equals + 1);
      name.resize(equals);
    } else if (i + 1 < args.size()) {
      value = args[++i];
    }
    if (value.empty()) throw ScenarioError(name, "has no value", name + " VALUE");
    if (o.command == "example" && name == "--out") o.out_file = value;
    else if (o.command == "sweep" && name == "--param") o.params.push_back(value);
    else if (runs_scenario && name == "--seed") o.seed = parse_number<std::int64_t>(name, value, 0, 9e15);
    else if (runs_scenario && name == "--runs") o.runs = parse_number<std::int64_t>(name, value, 1, kMaxRuns);
    else if (runs_scenario && name == "--threads") o.threads = parse_number<unsigned>(name, value, 1, 1024);
    else if (runs_scenario && name == "--timeout") o.timeout_s = parse_number<double>(name, value, 0.01, 1e6);
    else if (runs_scenario && name == "--max-mem") o.max_memory_mb = parse_number<std::int64_t>(name, value, 32, 1e6);
    else if (runs_scenario && name == "--json") o.json_file = value;
    else if (runs_scenario && name == "--trace") o.trace_file = value;
    else throw ScenarioError(name, "unknown option for " + o.command, "see: simrun help");
  }
  return o;
}

static Reply list_modules() {
  json body{{"status", "ok"}, {"engine_version", SIMRUN_VERSION}, {"modules", json::object()}};
  for (const Module& m : modules()) body["modules"][m.name] = m.summary;
  return {kOk, body};
}

static Reply show_schema(const std::string& name) {
  const Module& m = *module_or_error("<module>", name);
  return {kOk, {{"status", "ok"}, {"module", m.name}, {"summary", m.summary}, {"rules", m.rules}, {"fields", schema_json(full_schema(m))}}};
}

static Reply show_example(const Options& o) {
  const Module& m = *module_or_error("<module>", o.target);
  const std::string& example = examples().at(m.name);
  json body{{"status", "ok"}, {"module", m.name}};
  if (o.out_file.empty()) {
    body["scenario"] = example;
    return {kOk, body};
  }
  const fs::path path(o.out_file);
  if (fs::exists(path)) throw ScenarioError("--out", o.out_file + " already exists", "a new file name (nothing is overwritten)");
  std::error_code ignored;
  if (path.has_parent_path()) fs::create_directories(path.parent_path(), ignored);
  if (!(std::ofstream(path, std::ios::binary) << example << std::flush))
    throw ScenarioError("--out", "cannot write to " + o.out_file, "a writable file path");
  body["written_to"] = o.out_file;
  return {kOk, body};
}

// simrun may run without anybody watching, so it only replaces files that it wrote itself.
static void check_replaceable(const std::string& option, const std::string& file, const std::string& own_start) {
  if (file.empty() || !fs::exists(file)) return;
  std::string start(own_start.size(), '\0');
  std::ifstream in(file, std::ios::binary);
  in.read(start.data(), static_cast<std::streamsize>(start.size()));
  if (!fs::is_regular_file(file) || !in.is_open() || (in.gcount() > 0 && start != own_start))
    throw ScenarioError(option, file + " already exists and was not written by simrun " + option, "a new file name");
}

static void print_line(const json& value) {
  const std::string line = value.dump(-1, ' ', false, json::error_handler_t::replace) + "\n";
  std::fwrite(line.data(), 1, line.size(), stdout);
  std::fflush(stdout);
}

// Runs in the child: one line of facts, then one line with the whole reply.
static int child_main(const Options& o) {
  Reply reply;
  try {
    reply = execute(o, read_file(o.target), fs::path(o.target).parent_path(), print_line);
  } catch (const ScenarioError& e) {
    reply = {kInvalid, failure("invalid_scenario", json::object(), e.problems)};
  }
  print_line(reply.body);
  return reply.code;
}

// Runs in the parent: starts the child and turns whatever happens into one JSON reply.
static Reply supervise(const Options& o, const std::vector<std::string>& args) {
  std::vector<std::string> child_args{own_path(), "__child"};
  child_args.insert(child_args.end(), args.begin(), args.end());
  const ChildResult child = run_child(child_args, o.timeout_s, o.max_memory_mb);

  std::vector<json> lines;
  std::istringstream output(child.output);
  for (std::string line; std::getline(output, line);)
    if (json value = json::parse(line, nullptr, false); value.is_object()) lines.push_back(std::move(value));
  const bool finished = !lines.empty() && lines.back().contains("status") && child.crash.empty();
  const json facts = lines.empty() ? json::object() : lines.front();

  if (child.timed_out)
    return {kTimeout, failure("timeout", facts, {{"--timeout", std::format("stopped after {} s", tidy(o.timeout_s)),
                                                  "fewer runs, a smaller scenario or a higher --timeout"}})};
  if (child.hit_memory_limit && (!finished || child.exit_code != kOk))
    return {kMemory, failure("memory_limit", facts, {{"--max-mem", std::format("needed more than {} MB", o.max_memory_mb),
                                                      "fewer runs, a smaller scenario or a higher --max-mem"}})};
  if (!finished)
    return {kCrash, failure("crash", facts, {{"(engine)", "the simulation crashed: " + (child.crash.empty() ? std::format("it stopped without an answer (code {})", child.exit_code) : child.crash),
                                              "this is a bug in simrun, please keep the scenario file"}})};
  return {child.exit_code, lines.back()};
}

int run_command_line(int argc, char** argv) {
  prepare_process();
  std::vector<std::string> args(argv + 1, argv + argc);
  Reply reply;
  std::string json_file;
  try {
    if (!args.empty() && args[0] == "__child") return child_main(parse_options({args.begin() + 1, args.end()}));
    const std::string command = args.empty() ? "help" : args[0];
    if (command == "help" || command == "--help" || command == "-h" || command == "--version") {
      reply.body = {{"status", "ok"}, {"engine_version", SIMRUN_VERSION}, {"usage", kUsage}};
    } else {
      const Options o = parse_options(args);
      json_file = o.json_file;
      const bool known = command == "list" || command == "schema" || command == "example" || command == "validate" ||
                         command == "run" || command == "sweep";
      if (!known) throw ScenarioError(command, "unknown command", "list, schema, example, validate, run or sweep");
      if (command != "list" && o.target.empty())
        throw ScenarioError(command, "needs one more word", command == "schema" || command == "example" ? "a module name" : "a scenario file");
      if (command == "sweep" && (o.params.empty() || o.params.size() > 2))
        throw ScenarioError("--param", std::format("was given {} times", o.params.size()), "once or twice, like --param player.armor=0:50:10");
      if (command == "list") reply = list_modules();
      else if (command == "schema") reply = show_schema(o.target);
      else if (command == "example") reply = show_example(o);
      else {
        check_replaceable("--json", o.json_file, "{\n  \"status\"");
        check_replaceable("--trace", o.trace_file, "{\"scenario_hash\"");
        const auto start = std::chrono::steady_clock::now();
        reply = supervise(o, args);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
        reply.body["elapsed_ms"] = std::round(ms * 10) / 10;
      }
    }
  } catch (const ScenarioError& e) {
    json_file.clear();  // it may be the problem
    reply = {kInvalid, failure("invalid_command", json::object(), e.problems)};
  } catch (const std::exception& e) {
    reply = {kRuntime, failure("runtime_error", json::object(), {{"(engine)", e.what(), ""}})};
  }

  const std::string text = pretty(reply.body) + "\n";
  if (!json_file.empty() && !(std::ofstream(json_file, std::ios::binary) << text << std::flush)) {
    std::fprintf(stderr, "simrun: could not write %s\n", json_file.c_str());
    if (reply.code == kOk) reply.code = kRuntime;
  }
  std::fwrite(text.data(), 1, text.size(), stdout);
  return reply.code;
}

}  // namespace simrun
