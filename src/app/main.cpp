#include <cstdio>
#include <string>
#include <vector>

#include "app/run.h"
#include "platform/platform.h"

// `ace [--data DIR]`: the game, started from its directory (the default data directory is the
// executable's). Developer options (--trace, --scene, --font, --soundfont, --no-audio) are accepted
// but not listed.
int main(int argc, char** argv) {
  tg::RunOptions opts;
  int rc = 2;
  if (tg::parse_run_args(std::vector<std::string>(argv + 1, argv + argc), opts)) {
    opts.exe_dir = tg::executable_dir();
    rc = tg::run_game(opts);
  } else {
    std::fputs(tg::usage_text().c_str(), stderr);
  }
  return rc;
}
