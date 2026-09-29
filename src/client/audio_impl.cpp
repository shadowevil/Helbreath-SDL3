// miniaudio's large implementation, alone in one translation unit so incremental builds never pay for it.
// Ogg Vorbis is stb_vorbis's (its own C TU); warnings are relaxed per-file in client.vcxproj, never pragmas.

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
