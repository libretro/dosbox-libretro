/* Windows: what DOSBox-X's host code takes from the parts of SDL 1.x's
 * Win32 video driver and from the microphone input, which the libretro
 * build leaves out (no window, no menu, no host microphone). */
#include <stddef.h>
#include <windows.h>

extern "C" {
unsigned int SDL1_hax_inhibit_WM_PAINT = 0;
unsigned char SDL1_hax_RemoveMinimize = 0;
int sysevents_mouse_pressed = 0;
void (*SDL1_hax_INITMENU_cb)() = NULL;
void SDL1_hax_SetMenu(HMENU) {}
void sdl1_hax_set_topmost(unsigned char) {}
unsigned char SDL1_hax_hasLayoutChanged(void) { return 0; }
void SDL1_hax_ackLayoutChanged(void) {}
void StopParentWindow(void) {}
}

bool MIC_Initialize() { return false; }
void MIC_Shutdown() {}
bool MIC_IsAvailable() { return false; }
void MIC_GenerateInput(unsigned char *buffer, size_t bytes, unsigned int,
                       bool, bool signed16bit)
{
    /* silence */
    for (size_t i = 0; i < bytes; i++)
        buffer[i] = signed16bit ? 0 : 0x80;
}
unsigned char MIC_GetDirectADCSample() { return 0x80; }
