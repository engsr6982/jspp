// Shared helper for test scenarios that spawn the test executable as a child
// process. The parent spawns itself with a Catch2 name filter and a
// child-mode environment variable; the spawned case gates on inChildProcess()
// and runs the scenario.
#pragma once

#include <string>

namespace jspp_test {

// True when the current process was spawned as a child scenario process.
bool inChildProcess();

// Spawns the current executable as a child process filtered to the given
// Catch2 test case name, with the child-mode environment variable set for
// the child only. Returns the child exit code. Requires an active Catch2
// test case: the executable sanity checks use assertions.
int spawnSelfChild(std::string const& filter);

} // namespace jspp_test
