// Compile this file first using
// g++ -std=c++26 -o nopp nopp.cpp
//
// Then use ./nopp

#define NOPP_IMPLEMENTATION
#include "../../nopp.hpp"

int main(int argc, char *argv[]) {
  NOPP::NOPP nopp{argc, argv};
  nopp.rebuild_urself();

  // NOPP can track if it should run some steps using *conditions*.
  // But it's often easy to misconfigure them.

  // You can add any number of conditions to the step.
  // If step has conditions IT WON'T RUN unless at least one condition returns
  // true.

  // There are 3 types of conditions:
  // Plain conditions
  auto plain = NOPP::Step::create({"echo", "plain condition"})->add_cond([] {
    // Return true if you WANT to run this step
    return true;
  });
  nopp.get_default()->depend_on(plain);

  // in_out conditions
  // These check time of last modify of the `input_file` and `output_file`. If
  // `input_file` is newer than `output_file`, run this step.
  auto in_out = NOPP::Step::create({"touch", "touched"})
                    ->in_out("source", "touched")
                    ->add({"echo", "in_out condition"});
  // WARNING: here `in_out` condition applies ONLY for `touch touched` step. So
  // `echo 'in_out condition'` step will run even if `touch` one will be
  // blocked, as `echo` one DOESN'T have any condition on them.
  nopp.get_default()->depend_on(in_out);

  // If you wanted to run several steps according to some condition, use
  // `cond_depend_on()`. Dependencies added this way will run ONLY IF this step
  // would run.
  //
  // In here `echo` step runs when `source2` is newer than `touched2`. And
  // because `touch` step is a conditional dependency it runs only before
  // `echo`'s conditions are met.
  auto in_out_grouped =
      NOPP::Step::create({"echo", "in_out condition grouped"})
          ->in_out("source2", "touched2")
          ->cond_depend_on(NOPP::Step::create({"touch", "touched2"}));
  nopp.get_default()->depend_on(in_out_grouped);

  // modifier condition
  // These conditions are true only when the modifier's value changed compared
  // to the previous run of `./nopp`.
  // Their previous value is stored in ./.cache/[hashed_identifier]
  bool mod = nopp.option<bool>("--mod").value();
  auto modifier =
      NOPP::Step::create({"echo", "modifier"})->modifier("mod", mod);
  nopp.get_default()->depend_on(modifier);

  nopp.build();
}
