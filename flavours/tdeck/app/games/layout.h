#pragma once

/* wall */
#define WL_BRICK_W 30
#define WL_BRICK_H 8
#define WL_PITCH_X 31
#define WL_PITCH_Y 11
#define WL_X0 5
#define WL_BALL 4
#define WL_PAD_W 46
#define WL_PAD_H 4
#define WL_PAD_Y (LCD_H - 10)
#define WL_PAD_NUDGE 16
#define WL_PAD_VMAX 10
#define WL_PAD_VGLIDE 6

/* duel */
#define DU_PAD_H 30
#define DU_PAD_W 4
#define DU_BALL 4
#define DU_LEFT_X 8
#define DU_RIGHT_X (LCD_W - 8 - DU_PAD_W)
#define DU_PAD_NUDGE 16
#define DU_PAD_VMAX 9
#define DU_PAD_VGLIDE 5
#define DU_SERVE_SPEED 850
#define DU_MAX_SPEED 1600
#define DU_SCORE_GAP 22

/* stack */
#define ST_CELL 10
#define ST_SIDE_GAP 14

/* serpent */
#define SN_CELL 8
#define SN_MAXW 39
#define SN_MAXH 28

/* mines */
#define MN_MAX_CELL_PX 22
#define WL_SPEED_UNIT 1
#define DU_CPU_SPEED 640
