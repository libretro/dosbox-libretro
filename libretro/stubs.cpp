/* What DOSBox-X's host code calls on platforms where the libretro build
 * leaves its implementation out (serial ports outside Linux, the Linux
 * keyboard layout on Android, the macOS menu/window glue). Weak, so a
 * real one wins. Not built for Windows (weak symbols there are unreliable;
 * the Windows code is complete). */
#include "../src/hardware/serialport/libserial.h"

#define WEAK __attribute__((weak))

WEAK bool SERIAL_open(const char *, COMPORT *) { return false; }
WEAK void SERIAL_close(COMPORT) {}
WEAK bool SERIAL_sendchar(COMPORT, char) { return false; }
WEAK bool SERIAL_setCommParameters(COMPORT, int, char, int, int) { return false; }

WEAK unsigned int Linux_GetKeyboardLayout(void) { return 0; /* DKM_US */ }

WEAK bool has_touch_bar_support = false;
WEAK unsigned int min_sdldraw_menu_width = 500;
WEAK unsigned int min_sdldraw_menu_height = 300;
extern "C" WEAK void sdl1_hax_macosx_highdpi_set_enable(const bool) {}
extern "C" WEAK void sdl1_hax_set_topmost(unsigned char) {}
