/* SPDX-License-Identifier: MPL-2.0
 * Copyright (C) 2026 Gary Burton */
/* Gmachine: Euclidean drum machine for the FM-1. App half of the fm1-base contract. */
#pragma once
#include <stdint.h>
#include "plat.h"

#define APP_NAME "GMACHINE"
#define APP_SPLASH_RGB RGB(40, 180, 120)
#define APP_BLOCK 256u
#define APP_TOUCH
/* Full-screen SEQ geometry needs a 240×240 canvas (default gfx is 240×144 and silently clips). */
#define APP_CANVAS_PX (240u * 240u)

enum { OBJ_SETTINGS, OBJ_PANEL, OBJ_NOBJ };
#define APP_STORE_MAP {0xFC000u, 0xDC000u}

#define APP_FILE_OBJS {{OBJ_SETTINGS, PLAT_FK_SETTINGS, PLAT_FF_READ | PLAT_FF_WRITE, "settings"}}
int app_file_busy(void);
void app_file_changed(uint32_t obj);

void app_init(void);
void app_render(int32_t *lr, uint32_t n, uint32_t master_q12);
void app_panic(void);
void app_ui_init(void);
void app_frame(void);
void app_input_only(void);
void app_say(const char *a, const char *b);

#define APP_HOST_EXPECT
int app_expect(const char *what, int *got);
