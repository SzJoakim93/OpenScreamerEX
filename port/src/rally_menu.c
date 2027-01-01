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
    TRACK_ROWS = 4,
    NAME_LENGTH = 12,
    TABLE_COLS = 7,
    TABLE_ROWS = 4,
    KEY_COUNT = 26,
    DEL_CELL = 26,
    ENTER_CELL = 27
};

enum page { NAME, MAIN, GARAGE, TRACKS, LEAGUES, REPORT, SETTINGS };
enum mode { ARCADE, CHAMPIONSHIP, TIME_ATTACK };
enum scene_id { SCENE_NONE = 0, SCENE_LETTERS, SCENE_CAROUSEL, SCENE_GARAGE };

static const char profile[] = "openscreamer.rallyname";
static const char settings_file[] = "openscreamer.rallysettings";

/* The race reads these options when it starts. Time Attack always runs three laps. */
static const struct {
    const char *label, *env;
    int count, initial;
    const char *value[4], *text[4];
} settings[] = {
    { "DIFFICULTY", "OS_DIFF", 3, 1, { "2", "1", "0" }, { "ROOKIE", "NORMAL", "PRO" } },
    { "RACE LAPS", "OS_LAPS", 4, 1, { "1", "3", "5", "10" }, { "1", "3", "5", "10" } },
    { "TRANSMISSION", "OS_S2AUTO", 2, 0, { "1", "0" }, { "AUTOMATIC", "MANUAL" } },
    { "TIME ATTACK GHOST", "OS_S2GHOST", 2, 0, { "1", "0" }, { "ON", "OFF" } }
};
enum { SETTING_COUNT = (int)(sizeof settings / sizeof settings[0]) };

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

/* Each league runs the first count stages in track_info order. */
static const struct {
    const char *name;
    int count;
} leagues[] = {
    { "LEAGUE 1", 4 },
    { "LEAGUE 2", 5 },
    { "LEAGUE 3", 6 },
    { "LEAGUE 4", 7 }
};
enum { LEAGUE_COUNT = (int)(sizeof leagues / sizeof leagues[0]) };

static const char *const car_names[CAR_COUNT] = {
    "MOTRAIL", "SKENDELL", "KINO", "SONELL", "SHIELD"
};

static const char *const main_obj_files[4] = {
    "build/dec/LOGO1/A1OBJ.3DX",  /* Arcade cabinet */
    "build/dec/LOGO1/A2OBJ.3DX",  /* Championship trophy */
    "build/dec/LOGO1/A3OBJ.3DX",  /* Time Attack stopwatch */
    "build/dec/LOGO1/A5OBJ.3DX"   /* Game Settings wrench */
};

static const int league_points[4] = { 5, 3, 2, 1 };

typedef struct { float x, y, lift; } garage_focus;

typedef struct {
    enum page page;
    enum mode mode;
    char name[NAME_LENGTH + 1], draft[NAME_LENGTH + 1];
    int main_item, car, track_sel, track_first, league, stage;
    float track_changed;
    int column, row, active, save_error;
    int setting, choice[SETTING_COUNT];
    int points[S2_MAX_CARS], entrants[S2_MAX_CARS];
    /* 2D assets (kept across races via os_keep_calloc) */
    rally_picture bg_checks, bg_main, bg_tracks, bg_leagues, bg_report;
    rally_sprites sprites;
    rally_fonts fonts;
    int assets_loaded, assets_ready;
    /* Animation state (not persisted across 3D scene reloads) */
    float carousel_angle;
    int garage_target;
    float garage_entered, garage_start;
    garage_focus focus, move_from;
    float time;
} menu_state;

/* Per-session 3D mesh handles (reloaded cleanly whenever scene changes). */
static struct {
    enum scene_id active;
    int ready;
    void *letters[28]; /* A..Z, DEL, ENTER */
    void *carousel[4]; /* A1OBJ, A2OBJ, A3OBJ, A5OBJ */
    void *cars[CAR_COUNT];
    int have_room;
} g_3d;

static uint32_t g_canvas[CW * CH];

static menu_state *menu(void)
{
    return os_slot(11);
}

static void load_settings(void)
{
    FILE *f = fopen(settings_file, "r");
    if (!f) return;
    for (int i = 0; i < SETTING_COUNT; i++) {
        int pick;
        if (fscanf(f, "%d", &pick) != 1) break;
        if (pick >= 0 && pick < settings[i].count && !os_getenv(settings[i].env))
            os_setenv(settings[i].env, settings[i].value[pick], 1);
    }
    fclose(f);
}

static void edit_settings(menu_state *m)
{
    for (int i = 0; i < SETTING_COUNT; i++) {
        const char *value = os_getenv(settings[i].env);
        m->choice[i] = settings[i].initial;
        for (int j = 0; value && j < settings[i].count; j++)
            if (!strcmp(value, settings[i].value[j])) m->choice[i] = j;
    }
    m->setting = m->save_error = 0;
    m->page = SETTINGS;
}

static menu_state *menu_init(void)
{
    menu_state *m = os_keep_calloc(1, sizeof *m);
    if (!m) return NULL;
    os_slot_set(11, m);
    load_settings();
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
    rally_assets_bkk("build/dec/GRAF2/BKG_1H.BKK", &m->bg_checks);
    rally_assets_bkk("build/dec/GRAF2/BKG_5H.BKK", &m->bg_main);
    rally_assets_bkk("build/dec/GRAF2/BKG_2H.BKK", &m->bg_tracks);
    rally_assets_bkk("build/dec/GRAF2/BKG_3H.BKK", &m->bg_leagues);
    rally_assets_bkk("build/dec/GRAF2/HISCOREH.BKK", &m->bg_report);
    rally_assets_spr("build/dec/GRAF2/MENUH.SPR", &m->sprites);
    rally_assets_fnt("build/dec/GRAF2/MENUH.FNT", &m->fonts);
    m->assets_ready = (m->sprites.count > 98 && m->fonts.count > 2);
}

static int save_line(const char *file, const char *line)
{
    char path[1024], temp[1060];
    snprintf(path, sizeof path, "%s", os_path(file));
    snprintf(temp, sizeof temp, "%s.tmp-%ld", path, (long)getpid());
    FILE *f = fopen(temp, "w");
    if (!f) return 0;
    int ok = fprintf(f, "%s\n", line) >= 0;
    if (fclose(f) != 0) ok = 0;
#ifdef _WIN32
    if (ok) ok = MoveFileExA(temp, path, MOVEFILE_REPLACE_EXISTING) != 0;
#else
    if (ok) ok = rename(temp, path) == 0;
#endif
    if (!ok) remove(temp);
    return ok;
}

static void save_settings(menu_state *m)
{
    char line[SETTING_COUNT * 2];
    for (int i = 0; i < SETTING_COUNT; i++) {
        line[i * 2] = (char)('0' + m->choice[i]);
        line[i * 2 + 1] = ' ';
    }
    line[sizeof line - 1] = 0;
    m->save_error = !save_line(settings_file, line);
    if (m->save_error) return;
    for (int i = 0; i < SETTING_COUNT; i++)
        os_setenv(settings[i].env, settings[i].value[m->choice[i]], 1);
    m->page = MAIN;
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
/* LOGO.MLB's second texture frame is the lit gold face and orange edge. */
enum { LETTER_LIT = 0x8000 };

/* Widths of LOGO1's A..Z, delete and enter models, in model units. */
static const int letter_width[TABLE_ROWS * TABLE_COLS] = {
    780, 712, 710, 712, 616, 600, 724,
    688, 228, 398, 734, 582, 912, 682,
    746, 700, 752, 704, 682, 678, 672,
    748, 1116, 762, 772, 682, 800, 800
};

static void draw_driver_name(const menu_state *m)
{
    const int n = (int)strlen(m->draft);
    if (!n) return;
    float advance[NAME_LENGTH], total = 0;
    for (int i = 0; i < n; i++) {
        const int letter = m->draft[i] - 'A';
        if (m->draft[i] == ' ') advance[i] = 420.0f;
        else if (letter >= 0 && letter < KEY_COUNT && g_3d.ready && g_3d.letters[letter])
            advance[i] = letter_width[letter] + 135.0f;
        else {
            /* Typed names can include digits, which have no 3D models. */
            draw_text_tinted_centred(m, 0, 332, m->draft, 255, 200, 35);
            return;
        }
        total += advance[i];
    }

    /* Fit even a twelve-letter name, keeping the baseline near the bottom. */
    const float scale = fminf(0.102f, (CW - 32.0f) / total);
    const float front = 448.0f / scale;
    float x = -0.5f * total;
    rm3d_clear();
    rm3d_set_camera(0, -front - 219.0f, 0, (float)M_PI * 0.5f, 0, 0, 1.75f);
    for (int i = 0; i < n; i++) {
        if (m->draft[i] != ' ')
            rm3d_draw_mesh(g_3d.letters[m->draft[i] - 'A'], x + advance[i] * 0.5f,
                           0, -159.0f / scale, 0, 0, 0, LETTER_LIT);
        x += advance[i];
    }
    rm3d_flush_to_rgba(g_canvas, CW, CH, 1);
}

static void draw_name_page(const menu_state *m)
{
    draw_bg(&m->bg_checks);
    draw_spr_centred(m, 5, 4); /* Enter Your Name */

    const int selected = m->row * TABLE_COLS + m->column;
    ensure_3d_scene(SCENE_LETTERS);
    if (g_3d.ready) {
        rm3d_clear();
        rm3d_set_camera(0, -5350, 0, (float)M_PI * 0.5f, 0, 0, 1.75f);
        for (int row = 0; row < TABLE_ROWS; row++) {
            /* Keep narrow keys on the grid, giving M and W extra room. */
            float pitch[TABLE_COLS], x = 0;
            for (int col = 0; col < TABLE_COLS; col++) {
                pitch[col] = fmaxf(720, letter_width[row * TABLE_COLS + col]) + 90;
                x -= pitch[col] * 0.5f;
            }
            const float z = 1160.0f - row * 695.0f;
            for (int col = 0; col < TABLE_COLS; col++) {
                const int i = row * TABLE_COLS + col;
                const int lit = i == selected;
                rm3d_draw_mesh(g_3d.letters[i], x + pitch[col] * 0.5f, lit ? -130.0f : 0, z,
                               lit ? 0.14f * sinf(m->time * 3.2f) : 0, 0, 0, lit ? LETTER_LIT : 0);
                x += pitch[col];
            }
        }
        rm3d_flush_to_rgba(g_canvas, CW, CH, 1);
    } else {
        for (int i = 0; i < TABLE_ROWS * TABLE_COLS; i++) {
            const char *label = i == DEL_CELL ? "DEL" : i == ENTER_CELL ? "OK" : (char[]){ (char)('A' + i), 0 };
            const int x = 320 + (i % TABLE_COLS - 3) * 72 - rally_font_width(&m->fonts, 2, label, 1) / 2;
            draw_text_tinted(m, 2, x, 94 + (i / TABLE_COLS) * 58, label,
                             i == selected ? 255 : 160, i == selected ? 220 : 120, 45);
        }
    }

    if (m->save_error)
        draw_text_tinted_centred(m, 2, 350, "COULD NOT SAVE NAME", 255, 110, 90);
    else
        draw_driver_name(m);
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
    static const int labels[4] = { 0, 1, 2, 4 };
    draw_spr_centred(m, labels[m->main_item], 294);

    /* Left / right chevron sprites */
    draw_spr(m, 136, 118, 290);
    draw_spr(m, 137, CW - 118 - 26, 290);

    /* Driver name badge + hint */
    if (m->name[0]) {
        char tag[32];
        snprintf(tag, sizeof tag, "DRIVER: %s", m->name);
        draw_text_tinted_centred(m, 2, 346, tag, 235, 240, 250);
    }
    draw_text_tinted_centred(m, 2, 372, "LEFT/RIGHT SELECT  ENTER OK  ESC NAME", 180, 200, 225);
}

static void draw_settings_page(const menu_state *m)
{
    draw_bg(&m->bg_main);
    draw_spr_centred(m, 40, 8); /* Game Settings */
    fill_rect(52, 86, 536, 232, 6, 12, 22, 220);
    draw_border(52, 86, 536, 232, 2, 210, 165, 55);
    for (int i = 0; i < SETTING_COUNT; i++) {
        const int y = 110 + 54 * i;
        const char *value = settings[i].text[m->choice[i]];
        const int w = rally_font_width(&m->fonts, 2, value, 1);
        if (i == m->setting) {
            fill_rect(62, y - 10, 516, 40, 185, 130, 20, 140);
            draw_border(62, y - 10, 516, 40, 2, 255, 215, 70);
        }
        draw_text_tinted(m, 2, 78, y, settings[i].label, 225, 235, 250);
        draw_text_tinted(m, 2, 562 - w, y, value, 255, 225, 95);
    }
    draw_text_tinted_centred(m, 2, 338, "UP/DOWN SELECT   LEFT/RIGHT CHANGE", 200, 218, 240);
    draw_text_tinted_centred(m, 2, 368, m->save_error ? "COULD NOT SAVE SETTINGS" :
                             "ENTER SAVE   ESC CANCEL", 255, 225, 95);
}

/* MENU11/P_1.MCM's garage positions, centre first, then around the four bays. */
static const struct { float x, y, yaw, centre; } garage_cars[CAR_COUNT] = {
    {  -521, 1910, -0.50f,  0 },
    { -1835,  510,  2.45f,  0 },
    {   795,  510, -2.45f, 62 }, /* Kino's body extends from -695 to +818. */
    {   795, 3310, -0.70f,  0 },
    { -1835, 3310,  0.70f,  0 }
};

static void garage_camera(menu_state *m)
{
    const float duration = 0.85f;
    const float x = garage_cars[m->car].x, y = garage_cars[m->car].y;
    if (m->garage_target < 0) {
        /* Enter already focused on the selected car. */
        m->garage_entered = m->time;
        m->garage_start = m->time - duration;
        m->move_from = (garage_focus){ x, y, 0 };
    } else if (m->garage_target != m->car) {
        /* Start from the current view, including when reversing mid-move. */
        m->move_from = m->focus;
        m->garage_start = m->time;
    }
    m->garage_target = m->car;

    const float t = fminf(1.0f, (m->time - m->garage_start) / duration);
    const float u = t * t * (3.0f - 2.0f * t);
    const float arc = 4.0f * u * (1.0f - u);
    m->focus.x = m->move_from.x + (x - m->move_from.x) * u;
    m->focus.y = m->move_from.y + (y - m->move_from.y) * u;
    /* Rise over parked cars without accumulating height on repeated input. */
    m->focus.lift = arc + m->move_from.lift * (1.0f - arc) * (1.0f - u);

    /* The nearest wall is 1213 units from a bay. Keep the full orbit inside. */
    const float angle = (m->time - m->garage_entered) * 0.42f;
    const float radius = 1180.0f, height = 510.0f + 400.0f * m->focus.lift;
    const float zoom = 1.29f - 0.29f * m->focus.lift;
    rm3d_set_camera(m->focus.x - radius * cosf(angle), m->focus.y - radius * sinf(angle),
                    height, angle, -atan2f(height + 65.0f, radius), 0.0f, zoom);
}

static void draw_garage_page(menu_state *m)
{
    draw_bg(&m->bg_checks);
    ensure_3d_scene(SCENE_GARAGE);
    if (g_3d.ready) {
        rm3d_clear();
        garage_camera(m);
        if (g_3d.have_room) rm3d_draw_room(127, 128);
        for (int i = 0; i < CAR_COUNT; i++) {
            const float yaw = garage_cars[i].yaw, offset = garage_cars[i].centre;
            rm3d_draw_mesh(g_3d.cars[i], garage_cars[i].x + offset * sinf(yaw),
                           garage_cars[i].y - offset * cosf(yaw), 4.0f, yaw, 0.0f, 0.0f, -1);
        }
        rm3d_flush_to_rgba(g_canvas, CW, CH, g_3d.have_room ? 0 : 1);
    }

    draw_spr_centred(m, 7, 0); /* Car Selection */
    draw_spr_centred(m, 94 + m->car, 348);
}

static void select_track(menu_state *m, int track)
{
    m->track_sel = track;
    m->track_changed = m->time;
    if (track < m->track_first) m->track_first = track;
    if (track >= m->track_first + TRACK_ROWS) m->track_first = track - TRACK_ROWS + 1;
}

/* Expand the badge silhouette behind the sprite to follow its curved top. */
static void draw_track_frame(const rally_picture *badge, int x, int y)
{
    const int pad = 3;
    for (int row = 0; row < badge->h; row++) {
        const uint32_t *pixels = badge->pixels + (size_t)row * badge->w;
        int left = 0, right = badge->w;
        while (left < right && !(pixels[left] >> 24)) left++;
        while (right > left && !(pixels[right - 1] >> 24)) right--;
        if (left < right)
            fill_rect(x + badge->ox + left - pad, y + badge->oy + row - pad,
                      right - left + 2 * pad, 1 + 2 * pad, 255, 0, 0, 255);
    }
}

static void draw_tracks_page(const menu_state *m)
{
    draw_bg(&m->bg_tracks);
    draw_spr(m, 10, 8, 4);   /* Track Selection */
    draw_spr(m, 86, 522, 8); /* SR logo */

    for (int row = 0; row < TRACK_ROWS; row++) {
        const int i = m->track_first + row;
        const int selected = i == m->track_sel;
        const int spr = selected ? track_info[i].small_on : track_info[i].small_off;
        const int x = 34, y = 84 + row * 80;
        if (selected && (int)(m->time - m->track_changed) % 2 == 0)
            draw_track_frame(&m->sprites.sprite[spr], x, y);
        draw_spr(m, spr, x, y);
    }
    draw_spr(m, track_info[m->track_sel].preview, 240, 96);
}

static void draw_leagues_page(const menu_state *m)
{
    draw_bg(&m->bg_leagues);
    draw_spr(m, 23, 8, 0); /* League Selection */

    for (int i = 0; i < LEAGUE_COUNT; i++) {
        const int spr = (i == m->league ? 28 : 32) + i;
        draw_spr(m, spr, 42, 66 + i * 80);
    }

    /* Two columns in race order, with an unpaired final badge centred. */
    const int count = leagues[m->league].count;
    const int rows = (count + 1) / 2;
    const int top = 232 - (64 + (rows - 1) * 76) / 2;
    for (int i = 0; i < count; i++) {
        const int x = (i == count - 1 && count % 2) ? 324 : 224 + (i % 2) * 200;
        draw_spr(m, track_info[i].big_badge, x, top + (i / 2) * 76);
    }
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
        for (int i = 0; i < S2_MAX_CARS; i++)
            if (m->entrants[i] && !(seen & (1 << i)) && (best < 0 || m->points[i] > m->points[best]))
                best = i;
        if (best < 0) break;
        const int y = 112 + row * 36;
        const int is_player = (best == 0);
        const uint8_t cr = is_player ? 255 : 225;
        const uint8_t cg = is_player ? 245 : 230;
        const uint8_t cb = is_player ? 180 : 240;
        if (is_player) fill_rect(82, y, 476, 36, 185, 130, 20, 135);
        char pos[16], pts[16];
        snprintf(pos, sizeof pos, "%d.", row + 1);
        snprintf(pts, sizeof pts, "%2d %s", m->points[best], m->points[best] == 1 ? "PT" : "PTS");
        draw_text_tinted(m, 2, 98, y + 6, pos, cr, cg, cb);
        draw_text_tinted(m, 2, 138, y + 6, is_player ? (m->name[0] ? m->name : "DRIVER") : "CPU", cr, cg, cb);
        draw_text_tinted(m, 2, 316, y + 6, car_names[m->entrants[best] - 1], cr, cg, cb);
        draw_text_tinted(m, 2, 466, y + 6, pts, cr, cg, cb);
        seen |= 1 << best;
        row++;
    }

    draw_text_tinted_centred(m, 2, 366,
                             final ? "ENTER RETURN TO MENU" : "ENTER NEXT STAGE",
                             255, 225, 95);
}

static void draw_frame(menu_state *m, enum page visible)
{
    if (!m->assets_ready) {
        fill_rect(0, 0, CW, CH, 16, 25, 37, 255);
        return;
    }
    switch (visible) {
    case NAME:    draw_name_page(m);    break;
    case MAIN:    draw_main_page(m);    break;
    case SETTINGS: draw_settings_page(m); break;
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
        m->save_error = !save_line(profile, m->draft);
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
        case MAIN:    edit_name(m); break;
        case TRACKS:  m->page = GARAGE; break;
        case GARAGE:  m->page = (m->mode == CHAMPIONSHIP) ? LEAGUES : MAIN; break;
        case NAME:    return -1;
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
            case 2: m->mode = TIME_ATTACK; m->page = GARAGE; break;
            case 3: edit_settings(m); break;
            }
        }
        break;
    case SETTINGS:
        m->setting = wrap(m->setting, vert, SETTING_COUNT);
        m->choice[m->setting] = wrap(m->choice[m->setting], horiz, settings[m->setting].count);
        if (confirm) save_settings(m);
        break;
    case GARAGE:
        m->car = wrap(m->car, horiz, CAR_COUNT);
        if (confirm) {
            if (m->mode != CHAMPIONSHIP) {
                m->page = TRACKS;
                m->track_changed = m->time;
            } else {
                m->stage = 0;
                memset(m->points, 0, sizeof m->points);
                memset(m->entrants, 0, sizeof m->entrants);
                return track_info[0].map;
            }
        }
        break;
    case TRACKS:
        if (vert) select_track(m, wrap(m->track_sel, vert, TRACK_COUNT));
        if (confirm) return track_info[m->track_sel].map;
        break;
    case LEAGUES:
        m->league = wrap(m->league, vert, LEAGUE_COUNT);
        if (confirm) m->page = GARAGE;
        break;
    case REPORT:
        if (confirm) {
            if (m->stage < leagues[m->league].count)
                return track_info[m->stage].map;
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
            for (int i = 0; i < S2_MAX_CARS; i++) m->entrants[i] = 1 + (m->car + i) % CAR_COUNT;
            m->page = REPORT;
        }
    }
    if (getenv("OS_RALLY_CAR"))    m->car = wrap(atoi(getenv("OS_RALLY_CAR")), 0, CAR_COUNT);
    if (getenv("OS_RALLY_TRACK"))  select_track(m, wrap(atoi(getenv("OS_RALLY_TRACK")), 0, TRACK_COUNT));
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
    m->time = m->track_changed = 0.0f;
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
    enum page visible = m->page;
    float brightness = 1.0f;
    m->garage_target = -1;
    m->carousel_angle = (float)m->main_item * ((float)M_PI * 0.5f);

    for (;;) {
        frame++;
        const float previous_time = m->time;
        m->time = mshot ? (float)frame / 30.0f : (SDL_GetTicks() - started) / 1000.0f;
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

        /* Input follows the requested page. Switch the picture only at black,
           reversing the fade if the player backs out before the switch. */
        const float fade = fminf(m->time - previous_time, 0.05f) / 0.20f;
        if (visible != m->page) {
            brightness = fmaxf(0, brightness - fade);
            if (brightness == 0) visible = m->page;
        } else {
            brightness = fminf(1, brightness + fade);
        }
        if (visible != GARAGE) m->garage_target = -1;
        draw_frame(m, visible);
        if (brightness < 1)
            fill_rect(0, 0, CW, CH, 0, 0, 0, (int)((1 - brightness) * 255 + 0.5f));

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

int rally_menu_time_attack(void)
{
    const menu_state *m = menu();
    return m && m->active && m->mode == TIME_ATTACK;
}

void rally_menu_finish(const s2_result *results, int count)
{
    menu_state *m = menu();
    if (!m || !m->active) return;
    m->active = 0;
    if (m->mode != CHAMPIONSHIP) {
        m->page = TRACKS;
    } else if (!count) {
        m->page = LEAGUES;
    } else {
        int seen = 0;
        /* Two entrants can drive the same model. Keep points by grid slot. */
        for (int i = 0; i < count && i < S2_MAX_CARS; i++) {
            const int car = results[i].car;
            if (results[i].model < 0 || results[i].model >= CAR_COUNT ||
                car < 0 || car >= S2_MAX_CARS || (seen & (1 << car))) continue;
            seen |= 1 << car;
            if (i < 4) m->points[car] += league_points[i];
            m->entrants[car] = 1 + results[i].model;
        }
        m->stage++;
        m->page = REPORT;
    }
}
