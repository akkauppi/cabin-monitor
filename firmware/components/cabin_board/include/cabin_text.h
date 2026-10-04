#pragma once
#include <stdbool.h>
typedef void (*cabin_pixel_fn)(int x, int y);
/* Printable ASCII plus Finnish/Swedish letters, 1–24 Unicode characters. */
bool cabin_name_valid(const char *text);
unsigned cabin_text_length(const char *text);
/* Original 5x7 glyphs, two extra rows for Ä/Ö/Å, clipped by pixel callback. */
void cabin_text_draw(int x,int y,const char *text,int scale,cabin_pixel_fn pixel);
