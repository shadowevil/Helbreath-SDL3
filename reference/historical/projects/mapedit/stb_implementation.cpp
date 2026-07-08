// The editor's single stb_image implementation translation unit (used to decode tiles.pak's
// PNG sheets). Relaxed warnings and _CRT_SECURE_NO_WARNINGS are set per-file in the vcxproj,
// never via in-source pragmas (coding standards). The shared library compiles its own stb
// copy with internal linkage, so these symbols never collide when shared is linked in.
#define STB_IMAGE_IMPLEMENTATION
#include <stb/stb_image.h>
