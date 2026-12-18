/* settings.c — the baremetal tree's own SETTINGS screen as a program of its own.
 *
 * In the original PiTrex menu, SETTINGS is the menu calling its drawing library's settings
 * screen (v_SettingsGUI) and saving vectrexInterface.ini. A menu drawn with the uvmc2-sdk has
 * no such library inside, and its SETTINGS is the SDK's calibration. But the baremetal tree's
 * programs (the arcade emulators, the Vectrex ones) still draw with that library and read
 * that file, and inside a game its settings are not saved. So this is that same screen, built
 * with that library, to be started from the menu like any program: it saves, and goes back.
 *
 * Built with the baremetal tree's own rules and libraries (Makefile).
 */
#include <vectrex/vectrexInterface.h>

int main(int argc, char **argv)
{
  vectrexinit(1);
  v_init();
  v_SettingsGUI(1);      /* its own frames; returns when the screen is left */
  v_saveIni();
  returnToPiTrex();
  for (;;) v_WaitRecal();
  return 0;
}
