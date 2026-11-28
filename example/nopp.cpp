#define NOPP_IMPLEMENTATION
#include "../nopp.hpp"

int main(int argc, char *argv[]) {
  NOPP::NOPP nopp{argc, argv};
  nopp.rebuild_urself();

  // Enable memoization in fib?
  auto memo = nopp.option<bool>("--memo").value();

  auto main_o = NOPP::Step::create({"g++", "-c", "-o", "main.o", "main.cpp"})
                    ->in_out("main.cpp", "main.o")
                    ->in_out("fib.h", "main.o");

  std::vector<std::string> fib_comp;
  fib_comp.push_back("g++");
  fib_comp.push_back("-c");
  if (memo) {
    fib_comp.push_back("-DMEMO");
  }
  fib_comp.push_back("-o");
  fib_comp.push_back("fib.o");
  fib_comp.push_back("fib.cpp");
  auto fib_o = NOPP::Step::create(fib_comp)
                   ->in_out("fib.cpp", "fib.o")
                   ->in_out("fib.h", "fib.o")
                   ->modifier("memo", memo);

  auto linking = NOPP::Step::create({"g++", "-o", "main", "main.o", "fib.o"})
                     ->depend_on(main_o)
                     ->in_out("main.o", "main")
                     ->depend_on(fib_o)
                     ->in_out("fib.o", "main");

  nopp.get_default()->depend_on(linking);

  std::string arg = nopp.option<std::string>("--arg").value_or("");

  auto run = NOPP::Step::create({"./main", arg})->depend_on(linking);
  nopp.action("run")->depend_on(run);

  nopp.build();
}
