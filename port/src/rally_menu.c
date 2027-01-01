#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "controls.h"
#include "port.h"
#include "rally_assets.h"
#include "rally_menu.h"

enum {
    CW = 640, CH = 400,
    CAR_COUNT = 5,
    TRACK_COUNT = 7,
    NAME_LENGTH = 12,
    TABLE_COLS = 7,
    TABLE_ROWS = 4,
    KEY_COUNT = 26,
    DEL_CELL = 26,
    ENTER_CELL = 27
};

enum page { NAME, MAIN, GARAGE, TRACKS, LEAGUES, REPORT };
enum mode { ARCADE, CHAMPIONSHIP };
enum scene_id { SCENE_NONE = 0, SCENE_LETTERS, SCENE_CAROUSEL, SCENE_GARAGE, SCENE_TROPHY };

static const char profile[] = "openscreamer.rallyname";

/* Track selection order matches Screamer Rally (table at 1231fc: 2,3,4,5,1,0,6 -> 1-based MAP). */
static const struct {
    int map;
    const char *name;
    int small_on, small_off, big_badge, preview, info_panel;
} track_info[TRACK_COUNT] = {
    { 3, "RALLY CHINA",   64, 71, 53, 79, 87 },
    { 4, "RALLY CANADA",  65, 72, 54, 80, 88 },
    { 5, "RALLY ITALY",   66, 73, 55, 81, 89 },
    { 6, "RALLY ARIZONA", 67, 74, 56, 82, 90 },
    { 2, "RALLY SWEDEN",  68, 75, 57, 83, 91 },
    { 1, "RALLY WALES",   69, 76, 58, 84, 92 },
    { 7, "RALLY STADIUM", 70, 77, 59, 85, 93 }
};

static const struct {
    const char *name;
    int first_idx, count;
    int maps[7];
    const char *desc;
} leagues[] = {
    { "LEAGUE 1", 0, 2, { 1, 2 },                "WALES - SWEDEN" },
    { "LEAGUE 2", 1, 2, { 3, 4 },                "CHINA - CANADA" },
    { "LEAGUE 3", 2, 2, { 5, 6 },                "ITALY - ARIZONA" },
    { "LEAGUE 4", 3, 7, { 1, 2, 3, 4, 5, 6, 7 }, "ALL 7 STAGES" }
};
enum { LEAGUE_COUNT = (int)(sizeof leagues / sizeof leagues[0]) };

static const char *const car_names[CAR_COUNT] = {
    "MOTRAIL", "SKENDELL", "KINO", "SONELL", "SHIELD"
};

static const char *const main_obj_files[4] = {
    "build/dec/LOGO1/A1OBJ.3DX",  /* Arcade cabinet */
    "build/dec/LOGO1/A2OBJ.3DX",  /* Championship trophy */
    "build/dec/LOGO1/A3OBJ.3DX",  /* Driver Name stopwatch */
    "build/dec/LOGO1/A5OBJ.3DX"   /* Exit wrench */
};

static const int league_points[4] = { 5, 3, 2, 1 };

typedef struct {
    enum page page;
    enum mode mode;
    char name[NAME_LENGTH + 1], draft[NAME_LENGTH + 1];
    int main_item, car, track_sel, league, stage;
    int column, row, active, save_error;
    int points[CAR_COUNT], entrants[CAR_COUNT];
    /* 2D assets (kept across races via os_keep_calloc) */
    rally_picture bg_logo, bg_main, bg_tracks, bg_leagues, bg_garage, bg_report;
    rally_sprites sprites;
    rally_fonts fonts;
    int assets_loaded, assets_ready;
    /* Animation state (not persisted across 3D scene reloads) */
    float carousel_angle;
    float car_angle;
    float time;
} menu_state;

/* Per-session 3D mesh handles (reloaded cleanly whenever scene changes). */
static struct {
    enum scene_id active;
    int ready;
    void *letters[28]; /* A..Z, DEL, ENTER */
    void *carousel[4]; /* A1OBJ, A2OBJ, A3OBJ, A5OBJ */
    void *cars[CAR_COUNT];
    void *trophy;
    int have_room;
} g_3d;

static uint32_t g_canvas[CW * CH];

static menu_state *menu(void)
{
    return os_slot(11);
}

static menu_state *menu_init(void)
{
    menu_state *m = os_keep_calloc(1, sizeof *m);
    if (!m) return NULL;
    os_slot_set(11, m);
    m->page = MAIN;
    m->track_sel = 0; /* Rally China (MAP3) */
    const char *car = getenv("OS_CAR");
    if (car && car[0] >= '0' && car[0] < '0' + CAR_COUNT && !car[1]) m->car = car[0] - '0';
    FILE *f = fopen(profile, "r");
    if (f) {
        char line[NAME_LENGTH + 3];
        if (fgets(line, sizeof line, f)) {
            const size_t n = strcspn(line, "\r\n");
            if (n <= NAME_LENGTH && n == strspn(line, "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789 "))
                memcpy(m->name, line, n);
        }
        fclose(f);
    }
    if (!m->name[0]) m->page = NAME;
    return m;
}

static void rally_assets_load(menu_state *m)
{
    if (m->assets_loaded) return;
    m->assets_loaded = 1;
    rally_assets_bkk("build/dec/GRAF2/LOGOH.BKK", &m->bg_logo);
    rally_assets_bkk("build/dec/GRAF2/BKG_5H.BKK", &m->bg_main);
    rally_assets_bkk("build/dec/GRAF2/BKG_4H.BKK", &m->bg_tracks);
    rally_assets_bkk("build/dec/GRAF2/BKG_2H.BKK", &m->bg_leagues);
    rally_assets_bkk("build/dec/GRAF2/BKG_1H.BKK", &m->bg_garage);
    rally_assets_bkk("build/dec/GRAF2/HISCOREH.BKK", &m->bg_report);
    rally_assets_spr("build/dec/GRAF2/MENUH.SPR", &m->sprites);
    rally_assets_fnt("build/dec/GRAF2/MENUH.FNT", &m->fonts);
    m->assets_ready = (m->sprites.count > 98 && m->fonts.count > 2);
}

static int save_name(const char *name)
{
    char path[1024], temp[1060];
    snprintf(path, sizeof path, "%s", os_path(profile));
    snprintf(temp, sizeof temp, "%s.tmp-%ld", path, (long)getpid());
    FILE *f = fopen(temp, "w");
    if (!f) return 0;
    int ok = fprintf(f, "%s\n", name) >= 0;
    if (fclose(f) != 0) ok = 0;
#ifdef _WIN32
    if (ok) ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    if (ok) ok = rename(temp, path) == 0;
#endif
    if (!ok) remove(temp);
    return ok;
}

static void edit_name(menu_state *m)
{
    memcpy(m->draft, m->name, sizeof m->draft);
    m->column = m->row = m->save_error = 0;
    m->page = NAME;
}

static void fill_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, int alpha)
{
    const int x0 = x < 0 ? 0 : x, y0 = y < 0 ? 0 : y;
    const int x1 = x + w > CW ? CW : x + w, y1 = y + h > CH ? CH : y + h;
    const int ia = 255 - alpha;
    for (int yy = y0; yy < y1; yy++) {
        uint32_t *row = g_canvas + (size_t)yy * CW;
        for (int xx = x0; xx < x1; xx++) {
            if (alpha >= 255) {
                row[xx] = (uint32_t)r | ((uint32_t)g << 8) | ((uint32_t)b << 16) | (255u << 24);
            } else {
                const uint32_t d = row[xx];
                const uint32_t nr = ((uint32_t)r * alpha + (d & 255u) * ia) >> 8;
                const uint32_t ng = ((uint32_t)g * alpha + ((d >> 8) & 255u) * ia) >> 8;
                const uint32_t nb = ((uint32_t)b * alpha + ((d >> 16) & 255u) * ia) >> 8;
                row[xx] = nr | (ng << 8) | (nb << 16) | (255u << 24);
            }
        }
    }
}

static void draw_border(int x, int y, int w, int h, int t, uint8_t r, uint8_t g, uint8_t b)
{
    fill_rect(x, y, w, t, r, g, b, 255);
    fill_rect(x, y + h - t, w, t, r, g, b, 255);
    fill_rect(x, y, t, h, r, g, b, 255);
    fill_rect(x + w - t, y, t, h, r, g, b, 255);
}

static void draw_bg(const rally_picture *pic)
{
    if (pic && pic->pixels && pic->w == CW && pic->h == CH) {
        memcpy(g_canvas, pic->pixels, (size_t)CW * CH * sizeof *g_canvas);
    } else if (pic && pic->pixels) {
        rally_blit_scaled(g_canvas, CW, CH, pic, 0, 0, CW, CH);
    } else {
        fill_rect(0, 0, CW, CH, 14, 22, 36, 255);
    }
}

static void draw_spr(const menu_state *m, int idx, int x, int y)
{
    if (idx < 0 || idx >= m->sprites.count) return;
    rally_blit(g_canvas, CW, CH, &m->sprites.sprite[idx], x, y);
}

static void draw_spr_centred(const menu_state *m, int idx, int y)
{
    if (idx < 0 || idx >= m->sprites.count) return;
    const rally_picture *sp = &m->sprites.sprite[idx];
    rally_blit(g_canvas, CW, CH, sp, (CW - sp->w) / 2 - sp->ox, y);
}

static void draw_text_centred(const menu_state *m, int face, int y, const char *s, int ramp)
{
    rally_font_draw_centred(g_canvas, CW, CH, &m->fonts, face, y, s, ramp, 1);
}

static void draw_text_tinted(const menu_state *m, int face, int x, int y, const char *s,
                             uint8_t tr, uint8_t tg, uint8_t tb)
{
    if (!s || face < 0 || face >= m->fonts.count) return;
    const rally_font_face *ft = &m->fonts.face[face];
    int cx = x;
    for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
        const int code = *p;
        if (code < ft->first || code >= ft->first + ft->count) continue;
        const int idx = code - ft->first;
        const int gw = ft->glyph_w[idx];
        const int goff = ft->glyph_off[idx];
        const int bw = (gw + 1) / 2;
        if (goff >= 0 && (uint32_t)goff + (size_t)ft->rows * bw <= m->fonts.pixel_bytes) {
            const uint8_t *src = m->fonts.pixels + goff;
            for (int r = 0; r < ft->rows; r++) {
                const int yy = y + r;
                if (yy < 0 || yy >= CH) continue;
                uint32_t *dst = g_canvas + (size_t)yy * CW;
                for (int c = 0; c < gw; c++) {
                    const int xx = cx + c;
                    if (xx < 0 || xx >= CW) continue;
                    const uint8_t byte = src[r * bw + c / 2];
                    const int shade = (c & 1) ? (byte & 15) : (byte >> 4);
                    if (!shade) continue;
                    const uint32_t col = m->fonts.pal[shade];
                    const uint32_t nr = ((col & 255u) * tr) >> 8;
                    const uint32_t ng = (((col >> 8) & 255u) * tg) >> 8;
                    const uint32_t nb = (((col >> 16) & 255u) * tb) >> 8;
                    dst[xx] = nr | (ng << 8) | (nb << 16) | (255u << 24);
                }
            }
        }
        cx += gw + 1;
    }
}

static void draw_text_tinted_centred(const menu_state *m, int face, int y, const char *s,
                                     uint8_t tr, uint8_t tg, uint8_t tb)
{
    const int w = rally_font_width(&m->fonts, face, s, 1);
    draw_text_tinted(m, face, (CW - w) / 2, y, s, tr, tg, tb);
}

/* ----------------------------------------------------------- 3D scene loader */
static void free_3d_meshes(void)
{
    for (int i = 0; i < 28; i++) { free(g_3d.letters[i]); g_3d.letters[i] = NULL; }
    for (int i = 0; i < 4; i++) { free(g_3d.carousel[i]); g_3d.carousel[i] = NULL; }
    for (int i = 0; i < CAR_COUNT; i++) { free(g_3d.cars[i]); g_3d.cars[i] = NULL; }
    free(g_3d.trophy); g_3d.trophy = NULL;
    g_3d.have_room = 0;
    g_3d.active = SCENE_NONE;
}

static void ensure_3d_scene(enum scene_id need)
{
    if (!g_3d.ready) {
        g_3d.ready = rm3d_begin();
        if (!g_3d.ready) return;
    }
    if (g_3d.active == need) return;
    free_3d_meshes();
    rm3d_reset();
    g_3d.active = need;

    if (need == SCENE_LETTERS) {
        rm3d_load_pal("build/dec/LOGO1/LOGO.COL");
        rm3d_load_mlb("build/dec/LOGO1/LOGO.MLB");
        char path[64];
        for (int i = 0; i < 26; i++) {
            snprintf(path, sizeof path, "build/dec/LOGO1/A%c.3DX", 'A' + i);
            g_3d.letters[i] = rm3d_load_mesh(path, 0);
        }
        g_3d.letters[DEL_CELL] = rm3d_load_mesh("build/dec/LOGO1/ADEL.3DX", 0);
        g_3d.letters[ENTER_CELL] = rm3d_load_mesh("build/dec/LOGO1/AENTER.3DX", 0);
    } else if (need == SCENE_CAROUSEL) {
        rm3d_load_pal("build/dec/LOGO1/LOGO2.COL");
        rm3d_load_mlb("build/dec/LOGO1/LOGO.MLB");
        for (int i = 0; i < 4; i++)
            g_3d.carousel[i] = rm3d_load_mesh(main_obj_files[i], 0);
    } else if (need == SCENE_TROPHY) {
        rm3d_load_pal("build/dec/LOGO1/LOGO2.COL");
        rm3d_load_mlb("build/dec/LOGO1/LOGO.MLB");
        g_3d.trophy = rm3d_load_mesh("build/dec/LOGO1/A2OBJ.3DX", 0);
    } else if (need == SCENE_GARAGE) {
        rm3d_load_mlb("build/dec/MENU11/MAP1.MLB");
        g_3d.have_room = rm3d_load_room("build/dec/MENU11", 1, "build/dec/MENU11/MAP1.COL");
        for (int i = 0; i < CAR_COUNT; i++) {
            char mlb[64], mdl[64];
            snprintf(mlb, sizeof mlb, "build/dec/CARS101/AUTO%d.MLB", i + 1);
            snprintf(mdl, sizeof mdl, "build/dec/CARS101/AUTO%d.3DX", i + 1);
            const int base = rm3d_add_mlb(mlb);
            if (base >= 0) g_3d.cars[i] = rm3d_load_mesh(mdl, base);
        }
    }
}

/* ----------------------------------------------------------- page renderers */
static void draw_name_page(const menu_state *m)
{
    draw_bg(&m->bg_logo);
    draw_spr_centred(m, 5, 8); /* Enter Your Name */

    /* Name entry bar */
    fill_rect(120, 66, 400, 38, 8, 16, 30, 210);
    draw_border(120, 66, 400, 38, 2, 240, 190, 60);
    char shown[NAME_LENGTH + 2];
    snprintf(shown, sizeof shown, "%s%s", m->draft, ((int)(m->time * 2.5f) & 1) ? "_" : "");
    if (m->draft[0] || ((int)(m->time * 2.5f) & 1))
        draw_text_centred(m, 4, 67, shown, 0);
    else
        draw_text_tinted_centred(m, 2, 74, "TYPE OR SELECT LETTERS", 160, 185, 210);

    /* Subtle dark backing panel behind the 3D letter table */
    fill_rect(42, 114, 556, 252, 6, 12, 24, 155);
    draw_border(42, 114, 556, 252, 1, 90, 130, 180);

    /* Render real 3D letters from LOGO1.DAT in a 7x4 table, and align the highlight
       box with the exact same perspective projection! */
    const int sel_cell = m->row * TABLE_COLS + m->column;
    const float cam_y = -5200.0f;
    const float focal_scale = 1.55f;
    const float focal = 256.0f * focal_scale;
    const float cell_wx = 820.0f;
    const float cell_wz = 660.0f;
    const float base_wz = -140.0f;

    /* Compute exact screen-space center of the selected letter's grid slot. */
    const float sel_wx = (float)(m->column - 3) * cell_wx;
    const float sel_wz = (float)(1.5f - m->row) * cell_wz + base_wz;
    const float proj_k = focal / (-cam_y);
    const int hx_c = 320 + (int)(sel_wx * proj_k);
    const int hy_c = 200 - (int)(sel_wz * proj_k);
    const int hw = 60, hh = 48;
    fill_rect(hx_c - hw / 2, hy_c - hh / 2, hw, hh, 210, 150, 20, 105);
    draw_border(hx_c - hw / 2, hy_c - hh / 2, hw, hh, 2, 255, 225, 85);

    ensure_3d_scene(SCENE_LETTERS);
    if (g_3d.ready) {
        rm3d_clear();
        rm3d_set_camera(0.0f, cam_y, 0.0f, (float)M_PI * 0.5f, 0.0f, 0.0f, focal_scale);
        for (int r = 0; r < TABLE_ROWS; r++) {
            for (int c = 0; c < TABLE_COLS; c++) {
                const int cell = r * TABLE_COLS + c;
                if (cell >= 28 || !g_3d.letters[cell]) continue;
                const int selected = (cell == sel_cell);
                const float wx = (float)(c - 3) * cell_wx;
                const float wz = (float)(1.5f - r) * cell_wz + base_wz;
                const float wy = selected ? -260.0f : 0.0f;
                const float yaw = selected ? 0.25f * sinf(m->time * 3.2f) : 0.0f;
                rm3d_draw_mesh(g_3d.letters[cell], wx, wy, wz, yaw, 0.0f, 0.0f, 0);
            }
        }
        rm3d_flush_to_rgba(g_canvas, CW, CH, 1);
    } else {
        const int cw = 72, ch = 56;
        const int gx0 = 68, gy0 = 128;
        /* Fallback text table if LOGO1.DAT is absent */
        for (int r = 0; r < TABLE_ROWS; r++) {
            for (int c = 0; c < TABLE_COLS; c++) {
                const int cell = r * TABLE_COLS + c;
                const char *lbl = cell == DEL_CELL ? "DEL" : cell == ENTER_CELL ? "OK" : (char[]){ (char)('A' + cell), 0 };
                const int selected = (cell == sel_cell);
                draw_text_tinted(m, 2, gx0 + c * cw + 14, gy0 + r * ch + 18, lbl,
                                 selected ? 255 : 220, selected ? 235 : 220, selected ? 100 : 220);
            }
        }
    }

    if (m->save_error)
        draw_text_tinted_centred(m, 2, 370, "COULD NOT SAVE NAME", 255, 110, 90);
    else
        draw_text_tinted_centred(m, 2, 372, "ARROWS MOVE   ENTER PICK   TAB SAVE", 200, 218, 240);
}

static void draw_main_page(menu_state *m)
{
    draw_bg(&m->bg_main);
    draw_spr_centred(m, 6, 8); /* Main Selection */

    /* Smoothly rotate the floating 3D carousel ring (no room!) */
    const float target = (float)m->main_item * ((float)M_PI * 0.5f);
    float diff = target - m->carousel_angle;
    while (diff > (float)M_PI) diff -= 2.0f * (float)M_PI;
    while (diff < -(float)M_PI) diff += 2.0f * (float)M_PI;
    m->carousel_angle += diff * 0.16f;

    ensure_3d_scene(SCENE_CAROUSEL);
    if (g_3d.ready) {
        rm3d_clear();
        rm3d_set_camera(0.0f, -3350.0f, 460.0f, (float)M_PI * 0.5f, -0.13f, 0.0f, 1.15f);
        for (int i = 0; i < 4; i++) {
            if (!g_3d.carousel[i]) continue;
            const float ring = (float)i * ((float)M_PI * 0.5f) - m->carousel_angle;
            const float rx = 1150.0f * sinf(ring);
            const float ry = -1150.0f * cosf(ring);
            const float bob = 45.0f * sinf(m->time * 2.1f + (float)i * 1.4f);
            const float spin = (i == m->main_item) ? m->time * 1.35f : m->time * 0.45f + (float)i;
            rm3d_draw_mesh(g_3d.carousel[i], rx, ry, bob + 200.0f, spin, 0.0f, 0.0f, 0);
        }
        rm3d_flush_to_rgba(g_canvas, CW, CH, 1);
    }

    /* Active item label sprite centered below the floating 3D objects */
    if (m->main_item == 0) draw_spr_centred(m, 0, 294);
    else if (m->main_item == 1) draw_spr_centred(m, 1, 294);
    else if (m->main_item == 2) {
        fill_rect(170, 294, 300, 42, 22, 32, 48, 220);
        draw_border(170, 294, 300, 42, 2, 220, 175, 55);
        draw_text_tinted_centred(m, 2, 304, "DRIVER NAME", 255, 210, 65);
    } else if (m->main_item == 3) draw_spr_centred(m, 22, 294);

    /* Left / right chevron sprites */
    draw_spr(m, 136, 118, 290);
    draw_spr(m, 137, CW - 118 - 26, 290);

    /* Driver name badge + hint */
    if (m->name[0]) {
        char tag[32];
        snprintf(tag, sizeof tag, "DRIVER: %s", m->name);
        draw_text_tinted_centred(m, 2, 346, tag, 235, 240, 250);
    }
    draw_text_tinted_centred(m, 2, 372, "LEFT/RIGHT SELECT   ENTER OK   ESC QUIT", 180, 200, 225);
}

static void draw_garage_page(menu_state *m)
{
    draw_bg(&m->bg_garage);

    ensure_3d_scene(SCENE_GARAGE);
    if (g_3d.ready) {
        rm3d_clear();
        /* Garage room from MENU11.DAT (cells 127..128 sit near the origin). */
        rm3d_set_camera(0.0f, -2250.0f, 650.0f, (float)M_PI * 0.5f, -0.20f, 0.0f, 1.02f);
        if (g_3d.have_room) rm3d_draw_room(127, 128);

        /* All 5 cars displayed in the room: selected car front-and-center spinning,
           the other 4 lined up behind in a semi-circle! */
        for (int i = 0; i < CAR_COUNT; i++) {
            if (!g_3d.cars[i]) continue;
            if (i == m->car) {
                rm3d_draw_mesh(g_3d.cars[i], 0.0f, -150.0f, 0.0f,
                               m->car_angle, 0.0f, 0.0f, -1);
            } else {
                const int slot = (i - m->car + CAR_COUNT) % CAR_COUNT - 1; /* 0..3 */
                static const float bx[4] = { -1650.0f, -680.0f, 680.0f, 1650.0f };
                static const float by[4] = {  1200.0f, 1750.0f, 1750.0f, 1200.0f };
                static const float ba[4] = {  0.55f,   0.25f,  -0.25f, -0.55f };
                rm3d_draw_mesh(g_3d.cars[i], bx[slot], by[slot], 0.0f,
                               (float)M_PI + ba[slot], 0.0f, 0.0f, -1);
            }
        }
        rm3d_flush_to_rgba(g_canvas, CW, CH, g_3d.have_room ? 0 : 1);
    }

    /* Dark bottom strip for thumbnails & spec plate */
    fill_rect(0, 268, CW, 132, 6, 10, 18, 175);
    draw_spr_centred(m, 7, 4); /* Car Selection */

    /* Spec plate for the active car (sprites 94..98) */
    draw_spr_centred(m, 94 + m->car, 274);

    /* 5 car thumbnails across the bottom */
    for (int i = 0; i < CAR_COUNT; i++) {
        const int x = 14 + i * 124;
        const int sel = (i == m->car);
        const int spr = (sel ? 42 : 47) + i;
        if (sel) {
            fill_rect(x - 4, 320, 124, 58, 200, 145, 25, 90);
            draw_border(x - 4, 320, 124, 58, 2, 255, 220, 75);
        }
        rally_blit_scaled(g_canvas, CW, CH, &m->sprites.sprite[spr], x, 324, 116, 50);
    }

    if (m->mode == CHAMPIONSHIP) {
        char sub[48];
        snprintf(sub, sizeof sub, "%s  -  %s", leagues[m->league].name, car_names[m->car]);
        draw_text_tinted_centred(m, 2, 378, sub, 240, 215, 110);
    } else {
        draw_text_tinted_centred(m, 2, 378, "LEFT/RIGHT CAR   ENTER OK   ESC BACK", 190, 208, 232);
    }
}

static void draw_tracks_page(const menu_state *m)
{
    draw_bg(&m->bg_tracks);
    draw_spr_centred(m, 10, 4); /* Track Selection */

    /* Vertical list of 7 rally badges on the left side of the screen */
    for (int i = 0; i < TRACK_COUNT; i++) {
        const int sel = (i == m->track_sel);
        const int x = sel ? 28 : 18;
        const int y = 66 + i * 44;
        const int spr = sel ? track_info[i].small_on : track_info[i].small_off;
        if (sel) draw_border(x - 3, y - 3, 156, 46, 2, 255, 220, 75);
        if (spr < m->sprites.count)
            rally_blit_scaled(g_canvas, CW, CH, &m->sprites.sprite[spr], x, y, 150, 40);
    }

    /* Right side (bigger side of screen): large preview picture + track info */
    const int sel = m->track_sel;
    fill_rect(206, 68, 412, 294, 8, 12, 22, 185);
    draw_border(206, 68, 412, 294, 2, 235, 185, 65);
    draw_spr(m, track_info[sel].preview, 224, 78);

    char sub[64];
    snprintf(sub, sizeof sub, "STAGE %d  -  %s", sel + 1, track_info[sel].name);
    const int sw = rally_font_width(&m->fonts, 2, sub, 1);
    draw_text_tinted(m, 2, 206 + (412 - sw) / 2, 330, sub, 255, 230, 120);

    draw_text_tinted_centred(m, 2, 374, "UP/DOWN TRACK   ENTER RACE   ESC BACK", 200, 218, 240);
}

static void draw_leagues_page(const menu_state *m)
{
    draw_bg(&m->bg_leagues);
    draw_spr_centred(m, 23, 6); /* League Selection */

    /* Vertical list of the 4 leagues on the left side */
    for (int i = 0; i < LEAGUE_COUNT; i++) {
        const int sel = (i == m->league);
        const int x = 44;
        const int y = 84 + i * 68;
        const int spr = (sel ? 28 : 32) + i;
        if (sel) {
            fill_rect(x - 10, y - 6, 304, 62, 16, 22, 36, 200);
            draw_border(x - 10, y - 6, 304, 62, 2, 255, 215, 70);
        } else {
            fill_rect(x - 10, y - 6, 304, 62, 8, 12, 20, 125);
        }
        draw_spr(m, spr, x, y);
        char info[48];
        snprintf(info, sizeof info, "%d STAGES", leagues[i].count);
        draw_text_tinted(m, 2, x + 152, y + 14, info, sel ? 255 : 190, sel ? 230 : 200, sel ? 110 : 215);
    }

    /* Right side: rotating 3D trophy + selected league details */
    fill_rect(368, 84, 246, 266, 8, 12, 22, 165);
    draw_border(368, 84, 246, 266, 2, 210, 165, 55);
    ensure_3d_scene(SCENE_TROPHY);
    if (g_3d.ready && g_3d.trophy) {
        rm3d_clear();
        rm3d_set_camera(0.0f, -2150.0f, 180.0f, (float)M_PI * 0.5f, -0.10f, 0.0f, 1.0f);
        rm3d_draw_mesh(g_3d.trophy, 1440.0f, 0.0f, 40.0f + 35.0f * sinf(m->time * 2.0f),
                       m->time * 1.15f, 0.0f, 0.0f, 0);
        rm3d_flush_to_rgba(g_canvas, CW, CH, 1);
    }
    draw_text_tinted(m, 2, 384, 294, leagues[m->league].name, 255, 225, 85);
    draw_text_tinted(m, 2, 384, 320, leagues[m->league].desc, 220, 232, 245);

    draw_text_tinted_centred(m, 2, 374, "UP/DOWN LEAGUE   ENTER GARAGE   ESC BACK", 200, 218, 240);
}

static void draw_report_page(const menu_state *m)
{
    draw_bg(&m->bg_report);
    draw_spr_centred(m, 12, 6); /* League Report */

    const int final = m->stage == leagues[m->league].count;
    char hdr[64];
    snprintf(hdr, sizeof hdr, "%s  -  STAGE %d OF %d", leagues[m->league].name,
             m->stage, leagues[m->league].count);
    draw_text_tinted_centred(m, 2, 68, hdr, 255, 225, 95);

    fill_rect(72, 102, 496, 238, 6, 12, 22, 220);
    draw_border(72, 102, 496, 238, 2, 210, 165, 55);

    int seen = 0, row = 0;
    for (;;) {
        int best = -1;
        for (int i = 0; i < CAR_COUNT; i++)
            if (m->entrants[i] && !(seen & (1 << i)) && (best < 0 || m->points[i] > m->points[best]))
                best = i;
        if (best < 0) break;
        const int y = 114 + row * 42;
        const int is_player = (best == m->car);
        const uint8_t cr = is_player ? 255 : 225;
        const uint8_t cg = is_player ? 245 : 230;
        const uint8_t cb = is_player ? 180 : 240;
        if (is_player) fill_rect(82, y, 476, 36, 185, 130, 20, 135);
        char pos[16], pts[16];
        snprintf(pos, sizeof pos, "%d.", row + 1);
        snprintf(pts, sizeof pts, "%2d %s", m->points[best], m->points[best] == 1 ? "PT" : "PTS");
        draw_text_tinted(m, 2, 98, y + 6, pos, cr, cg, cb);
        draw_text_tinted(m, 2, 138, y + 6, is_player ? (m->name[0] ? m->name : "DRIVER") : "CPU", cr, cg, cb);
        draw_text_tinted(m, 2, 316, y + 6, car_names[best], cr, cg, cb);
        draw_text_tinted(m, 2, 466, y + 6, pts, cr, cg, cb);
        seen |= 1 << best;
        row++;
    }

    draw_text_tinted_centred(m, 2, 366,
                             final ? "ENTER RETURN TO MENU" : "ENTER NEXT STAGE",
                             255, 225, 95);
}

static void draw_frame(menu_state *m)
{
    if (!m->assets_ready) {
        fill_rect(0, 0, CW, CH, 16, 25, 37, 255);
        return;
    }
    switch (m->page) {
    case NAME:    draw_name_page(m);    break;
    case MAIN:    draw_main_page(m);    break;
    case GARAGE:  draw_garage_page(m);  break;
    case TRACKS:  draw_tracks_page(m);  break;
    case LEAGUES: draw_leagues_page(m); break;
    case REPORT:  draw_report_page(m);  break;
    }
}

static void write_ppm_rgba(const char *path, const uint32_t *px, int w, int h)
{
    FILE *f = fopen(path, "wb");
    if (!f) return;
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        const uint8_t rgb[3] = {
            (uint8_t)(px[i] & 255u),
            (uint8_t)((px[i] >> 8) & 255u),
            (uint8_t)((px[i] >> 16) & 255u)
        };
        fwrite(rgb, 1, 3, f);
    }
    fclose(f);
}

/* ----------------------------------------------------------- input handling */
static int step(SDL_Keycode key, SDL_Keycode neg, SDL_Keycode pos)
{
    return (key == pos) - (key == neg);
}

static int wrap(int v, int d, int n)
{
    return (v + d + n) % n;
}

static void name_key(menu_state *m, SDL_Keycode key, int confirm)
{
    m->column = wrap(m->column, step(key, SDLK_LEFT, SDLK_RIGHT), TABLE_COLS);
    m->row = wrap(m->row, step(key, SDLK_UP, SDLK_DOWN), TABLE_ROWS);
    const int cell = m->row * TABLE_COLS + m->column;
    size_t n = strlen(m->draft);

    if (key == SDLK_TAB || (confirm && cell == ENTER_CELL)) {
        while (n && m->draft[n - 1] == ' ') m->draft[--n] = 0;
        if (!n) return;
        m->save_error = !save_name(m->draft);
        if (!m->save_error) {
            memcpy(m->name, m->draft, sizeof m->name);
            m->page = MAIN;
        }
    } else if (key == SDLK_BACKSPACE || (confirm && cell == DEL_CELL)) {
        if (n) m->draft[n - 1] = 0;
    } else if (n < NAME_LENGTH) {
        char c = 0;
        if (key >= SDLK_a && key <= SDLK_z) c = (char)('A' + (key - SDLK_a));
        else if (key >= SDLK_0 && key <= SDLK_9) c = (char)('0' + (key - SDLK_0));
        else if (key == SDLK_SPACE) c = ' ';
        else if (confirm && cell < KEY_COUNT) c = (char)('A' + cell);
        if (c && (n || c != ' ')) {
            m->draft[n] = c;
            m->draft[n + 1] = 0;
        }
    }
}

static int menu_key(menu_state *m, SDL_Keycode key)
{
    const int confirm = (key == SDLK_RETURN || key == SDLK_KP_ENTER ||
                         (key == SDLK_SPACE && m->page != NAME));
    if (key == SDLK_ESCAPE) {
        switch (m->page) {
        case MAIN:    return -1;
        case TRACKS:  m->page = GARAGE; break;
        case GARAGE:  m->page = (m->mode == ARCADE) ? MAIN : LEAGUES; break;
        case NAME:    if (m->name[0]) m->page = MAIN; else return -1; break;
        default:      m->page = MAIN; break;
        }
        return 0;
    }
    const int vert = step(key, SDLK_UP, SDLK_DOWN);
    const int horiz = step(key, SDLK_LEFT, SDLK_RIGHT);
    switch (m->page) {
    case NAME:
        name_key(m, key, confirm);
        break;
    case MAIN:
        m->main_item = wrap(m->main_item, horiz ? horiz : vert, 4);
        if (confirm) {
            switch (m->main_item) {
            case 0: m->mode = ARCADE; m->page = GARAGE; break;
            case 1: m->mode = CHAMPIONSHIP; m->page = LEAGUES; break;
            case 2: edit_name(m); break;
            case 3: return -1;
            }
        }
        break;
    case GARAGE:
        m->car = wrap(m->car, horiz, CAR_COUNT);
        if (confirm) {
            if (m->mode == ARCADE) m->page = TRACKS;
            else {
                m->stage = 0;
                memset(m->points, 0, sizeof m->points);
                memset(m->entrants, 0, sizeof m->entrants);
                return leagues[m->league].maps[0];
            }
        }
        break;
    case TRACKS:
        m->track_sel = wrap(m->track_sel, vert, TRACK_COUNT);
        if (confirm) return track_info[m->track_sel].map;
        break;
    case LEAGUES:
        m->league = wrap(m->league, vert, LEAGUE_COUNT);
        if (confirm) m->page = GARAGE;
        break;
    case REPORT:
        if (confirm) {
            if (m->stage < leagues[m->league].count)
                return leagues[m->league].maps[m->stage];
            m->page = MAIN;
        }
        break;
    }
    return 0;
}

static void apply_test_env(menu_state *m)
{
    const char *pg = getenv("OS_RALLY_PAGE");
    if (pg) {
        if (!strcmp(pg, "name"))         edit_name(m);
        else if (!strcmp(pg, "main"))    m->page = MAIN;
        else if (!strcmp(pg, "garage"))  { m->mode = ARCADE; m->page = GARAGE; }
        else if (!strcmp(pg, "tracks"))  { m->mode = ARCADE; m->page = TRACKS; }
        else if (!strcmp(pg, "leagues")) { m->mode = CHAMPIONSHIP; m->page = LEAGUES; }
        else if (!strcmp(pg, "report")) {
            m->mode = CHAMPIONSHIP; m->stage = 1;
            m->points[0] = 5; m->points[1] = 3; m->points[2] = 2; m->points[3] = 1;
            m->entrants[0] = m->entrants[1] = m->entrants[2] = m->entrants[3] = 1;
            m->page = REPORT;
        }
    }
    if (getenv("OS_RALLY_CAR"))    m->car = wrap(atoi(getenv("OS_RALLY_CAR")), 0, CAR_COUNT);
    if (getenv("OS_RALLY_TRACK"))  m->track_sel = wrap(atoi(getenv("OS_RALLY_TRACK")), 0, TRACK_COUNT);
    if (getenv("OS_RALLY_LEAGUE")) m->league = wrap(atoi(getenv("OS_RALLY_LEAGUE")), 0, LEAGUE_COUNT);
}

static SDL_Keycode key_from_char(char c)
{
    switch (c) {
    case 'U': return SDLK_UP;
    case 'D': return SDLK_DOWN;
    case 'L': return SDLK_LEFT;
    case 'R': return SDLK_RIGHT;
    case 'E': return SDLK_RETURN;
    case 'X': return SDLK_ESCAPE;
    case 'T': return SDLK_TAB;
    default:  return SDLK_UNKNOWN;
    }
}

int rally_menu_run(SDL_Renderer *renderer)
{
    menu_state *m = menu();
    if (!m) m = menu_init();
    if (!renderer || !m) return 0;

    rally_assets_load(m);
    apply_test_env(m);

    g_3d.active = SCENE_NONE;
    g_3d.ready = 0;

    SDL_Texture *tex = SDL_CreateTexture(renderer, SDL_PIXELFORMAT_RGBA32,
                                         SDL_TEXTUREACCESS_STREAMING, CW, CH);
    if (!tex) return 0;
    SDL_RenderSetLogicalSize(renderer, CW, CH);

    const char *mshot = getenv("OS_RALLY_MSHOT");
    const char *mkeys = getenv("OS_RALLY_MKEYS");
    int shot_at = 0;
    char shot_file[256] = "";
    if (mshot) sscanf(mshot, "%d,%255s", &shot_at, shot_file);

    controls_menu_mode(1);
    controls_start_back(SDLK_RETURN, SDLK_ESCAPE);
    const Uint32 started = SDL_GetTicks();
    int frame = 0;
    m->carousel_angle = (float)m->main_item * ((float)M_PI * 0.5f);

    for (;;) {
        frame++;
        if (mkeys) {
            const char *p = mkeys;
            while (p && *p) {
                int at = 0; char kc = 0;
                if (sscanf(p, "%d:%c", &at, &kc) == 2 && at == frame) {
                    const SDL_Keycode k = key_from_char(kc);
                    if (k != SDLK_UNKNOWN) {
                        const int next = menu_key(m, k);
                        if (next < 0) { SDL_DestroyTexture(tex); return 0; }
                        if (next > 0) { m->active = 1; SDL_DestroyTexture(tex); return next; }
                    }
                }
                p = strchr(p, ',');
                if (p) p++;
            }
        }
        SDL_Event event;
        while (controls_poll(&event)) {
            if (event.type == SDL_QUIT ||
                (event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_CLOSE)) {
                SDL_DestroyTexture(tex);
                return 0;
            }
            if (event.type != SDL_KEYDOWN) continue;
            const SDL_Keycode key = event.key.keysym.sym;
            if (event.key.repeat && (key == SDLK_RETURN || key == SDLK_KP_ENTER ||
                                     key == SDLK_ESCAPE || key == SDLK_TAB ||
                                     (key == SDLK_SPACE && m->page != NAME))) continue;
            const int next = menu_key(m, key);
            if (next < 0) { SDL_DestroyTexture(tex); return 0; }
            if (next > 0) { m->active = 1; SDL_DestroyTexture(tex); return next; }
        }

        const float now = mshot ? (float)frame / 30.0f : (SDL_GetTicks() - started) / 1000.0f;
        const float dt = now > m->time ? now - m->time : 1.0f / 60.0f;
        m->time = now;
        m->car_angle += dt * 0.65f;

        draw_frame(m);

        if (mshot && frame >= shot_at) {
            write_ppm_rgba(shot_file, g_canvas, CW, CH);
            SDL_DestroyTexture(tex);
            return 0;
        }

        SDL_UpdateTexture(tex, NULL, g_canvas, CW * (int)sizeof *g_canvas);
        SDL_RenderClear(renderer);
        SDL_RenderCopy(renderer, tex, NULL, NULL);
        SDL_RenderPresent(renderer);
        if (!mshot) SDL_Delay(16);
    }
}

int rally_menu_car(void)
{
    const menu_state *m = menu();
    return m && m->active ? m->car : -1;
}

void rally_menu_finish(const s2_result *results, int count)
{
    menu_state *m = menu();
    if (!m || !m->active) return;
    m->active = 0;
    if (m->mode == ARCADE) {
        m->page = TRACKS;
    } else if (!count) {
        m->page = LEAGUES;
    } else {
        int seen = 0;
        for (int i = 0; i < count && i < 4; i++) {
            const int car = results[i].model;
            if (car < 0 || car >= CAR_COUNT || (seen & (1 << car))) continue;
            seen |= 1 << car;
            m->points[car] += league_points[i];
            m->entrants[car] = 1;
        }
        m->stage++;
        m->page = REPORT;
    }
}
