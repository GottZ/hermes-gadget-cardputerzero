// The program's entry. The app is linked in twice (CMakeLists.txt): cz_run draws with the
// core's 5x7 font on 9 px lines, cz_run_wide with its 12x12 font for Chinese and Japanese on
// 13 px lines. The line pitch is a compile-time constant of the SDK's core, so one build
// cannot serve both without making every other language's screens sparser.
//
// cz_run starts first. Before it opens a device or takes the state lock it reads which
// language the screen is in (src/port/font_choice.hpp) and returns kOtherFont when that one
// needs the wide build. A language chosen while the app runs restarts the program (execv),
// and the choice is made again here.
#include "port/font_choice.hpp"

extern "C" int cz_run(int argc, char** argv);
extern "C" int cz_run_wide(int argc, char** argv);

int main(int argc, char** argv) {
  const int rc = cz_run(argc, argv);
  return rc == cz::kOtherFont ? cz_run_wide(argc, argv) : rc;
}
