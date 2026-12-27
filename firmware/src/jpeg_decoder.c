// The library's JPEG decoder without its own dithering: that one changes brightness only and also
// speckles pure black. jpegWrite in cast_host.cpp dithers each colour instead.
#include <lgfx/utility/lgfx_tjpgd.h>
#undef JD_BAYER
#define JD_BAYER 0
#define lgfx_jd_prepare cast_jd_prepare
#define lgfx_jd_decomp cast_jd_decomp
#include <lgfx/utility/lgfx_tjpgd.c>
