// Vendored audio library implementation, isolated in a single translation unit.
// miniaudio's implementation is very large and slow to compile, so it lives alone
// here - incremental builds of the rest of the client never pay for it.
//
// Decoder coverage: miniaudio ships its own WAV / FLAC / MP3 decoders. Ogg Vorbis is
// NOT built into miniaudio; it is decoded by stb_vorbis, which is compiled as its own
// C translation unit (external/stb/include/stb/stb_vorbis.c, added in client.vcxproj)
// and reached from C++ through an extern "C" declaration at the decode call site.
//
// This mirrors the "one implementation TU" convention of tools/assetc/stb_implementation.cpp.
// Warnings for this file are relaxed per-file in client.vcxproj, never with in-source
// pragmas (.claude/docs/coding_standards.md).

#define MINIAUDIO_IMPLEMENTATION
#include <miniaudio.h>
