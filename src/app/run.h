// The game in a window: `ace [--data DIR]`.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "core/result.h"
#include "vm/vm.h"

namespace tg {

// Where everything lives. The data directory holds the game (ACE.BIN, the scenes), the saves and
// 7thlevel.ini; the assets (fonts, soundfont) are next to the executable.
struct AppPaths {
  std::string data_dir;    // the game files
  std::string assets_dir;  // <exe dir>/assets
  std::string save_dir;    // data_dir + "/": fileio's module directory
  std::string ini_path;    // data_dir/7thlevel.ini
};

// data = `data_opt` or `exe_dir`; assets = exe_dir/assets. Errors name the missing path: no ACE.BIN
// (any case) in the data dir (unless !require_game: a --scene run), no
// assets/fonts/LiberationSans-Regular.ttf (unless !require_font: a --font run). Pure: the file
// system is only read.
Result<AppPaths> resolve_paths(const std::string& exe_dir, const std::optional<std::string>& data_opt,
                               bool require_game = true, bool require_font = true);

struct RunOptions {
  std::string exe_dir;  // where the executable is (assets and the default data dir)
  std::optional<std::string> data_dir;  // --data; empty: exe_dir
  std::optional<std::string> scene;  // instead of ACE.BIN
  std::optional<std::string> trace_file;
  std::string font_path;  // empty: <assets>/fonts/LiberationSans-Regular.ttf
  std::string soundfont_path;  // empty: find_soundfont()
  bool no_audio = false;  // the engine's silent clock only: no device is opened
  // --check-render: after every frame update, a full redraw into a second surface is compared
  // with it; the first mismatch of each scene goes to stderr ("check-render: mismatch in ...").
  bool check_render = false;
};

// The soundfont for songs: `option` (--soundfont) if not empty, else INI [audio] SoundFont, else
// <assets_dir>/soundfonts/TimGM6mb.sf2.
class IniFile;
std::string find_soundfont(const std::string& assets_dir, const std::string& option, IniFile& ini);

// The public usage text: only `ace [--data DIR]`.
std::string usage_text();

// [--data DIR], plus the developer options --scene FILE, --trace FILE, --font PATH,
// --soundfont PATH, --no-audio, --check-render (not in the usage text); false on anything else.
bool parse_run_args(const std::vector<std::string>& args, RunOptions& out);

// "<code>: <message> (resource #N offset 0xNNNN)", the code as 0x-prefixed hex.
std::string fatal_text(const FatalError& e);

class IPlatform;

// Opens a window and runs the game. Returns the process exit code.
int run_game(const RunOptions& opts);
// The same on a given platform (tests).
int run_game(IPlatform& platform, const RunOptions& opts);

}  // namespace tg
