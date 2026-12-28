/* BlackDeck - desktop simulator: interactive SDL2 window.
 *
 * Shows the simulated LCD scaled up and turns PC input into T-Deck input:
 *   typing            keyboard keys
 *   arrow keys        trackball roll
 *   Ctrl (hold)       trackball button: tap = click, long = back, Ctrl+key = chord
 *   Esc               back            F1   trackball click
 *   F12               save a screenshot to sim-shot.bmp
 *   mouse button      touch
 *
 * Not used in a scripted run. Building with -DSIM_NO_SDL leaves SDL out altogether; the
 * simulator can then only run scripts. */
#include "core/bd.h"
#include "hal/hal.h"
#include "hal/sim/sim_i.h"

#ifndef SIM_NO_SDL
#include <SDL.h>

#define FRAME_MS 16                          /* shortest time between two window refreshes */

static SDL_Window *win;
static SDL_Renderer *ren;
static SDL_Texture *tex;                     /* LCD-sized RGB565 texture, stretched over the window */

/* Create the window, a renderer (hardware if possible) and the texture the LCD is drawn into. */
void sim_window_open(void)
{
    SDL_Init(SDL_INIT_VIDEO);
    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0");     /* nearest neighbour: crisp pixels */
    win = SDL_CreateWindow("BlackDeck simulator", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                           LCD_W * sim_scale, LCD_H * sim_scale, 0);
    ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!ren)
        ren = SDL_CreateRenderer(win, -1, SDL_RENDERER_SOFTWARE);
    tex = SDL_CreateTexture(ren, SDL_PIXELFORMAT_RGB565, SDL_TEXTUREACCESS_STREAMING, LCD_W, LCD_H);
    SDL_StartTextInput();
}

/* Translate one key press into a key code, a trackball step or a button state. */
static void on_key_down(const SDL_KeyboardEvent *ev)
{
    SDL_Keycode s = ev->keysym.sym;
    int step = CLAMP(cfg.ball_sens, 1, 5);    /* one arrow press = one detent at the configured sensitivity */
    if (s == SDLK_LCTRL || s == SDLK_RCTRL) {
        sim_ball_pressed = BD_TRACKBALL;
    } else if (s == SDLK_RETURN || s == SDLK_KP_ENTER) {
        sim_key_push(!BD_TRACKBALL && (ev->keysym.mod & KMOD_CTRL) ? K_OK : K_ENTER);
    } else if (s == SDLK_BACKSPACE) {
        sim_key_push(K_BKSP);
    } else if (s == SDLK_TAB) {
        sim_key_push(K_TAB);
    } else if (s == SDLK_ESCAPE) {
        sim_key_push(K_ESC);
    } else if (s == SDLK_F1) {
        sim_key_push(K_OK);
    } else if (s == SDLK_F12) {
        sim_save_bmp("sim-shot.bmp");
        fprintf(stderr, "sim: wrote sim-shot.bmp\n");
    } else if (s == SDLK_UP) {
        sim_ball_dy -= step;
    } else if (s == SDLK_DOWN) {
        sim_ball_dy += step;
    } else if (s == SDLK_LEFT) {
        sim_ball_dx -= step;
    } else if (s == SDLK_RIGHT) {
        sim_ball_dx += step;
    } else if ((ev->keysym.mod & KMOD_CTRL) && s >= 0x20 && s < 0x7F) {
        /* text input is ignored while Ctrl is down: push the character here */
        int c = (int)s;
        if ((ev->keysym.mod & KMOD_SHIFT) && c >= 'a' && c <= 'z')
            c -= 32;                          /* upper case */
        sim_key_push(BD_TRACKBALL ? c : CHORD(c));
    }
}

/* Handle all pending SDL events, then redraw the window if the LCD changed (at most once
 * per FRAME_MS). Called whenever the firmware polls the keyboard or sleeps. */
void sim_window_pump(void)
{
    SDL_Event e;
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT:
            exit(0);
        case SDL_TEXTINPUT:                   /* printable ASCII typed without Ctrl */
            if (!(SDL_GetModState() & KMOD_CTRL))
                for (char *p = e.text.text; *p; p++)
                    if ((unsigned char)*p < 0x7F)
                        sim_key_push(*p);
            break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_LOST)
                memset(sim_held, 0, sizeof sim_held);
            break;
        case SDL_KEYDOWN:
            if (e.key.keysym.sym == SDLK_SPACE || (e.key.keysym.sym >= SDLK_a && e.key.keysym.sym <= SDLK_z))
                sim_held[e.key.keysym.sym] = true;
            on_key_down(&e.key);
            break;
        case SDL_KEYUP:
            if (e.key.keysym.sym == SDLK_SPACE || (e.key.keysym.sym >= SDLK_a && e.key.keysym.sym <= SDLK_z))
                sim_held[e.key.keysym.sym] = false;
            if (e.key.keysym.sym == SDLK_LCTRL || e.key.keysym.sym == SDLK_RCTRL)
                sim_ball_pressed = false;
            break;
        case SDL_MOUSEBUTTONDOWN:
            sim_touch.count = 1;
            sim_touch.x = e.button.x / sim_scale;
            sim_touch.y = e.button.y / sim_scale;
            break;
        case SDL_MOUSEBUTTONUP:
            sim_touch.count = 0;
            break;
        }
    }
    static uint32_t last;                     /* time of the last refresh */
    if (sim_lcd_dirty && sim_real_ms() - last >= FRAME_MS) {
        last = sim_real_ms();
        sim_lcd_dirty = false;
        SDL_UpdateTexture(tex, NULL, sim_lcd, LCD_W * 2);     /* pitch: 2 bytes per pixel */
        SDL_RenderClear(ren);
        SDL_RenderCopy(ren, tex, NULL, NULL);
        SDL_RenderPresent(ren);
    }
}

#else

/* Built without SDL: there is no window. */
void sim_window_open(void)
{
}

void sim_window_pump(void)
{
}

#endif
