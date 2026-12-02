#pragma once
#include <filesystem>
#include <functional>
#include <future>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <string_view>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace NOPP {

bool has_space(std::string str);

// Forward declaration
class NOPP;

// Step is a separate process
// It can depend on another steps
class Step {
public:
  enum Status {
    READY,
    RUNNING,
    DONE,
  };

  // Create a new EMPTY step
  static std::shared_ptr<Step> create();

  // Create a new step
  static std::shared_ptr<Step> create(std::span<const std::string> args);

  // Create a new step
  static std::shared_ptr<Step> create(std::initializer_list<std::string> args);

  // Create a new step, running a bash command
  static std::shared_ptr<Step> bash(std::string_view command);

  // Create a new EMPTY step, put previous as the dependency and return this
  // new step.
  std::shared_ptr<Step> add();

  // Create a new step, put previous as the dependency and return this new step.
  std::shared_ptr<Step> add(std::span<const std::string> args);

  // Create a new step, put previous as the dependency and return this new step.
  std::shared_ptr<Step> add(std::initializer_list<std::string> args);

  // Add a dependency. Dependencies run before this step
  std::shared_ptr<Step> depend_on(std::shared_ptr<Step> other);

  // Add a dependency. Dependencies run before this step
  // These dependencies run ONLY when this step run
  std::shared_ptr<Step> cond_depend_on(std::shared_ptr<Step> other);

  // Add a condition to fulfill.
  // All conditions are OR-ed together. If any condition is true, the step won't
  // be skipped.
  std::shared_ptr<Step> add_cond(std::function<bool()> cond);

  // Add a condition to fulfill.
  // Run this step if input_file is newer than output_file.
  std::shared_ptr<Step> in_out(std::filesystem::path input_file,
                               std::filesystem::path output_file);

  // Add a condition to fulfill.
  // Run this step if some modifier changed compared to the previous run
  template <class T>
  std::shared_ptr<Step> modifier(std::string_view identifier, T value);

  // Wait for dependencies and then run this step on a new thread.
  void run(NOPP &nopp);

  // Get a future of this step.
  std::shared_future<void> get_future() { return future; }

private:
  // Step that does nothing
  Step() { future = promise.get_future().share(); }

  // Run the process args[0] with args[1..] arguments
  Step(std::span<const std::string> args);

  std::weak_ptr<Step> self;

  Status status = READY;
  std::map<std::string, std::string> modifiers;
  std::vector<std::function<bool()>> conditions;
  std::vector<std::shared_ptr<Step>> dependencies;
  std::vector<std::shared_ptr<Step>> conditioned_dependencies;
  std::vector<std::string> args;
  std::shared_future<void> future;
  std::promise<void> promise;
  std::jthread running_thread;
};

// Main class
// Stores the building state
class NOPP {
  friend class Step;

public:
  NOPP(int argc, char *argv[]);

  // Read a value of some option provided to the `./nopp`
  template <class T> std::optional<T> option(std::string_view str);

  // Rebuild `./nopp` if nopp.cpp changed
  void rebuild_urself();

  // It's buildin' time!
  // Blocking. Waits for the building to end.
  void build();

  // Get default action
  // Add steps as dependencies to run them when action runs
  std::shared_ptr<Step> get_default() { return default_action; }
  // Create a new action runnable using `./nopp action_name`
  std::shared_ptr<Step> action(std::string_view str);

private:
  std::string selected_action = "default";
  std::map<std::string, std::shared_ptr<Step>> actions;

  std::shared_ptr<Step> default_action;
  std::shared_ptr<Step> rebuildng_urself_step;

  std::vector<std::pair<std::string, std::string>> options;
  char **argv;
  int argc;

  std::mutex cout_mutex;
};

} // namespace NOPP

#ifdef NOPP_IMPLEMENTATION
#include <algorithm>
#include <fstream>
#include <iostream>
#include <string>
namespace NOPP {
bool has_space(std::string str) {
  return std::ranges::fold_left(
      str, false, [](bool prev, char c) { return prev || isspace(c); });
}

template <> std::optional<bool> NOPP::option<bool>(std::string_view str) {
  for (auto &opt : options) {
    if (opt.first == str)
      return true;
  }

  return false;
}

template <> std::optional<int> NOPP::option<int>(std::string_view str) {
  for (auto &opt : options) {
    if (opt.first == str)
      return std::stoi(opt.second);
  }

  return {};
}

template <>
std::optional<std::string> NOPP::option<std::string>(std::string_view str) {
  for (auto &opt : options) {
    if (opt.first == str)
      return opt.second;
  }

  return {};
}

std::shared_ptr<Step> Step::create() {
  auto ret = std::shared_ptr<Step>{new Step()};
  ret->self = ret;
  return ret;
}

std::shared_ptr<Step> Step::create(std::span<const std::string> args) {
  auto ret = std::shared_ptr<Step>{new Step(args)};
  ret->self = ret;
  return ret;
}

std::shared_ptr<Step> Step::create(std::initializer_list<std::string> args) {
  return create(std::span<const std::string>{args.begin(), args.size()});
}

std::shared_ptr<Step> Step::bash(std::string_view command) {
  return create({"bash", "-c", std::string{command}});
}

std::shared_ptr<Step> Step::add() {
  auto s = create();
  s->depend_on(self.lock());
  return s;
}

std::shared_ptr<Step> Step::add(std::span<const std::string> args) {
  auto s = create(std::move(args));
  s->depend_on(self.lock());
  return s;
}

std::shared_ptr<Step> Step::add(std::initializer_list<std::string> args) {
  return add(std::span<const std::string>{args.begin(), args.size()});
}

std::shared_ptr<Step> Step::depend_on(std::shared_ptr<Step> other) {
  dependencies.push_back(other);
  return self.lock();
}

std::shared_ptr<Step> Step::cond_depend_on(std::shared_ptr<Step> other) {
  conditioned_dependencies.push_back(other);
  return self.lock();
}

void Step::run(NOPP &nopp) {
  // Run step only once
  if (status != READY)
    return;

  auto rebuild_all = nopp.option<bool>("--rebuild-all").value();

  status = RUNNING;
  // Separate thread!
  running_thread = std::jthread{[this, &nopp, rebuild_all]() {
    // Run unconditional dependencies and wait for them
    {
      std::vector<std::shared_future<void>> futures;

      for (auto &dep : dependencies) {
        dep->run(nopp);
        futures.push_back(dep->get_future());
      }
      for (auto &f : futures) {
        f.wait();
      }
    }

    // Run only when this step has some command to run
    if (args.size() > 0) {
      bool should_run_conditions = false;
      for (auto &cond : conditions) {
        if (cond()) {
          should_run_conditions = true;
          break;
        }
      }

      bool should_run_modifiers = false;
      std::filesystem::create_directory(".cache");
      for (auto &mod : modifiers) {
        auto cache_file = std::filesystem::path{".cache"} /
                          std::to_string(std::hash<std::string>{}(mod.first));
        if (std::filesystem::exists(cache_file)) {
          std::ifstream file{cache_file, std::ios::binary};

          std::stringstream ss;
          ss << file.rdbuf();
          ss.flush();
          std::string file_content = ss.str();

          should_run_modifiers |= mod.second != file_content;
        } else {
          should_run_modifiers = true;
        }

        {
          std::ofstream file{cache_file, std::ios::binary};
          file << mod.second;
        }
      }

      if (should_run_conditions || should_run_modifiers ||
          (modifiers.size() == 0 && conditions.size() == 0) || rebuild_all) {
        // Run CONDITIONAL dependencies and wait for them
        // These run only if this step would run
        {
          std::vector<std::shared_future<void>> futures;

          for (auto &dep : conditioned_dependencies) {
            dep->run(nopp);
            futures.push_back(dep->get_future());
          }
          for (auto &f : futures) {
            f.wait();
          }
        }

        // Log on the stdout
        std::unique_lock lock{nopp.cout_mutex};
        std::cout << "nopp: ";
        for (auto &a : args) {
          if (has_space(a))
            std::cout << '\'' << a << "' ";
          else
            std::cout << a << ' ';
        }
        std::cout << '\n';
        lock.unlock();

        // Run execvp() with step's command
        pid_t pid = fork();
        if (pid == 0) {
          std::vector<char *> buf;
          for (auto &a : args) {
            buf.push_back(const_cast<char *>(a.c_str()));
          }
          buf.push_back(0);
          execvp(args[0].c_str(), buf.data());
        }

        // Wait for this step to end
        waitpid(pid, nullptr, 0);
      }
    }

    // This step has done running/there was nothing to run
    promise.set_value();
    status = DONE;
  }};
}

Step::Step(std::span<const std::string> args) {
  this->args.reserve(args.size());
  for (auto &a : args) {
    this->args.push_back(a);
  }
  future = promise.get_future().share();
}

std::shared_ptr<Step> Step::add_cond(std::function<bool()> cond) {
  conditions.push_back(cond);
  return self.lock();
}

std::shared_ptr<Step> Step::in_out(std::filesystem::path input_file,
                                   std::filesystem::path output_file) {
  return add_cond([input_file, output_file] {
    std::filesystem::file_time_type input_time;
    std::filesystem::file_time_type output_time;
    try {
      input_time = std::filesystem::last_write_time(input_file);
      output_time = std::filesystem::last_write_time(output_file);
    } catch (std::filesystem::filesystem_error e) {
      // Files don't exist
      return true;
    }

    return input_time >= output_time;
  });
}

template <>
std::shared_ptr<Step> Step::modifier<std::string>(std::string_view identifier,
                                                  std::string value) {
  modifiers.insert({std::string{identifier}, value});
  return self.lock();
}

template <>
std::shared_ptr<Step> Step::modifier<int>(std::string_view identifier,
                                          int value) {
  modifiers.insert({std::string{identifier}, std::to_string(value)});
  return self.lock();
}

template <>
std::shared_ptr<Step> Step::modifier<bool>(std::string_view identifier,
                                           bool value) {
  modifiers.insert({std::string{identifier}, std::to_string(value)});
  return self.lock();
}

NOPP::NOPP(int argc, char *argv[]) {
  this->argv = argv;
  this->argc = argc;
  default_action = Step::create();
  actions.insert({"default", default_action});

  rebuildng_urself_step =
      Step::create({"g++", "-std=c++26", "-o", argv[0], "nopp.cpp"});
  action("rebuild_nopp")->depend_on(rebuildng_urself_step);

  argc -= 1; // prog name
  argv += 1;

  if (argc > 0) {
    if (argv[0][0] != '-') {
      selected_action = argv[0];

      argc -= 1;
      argv += 1;
    }
  }

  std::pair<std::string, std::string> new_option;
  bool parsed_name = false;

  while (argc > 0) {
    std::string arg = argv[0];

    if (parsed_name == false) {
      if (arg[0] != '-') {
        std::cerr << "Option didn't start with '-'\n";
        exit(1);
      }

      if (arg.size() == 1) {
        std::cerr << "Option is just '-'\n";
        exit(1);
      }

      if (arg[1] != '-') {
        for (int i = 1; i < arg.size(); ++i) {
          options.push_back({std::string{"-"} + arg[i], ""});
        }
        argc -= 1;
        argv += 1;
        continue;
      }

      new_option.first = arg;
      parsed_name = true;
      argc -= 1;
      argv += 1;
      continue;
    }

    if (arg[0] != '-') {
      new_option.second = arg;
      argc -= 1;
      argv += 1;
    }

    options.push_back(new_option);
    new_option = {};
    parsed_name = false;
  }

  if (parsed_name) {
    options.push_back(new_option);
    new_option = {};
  }
}

void NOPP::rebuild_urself() {
  auto nopp_time = std::filesystem::last_write_time(argv[0]);
  auto nopp_source_time = std::filesystem::last_write_time("nopp.cpp");

  if (nopp_time >= nopp_source_time)
    return;

  rebuildng_urself_step->run(*this);
  rebuildng_urself_step->get_future().wait();

  std::vector<char *> new_args;
  new_args.reserve(argc + 2);
  for (int i = 0; i < argc; ++i) {
    new_args.push_back(argv[i]);
  }
  new_args.push_back(const_cast<char *>(std::string{"--rebuild-all"}.c_str()));
  new_args.push_back(nullptr);

  execvp(argv[0], new_args.data());
}

void NOPP::build() {
  auto &action = actions.at(selected_action);
  action->run(*this);
  action->get_future().wait();
}

std::shared_ptr<Step> NOPP::action(std::string_view str) {
  auto a = Step::create();
  actions.insert({std::string{str}, a});
  return a;
}
} // namespace NOPP
#endif
