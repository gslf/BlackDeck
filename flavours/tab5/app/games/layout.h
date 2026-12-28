#pragma once

/* wall */
#define WL_BRICK_W 120
#define WL_BRICK_H 24
#define WL_PITCH_X 124
#define WL_PITCH_Y 32
#define WL_X0 22
#define WL_BALL 12
#define WL_PAD_W 164
#define WL_PAD_H 14
#define WL_PAD_Y (LCD_H - 32)
#define WL_PAD_NUDGE 58
#define WL_PAD_VMAX 34
#define WL_PAD_VGLIDE 18

/* duel */
#define DU_PAD_H 96
#define DU_PAD_W 14
#define DU_BALL 12
#define DU_LEFT_X 24
#define DU_RIGHT_X (LCD_W - 24 - DU_PAD_W)
#define DU_PAD_NUDGE 48
#define DU_PAD_VMAX 28
#define DU_PAD_VGLIDE 16
#define DU_SERVE_SPEED 3040
#define DU_MAX_SPEED 5600
#define DU_SCORE_GAP 64

/* stack */
#define ST_CELL 32
#define ST_SIDE_GAP 44

/* serpent */
#define SN_CELL 26
#define SN_MAXW 48
#define SN_MAXH 26

/* mines */
#define MN_MAX_CELL_PX 64
#define WL_SPEED_UNIT 3
#define DU_CPU_SPEED 2180
