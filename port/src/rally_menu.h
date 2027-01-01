#ifndef OS_RALLY_MENU_H
#define OS_RALLY_MENU_H

#include <SDL.h>
#include <stdint.h>
#include "s2_port.h"

int  rally_menu_run(SDL_Renderer *renderer);
int  rally_menu_car(void); /* -1 when the race was launched directly */
int  rally_menu_time_attack(void);
void rally_menu_finish(const s2_result *results, int count);

/* 3D rendering bridge implemented in main.c (reuses the software rasterizer). */
int   rm3d_begin(void);
void  rm3d_reset(void);
int   rm3d_load_pal(const char *path);
int   rm3d_load_mlb(const char *path);
int   rm3d_add_mlb(const char *path);
int   rm3d_load_room(const char *dir, int num, const char *col_path);
void *rm3d_load_mesh(const char *path, int mlb_base);
void  rm3d_clear(void);
void  rm3d_set_camera(float x, float y, float z, float yaw, float pitch, float roll, float focal_scale);
void  rm3d_draw_room(int min_cell_x, int max_cell_x);
void  rm3d_draw_mesh(void *m, float x, float y, float z, float yaw, float pitch, float roll, int phase);
void  rm3d_flush_to_rgba(uint32_t *canvas, int cw, int ch, int skip_empty_z);
int   rm3d_fb_w(void);
int   rm3d_fb_h(void);

#endif
