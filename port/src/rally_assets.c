#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "port.h"
#include "rally_assets.h"

static uint32_t rgb565(uint16_t value)
{
    const uint32_t r = ((value >> 11) << 3) | (value >> 13);
    const uint32_t g = (((value >> 5) & 63) << 2) | ((value >> 9) & 3);
    const uint32_t b = ((value & 31) << 3) | ((value >> 2) & 7);
    return r | (g << 8) | (b << 16) | (255u << 24);
}

static uint32_t u32le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t u16le(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static int read_file(const char *path, uint8_t **bytes, size_t *size)
{
    FILE *f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    long n = ftell(f);
    if (n < 0 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return 0; }
    uint8_t *p = malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) {
        free(p);
        fclose(f);
        return 0;
    }
    fclose(f);
    *bytes = p;
    *size = (size_t)n;
    return 1;
}

int rally_assets_bkk(const char *path, rally_picture *out)
{
    uint8_t *data = NULL;
    size_t size = 0;
    if (!read_file(path, &data, &size)) { free(data); return 0; }
    /* VK56 header: 4-byte magic, pal_count, width, height, pixel_bytes, reserved (24 bytes),
       followed by 256 x uint16 RGB565 palette (512 bytes), then 8-bit indexed pixels. */
    if (size < 536 || memcmp(data, "VK56", 4) != 0) {
        free(data);
        return 0;
    }
    const uint32_t palette_count = u32le(data + 4);
    const uint32_t width = u32le(data + 8);
    const uint32_t height = u32le(data + 12);
    const uint32_t pixel_bytes = u32le(data + 16);
    const size_t avail = size - 536;
    if (palette_count != 256 || width == 0 || height == 0 ||
        (size_t)width * height > avail || pixel_bytes > avail) {
        free(data);
        return 0;
    }
    uint32_t *rgba = os_keep_calloc((size_t)width * height, sizeof *rgba);
    if (!rgba) { free(data); return 0; }
    const uint8_t *pal = data + 24;
    const uint8_t *src = data + 536;
    uint32_t lut[256];
    for (int i = 0; i < 256; i++)
        lut[i] = rgb565(u16le(pal + i * 2));
    const size_t total = (size_t)width * height;
    for (size_t i = 0; i < total; i++)
        rgba[i] = lut[src[i]];
    out->ox = out->oy = 0;
    out->w = (int)width;
    out->h = (int)height;
    out->pixels = rgba;
    free(data);
    return 1;
}

int rally_assets_spr(const char *path, rally_sprites *out)
{
    uint8_t *data = NULL;
    size_t size = 0;
    if (!read_file(path, &data, &size) || size < 12) {
        free(data);
        return 0;
    }
    const uint32_t count = u32le(data);
    const uint32_t palettes = u32le(data + 4);
    const uint32_t pixel_bytes = u32le(data + 8);
    /* 65K SPR: 24-byte records, palettes (512 bytes each), then indexed pixels. */
    const size_t records = 12 + (size_t)count * 24;
    const size_t palette_bytes = (size_t)palettes * 512;
    if (count > 1024 || palettes > 1024 || records > size ||
        palette_bytes > size - records ||
        pixel_bytes > size - records - palette_bytes) {
        free(data);
        return 0;
    }
    rally_picture *sprites = os_keep_calloc(count, sizeof *sprites);
    if (!sprites) { free(data); return 0; }
    const uint8_t *pal = data + records;
    const uint8_t *pixels = pal + palette_bytes;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *r = data + 12 + (size_t)i * 24;
        const int32_t ox = (int32_t)u32le(r);
        const int32_t oy = (int32_t)u32le(r + 4);
        const uint32_t w = u32le(r + 8);
        const uint32_t h = u32le(r + 12);
        const uint32_t at = u32le(r + 16);
        const uint32_t palette = u32le(r + 20);
        if (w > 4096 || h > 4096 || (size_t)w * h > pixel_bytes ||
            at > pixel_bytes || (size_t)w * h > pixel_bytes - at ||
            palette >= palettes) {
            free(data);
            return 0;
        }
        uint32_t *rgba = os_keep_calloc((size_t)w * h, sizeof *rgba);
        if (!rgba) { free(data); return 0; }
        const uint8_t *p = pal + (size_t)palette * 512;
        uint32_t lut[256];
        lut[0] = 0;
        for (int c = 1; c < 256; c++)
            lut[c] = rgb565(u16le(p + c * 2));
        const uint32_t total = w * h;
        for (uint32_t k = 0; k < total; k++)
            rgba[k] = lut[pixels[at + k]];
        sprites[i].ox = ox;
        sprites[i].oy = oy;
        sprites[i].w = (int)w;
        sprites[i].h = (int)h;
        sprites[i].pixels = rgba;
    }
    out->count = (int)count;
    out->sprite = sprites;
    free(data);
    return 1;
}

int rally_assets_fnt(const char *path, rally_fonts *out)
{
    uint8_t *data = NULL;
    size_t size = 0;
    if (!read_file(path, &data, &size) || size < 16) {
        free(data);
        return 0;
    }
    const int n = data[0];
    if (n <= 0 || n > 16 || size < 1 + (size_t)n * 32) {
        free(data);
        return 0;
    }
    rally_font_face *faces = os_keep_calloc((size_t)n, sizeof *faces);
    if (!faces) { free(data); return 0; }
    size_t pos = 1;
    for (int i = 0; i < n; i++) {
        faces[i].rows = (int32_t)u32le(data + pos);
        faces[i].first = (int32_t)u32le(data + pos + 4);
        faces[i].count = (int32_t)u32le(data + pos + 8);
        if (faces[i].rows <= 0 || faces[i].rows > 128 ||
            faces[i].count <= 0 || faces[i].count > 512) {
            free(data);
            return 0;
        }
        pos += 32;
    }
    for (int i = 0; i < n; i++) {
        const int c = faces[i].count;
        if (pos + (size_t)c * 8 > size) { free(data); return 0; }
        faces[i].glyph_w = os_keep_calloc((size_t)c, sizeof(int32_t));
        faces[i].glyph_off = os_keep_calloc((size_t)c, sizeof(int32_t));
        if (!faces[i].glyph_w || !faces[i].glyph_off) { free(data); return 0; }
        int widest = 1;
        for (int k = 0; k < c; k++) {
            faces[i].glyph_w[k] = (int32_t)u32le(data + pos + (size_t)k * 8);
            faces[i].glyph_off[k] = (int32_t)u32le(data + pos + (size_t)k * 8 + 4);
            if (faces[i].glyph_w[k] > widest) widest = faces[i].glyph_w[k];
        }
        faces[i].widest = widest;
        pos += (size_t)c * 8;
    }
    if (pos + 4 > size) { free(data); return 0; }
    const uint32_t px_bytes = u32le(data + pos);
    pos += 4;
    if (pos + px_bytes > size) { free(data); return 0; }
    const int has_pal = (pos + 512 + px_bytes <= size);
    if (has_pal) {
        for (int i = 0; i < 256; i++)
            out->pal[i] = rgb565(u16le(data + pos + i * 2));
        pos += 512;
    } else {
        for (int r = 0; r < 16; r++)
            for (int c = 0; c < 16; c++) {
                const uint32_t v = (uint32_t)(c * 17);
                out->pal[r * 16 + c] = v | (v << 8) | (v << 16) | (255u << 24);
            }
    }
    uint8_t *px = os_keep_calloc(px_bytes, 1);
    if (!px) { free(data); return 0; }
    memcpy(px, data + pos, px_bytes);
    out->count = n;
    out->face = faces;
    out->pixels = px;
    out->pixel_bytes = px_bytes;
    free(data);
    return 1;
}

void rally_blit(uint32_t *canvas, int cw, int ch, const rally_picture *pic, int x, int y)
{
    if (!canvas || !pic || !pic->pixels) return;
    const int x0 = x + pic->ox;
    const int y0 = y + pic->oy;
    const int r0 = y0 < 0 ? -y0 : 0;
    const int r1 = y0 + pic->h > ch ? ch - y0 : pic->h;
    const int c0 = x0 < 0 ? -x0 : 0;
    const int c1 = x0 + pic->w > cw ? cw - x0 : pic->w;
    for (int r = r0; r < r1; r++) {
        uint32_t *dst = canvas + (size_t)(y0 + r) * cw + x0;
        const uint32_t *src = pic->pixels + (size_t)r * pic->w;
        for (int c = c0; c < c1; c++) {
            const uint32_t p = src[c];
            if (p >> 24) dst[c] = p;
        }
    }
}

void rally_blit_scaled(uint32_t *canvas, int cw, int ch, const rally_picture *pic,
                       int dx, int dy, int dw, int dh)
{
    if (!canvas || !pic || !pic->pixels || dw <= 0 || dh <= 0) return;
    for (int r = 0; r < dh; r++) {
        const int yy = dy + r;
        if (yy < 0 || yy >= ch) continue;
        const int sr = r * pic->h / dh;
        uint32_t *dst = canvas + (size_t)yy * cw;
        const uint32_t *src = pic->pixels + (size_t)sr * pic->w;
        for (int c = 0; c < dw; c++) {
            const int xx = dx + c;
            if (xx < 0 || xx >= cw) continue;
            const uint32_t p = src[c * pic->w / dw];
            if (p >> 24) dst[xx] = p;
        }
    }
}

void rally_blit_tint(uint32_t *canvas, int cw, int ch, const rally_picture *pic,
                     int x, int y, uint8_t tr, uint8_t tg, uint8_t tb, uint8_t alpha)
{
    if (!canvas || !pic || !pic->pixels) return;
    const int x0 = x + pic->ox;
    const int y0 = y + pic->oy;
    const int r0 = y0 < 0 ? -y0 : 0;
    const int r1 = y0 + pic->h > ch ? ch - y0 : pic->h;
    const int c0 = x0 < 0 ? -x0 : 0;
    const int c1 = x0 + pic->w > cw ? cw - x0 : pic->w;
    for (int r = r0; r < r1; r++) {
        uint32_t *dst = canvas + (size_t)(y0 + r) * cw + x0;
        const uint32_t *src = pic->pixels + (size_t)r * pic->w;
        for (int c = c0; c < c1; c++) {
            const uint32_t p = src[c];
            if (!(p >> 24)) continue;
            uint32_t sr = ((p & 255u) * tr) >> 8;
            uint32_t sg = (((p >> 8) & 255u) * tg) >> 8;
            uint32_t sb = (((p >> 16) & 255u) * tb) >> 8;
            if (alpha < 255) {
                const uint32_t d = dst[c];
                const uint32_t ia = 255u - alpha;
                sr = (sr * alpha + (d & 255u) * ia) >> 8;
                sg = (sg * alpha + ((d >> 8) & 255u) * ia) >> 8;
                sb = (sb * alpha + ((d >> 16) & 255u) * ia) >> 8;
            }
            dst[c] = sr | (sg << 8) | (sb << 16) | (255u << 24);
        }
    }
}

static int rally_font_render(uint32_t *canvas, int cw, int ch, const rally_fonts *f,
                             int face, int x, int y, const char *s, int ramp, int space, int draw)
{
    if (!f || !s || face < 0 || face >= f->count) return 0;
    const rally_font_face *ft = &f->face[face];
    const int base = (ramp & 15) * 16;
    int cx = x;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        const int ch_code = *p;
        if (ch_code < ft->first || ch_code >= ft->first + ft->count) continue;
        const int idx = ch_code - ft->first;
        const int gw = ft->glyph_w[idx];
        const int goff = ft->glyph_off[idx];
        if (draw && canvas && goff >= 0) {
            const int bw = (gw + 1) / 2;
            const size_t need = (size_t)ft->rows * bw;
            if ((uint32_t)goff + need <= f->pixel_bytes) {
                const uint8_t *src = f->pixels + goff;
                for (int r = 0; r < ft->rows; r++) {
                    const int yy = y + r;
                    if (yy < 0 || yy >= ch) continue;
                    uint32_t *dst = canvas + (size_t)yy * cw;
                    for (int c = 0; c < gw; c++) {
                        const int xx = cx + c;
                        if (xx < 0 || xx >= cw) continue;
                        const uint8_t byte = src[r * bw + c / 2];
                        const int shade = (c & 1) ? (byte & 15) : (byte >> 4);
                        if (shade) dst[xx] = f->pal[base + shade];
                    }
                }
            }
        }
        cx += gw + space;
    }
    return cx - x;
}

int rally_font_width(const rally_fonts *f, int face, const char *s, int space)
{
    return rally_font_render(NULL, 0, 0, f, face, 0, 0, s, 0, space, 0);
}

int rally_font_draw(uint32_t *canvas, int cw, int ch, const rally_fonts *f,
                    int face, int x, int y, const char *s, int ramp, int space)
{
    return rally_font_render(canvas, cw, ch, f, face, x, y, s, ramp, space, 1);
}

int rally_font_draw_centred(uint32_t *canvas, int cw, int ch, const rally_fonts *f,
                            int face, int y, const char *s, int ramp, int space)
{
    const int w = rally_font_width(f, face, s, space);
    return rally_font_render(canvas, cw, ch, f, face, (cw - w) / 2, y, s, ramp, space, 1);
}
