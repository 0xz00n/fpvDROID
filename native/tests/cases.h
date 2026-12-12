// A test program's cases by name (kp_hdz_tests, kp_weak_signal_tests), so that one can be run by itself, and ctest
// can run them side by side, a process each (native/CMakeLists.txt, kp_case_tests):
//   PROGRAM            every case, in the table's order
//   PROGRAM NAME...    those cases alone
//   PROGRAM --list     the cases' names, a line each
// The table is the program's own, its KP_CASE(function) lines, and the only list: ctest asks for it (--list).
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <span>
#include <vector>

struct TestCase {
  const char *name;
  void (*run)();
};
#define KP_CASE(function) TestCase{#function, function}

// Runs the cases the command line names, in the order it names them; every case, in the table's order, if it names
// none. Arguments that begin with '-' are the program's own, but for --list: the names are printed and the program
// ends there. A name that is no case's ends it as well, with nothing run and as a failure: a ctest entry for a case
// that is gone does not pass.
inline void run_cases(std::span<const TestCase> cases, int argc, char **argv) {
  std::vector<const TestCase *> named;
  for (int i = 1; i < argc; i++) {
    if (std::strcmp(argv[i], "--list") == 0) {
      for (const TestCase &c : cases) std::puts(c.name);
      std::exit(0);
    }
    if (argv[i][0] == '-') continue;
    const TestCase *found = nullptr;
    for (const TestCase &c : cases)
      if (std::strcmp(c.name, argv[i]) == 0) found = &c;
    if (!found) {
      std::fprintf(stderr, "%s: no case named %s (--list names them)\n", argv[0], argv[i]);
      std::exit(2);
    }
    named.push_back(found);
  }
  if (named.empty())
    for (const TestCase &c : cases) c.run();
  for (const TestCase *c : named) c->run();
}
