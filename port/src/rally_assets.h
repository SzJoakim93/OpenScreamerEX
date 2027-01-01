#ifndef OS_RALLY_ASSETS_H
#define OS_RALLY_ASSETS_H

#include <stdint.h>

typedef struct {
    int ox, oy, w, h;
    uint32_t *pixels; /* RGBA32 (R in low byte, A in high byte), alpha 0 = transparent */
} rally_picture;

typedef struct {
    int count;
    rally_picture *sprite;
} rally_sprites;

typedef struct {
    int rows, first, count, widest;
    int32_t *glyph_w;
    int32_t *glyph_off;
} rally_font_face;

typedef struct {
    int count;
    rally_font_face *face;
    uint32_t pal[256];
    uint8_t *pixels;
    uint32_t pixel_bytes;
} rally_fonts;

int rally_assets_bkk(const char *path, rally_picture *out);
int rally_assets_spr(const char *path, rally_sprites *out);
int rally_assets_fnt(const char *path, rally_fonts *out);

void rally_blit(uint32_t *canvas, int cw, int ch, const rally_picture *pic, int x, int y);
void rally_blit_scaled(uint32_t *canvas, int cw, int ch, const rally_picture *pic,
                       int dx, int dy, int dw, int dh);
void rally_blit_tint(uint32_t *canvas, int cw, int ch, const rally_picture *pic,
                     int x, int y, uint8_t r, uint8_t g, uint8_t b, uint8_t alpha);

int rally_font_width(const rally_fonts *f, int face, const char *s, int space);
int rally_font_draw(uint32_t *canvas, int cw, int ch, const rally_fonts *f,
                    int face, int x, int y, const char *s, int ramp, int space);
int rally_font_draw_centred(uint32_t *canvas, int cw, int ch, const rally_fonts *f,
                            int face, int y, const char *s, int ramp, int space);

#endif
