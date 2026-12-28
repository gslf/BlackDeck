/* BlackDeck - desktop simulator: headless script runner.
 *
 * With --script FILE the simulator reads its input from a text file, one command per line:
 *   type TEXT       press the keys of TEXT one after the other
 *   key NAME [N]    press a named key N times (default once): enter bksp esc ok up down left
 *                   right space tab
 *   chord C         press the chord (trackball held + key) of character C, or "chord space"
 *   touch X Y       tap the screen at LCD position X,Y
 *   finger X Y      hold one finger at X,Y until another sample or pinch 0
 *   fingers X Y U V hold two fingers at the given positions until pinch 0
 *   pinch PX        hold two fingers PX pixels apart (0 lifts both)
 *   down C / up C   press and hold / release a letter or space
 *   hold MS         hold the trackball button for MS milliseconds
 *   modhold MS      hold the keyboard's modifier key, on its own, for MS milliseconds
 *   wait MS         do nothing for MS milliseconds
 *   perf LABEL      report display work and host CPU since the last marker
 *   shot FILE       save a screenshot (BMP) to FILE
 *   radio HEX       let the fake LoRa radio receive the packet given as hex digits
 *   bt HEX          let the fake phone send the phone-app link frame given as hex digits
 *   btconn 1|0      connect / disconnect the fake phone (BD_BT_LINK=1 connects it from the start)
 *   btpair CODE     the fake phone starts pairing with the 6-digit passkey CODE; "btpair 0"
 *                   completes the pairing
 *   mesh            load the demo mesh neighbourhood (mesh_demo())
 *   end             quit (the end of the file does the same)
 * Empty lines and lines starting with '#' are ignored.
 *
 * Time in a scripted run is simulated: hal_sleep() advances the clock instead of waiting. The
 * runner is polled from hal_kbd_read() and feeds the next line only when the firmware has
 * consumed all earlier keys and a short settling time has passed. */
#include "core/bd.h"
#include <time.h>
#include "hal/hal.h"
#include "mesh/mesh.h"
#include "hal/sim/sim_i.h"

#define STEP_GAP_MS 40                       /* pause between two script lines, and after a hold */

static uint32_t ready_at;                    /* hal_ms() time from which the next line may run */
static uint32_t hold_until;                  /* "hold" in progress: release the button then (0 = none) */

/* Run the next script line if it is due. Ends the program at "end" or end of file. */
void sim_script_step(void)
{
    char line[512];
    if (sim_keys_pending() || hal_ms() < ready_at)
        return;
    if (hold_until) {
        if (hal_ms() < hold_until)
            return;
        hold_until = 0;
        sim_ball_pressed = false;
        sim_mod_held = false;
        ready_at = hal_ms() + STEP_GAP_MS;
        return;
    }
    if (!fgets(line, sizeof line, sim_script))
        exit(0);
    line[strcspn(line, "\r\n")] = 0;

    /* split into the command word (line) and the rest (arg) */
    char *arg = strchr(line, ' ');
    if (arg)
        *arg++ = 0;
    else
        arg = "";
    ready_at = hal_ms() + STEP_GAP_MS;
    if (!line[0] || line[0] == '#')
        return;

    if (!strcmp(line, "type")) {
        for (char *p = arg; *p; p++)
            sim_key_push((unsigned char)*p);
    } else if (!strcmp(line, "key")) {
        static const struct { const char *name; int key; } keys[] = {
            { "enter", K_ENTER }, { "bksp", K_BKSP }, { "esc", K_ESC }, { "ok", K_OK }, { "up", K_UP },
            { "down", K_DOWN }, { "left", K_LEFT }, { "right", K_RIGHT }, { "space", ' ' }, { "tab", K_TAB } };
        int rep = 1;
        char *sp = strchr(arg, ' ');          /* optional repeat count after the name */
        if (sp) {
            *sp = 0;
            rep = atoi(sp + 1);
        }
        for (int i = 0; i < ARRAY_N(keys); i++)
            if (!strcmp(arg, keys[i].name))
                for (int r = 0; r < rep; r++)
                    sim_key_push(keys[i].key);
    } else if (!strcmp(line, "chord")) {
        sim_key_push(CHORD(!strcmp(arg, "space") ? ' ' : (unsigned char)arg[0]));
    } else if (!strcmp(line, "touch") || !strcmp(line, "finger")) {
        sim_tap = !strcmp(line, "touch");
        sscanf(arg, "%d %d", &sim_touch.x, &sim_touch.y);
        sim_touch.count = 1;
    } else if (!strcmp(line, "fingers")) {
        sim_tap = false;
        sscanf(arg, "%d %d %d %d", &sim_touch.x, &sim_touch.y, &sim_touch.x2, &sim_touch.y2);
        int dx = sim_touch.x2 - sim_touch.x, dy = sim_touch.y2 - sim_touch.y;
        sim_touch.count = 2;
        sim_touch.span_sq = dx * dx + dy * dy;
    } else if (!strcmp(line, "pinch")) {
        int span = atoi(arg);
        span = CLAMP(span, 0, LCD_W + LCD_H);
        sim_tap = false;
        sim_touch.count = span ? 2 : 0;
        sim_touch.span_sq = span * span;
    } else if ((!strcmp(line, "down") || !strcmp(line, "up")) && ((*arg >= 'a' && *arg <= 'z') || !strcmp(arg, "space"))) {
        if (!strcmp(arg, "space")) arg = " ";
        sim_held[(int)*arg] = line[0] == 'd';
        if (line[0] == 'd')
            sim_key_push(*arg);
    } else if (!strcmp(line, "hold")) {
        sim_ball_pressed = true;
        hold_until = hal_ms() + (uint32_t)atoi(arg);
    } else if (!strcmp(line, "modhold")) {
        sim_mod_held = true;
        hold_until = hal_ms() + (uint32_t)atoi(arg);
    } else if (!strcmp(line, "wait")) {
        ready_at = hal_ms() + (uint32_t)atoi(arg);
    } else if (!strcmp(line, "perf")) {
        extern uint64_t sim_gfx_scan, sim_gfx_fill;
        static clock_t start;
        clock_t end = clock();
        printf("PERF %s %d %d %llu %llu %.3f\n", arg, sim_blits, sim_blit_px,
               (unsigned long long)sim_gfx_scan, (unsigned long long)sim_gfx_fill,
               1000. * (end - start) / CLOCKS_PER_SEC);
        sim_blits = sim_blit_px = 0;
        sim_gfx_scan = sim_gfx_fill = 0;
        start = clock();
    } else if (!strcmp(line, "shot")) {
        sim_save_bmp(arg);
    } else if (!strcmp(line, "radio")) {
        sim_radio_inject(arg);
    } else if (!strcmp(line, "bt")) {
        sim_bt_inject(arg);
    } else if (!strcmp(line, "btconn")) {
        sim_bt_connect(atoi(arg) != 0);
    } else if (!strcmp(line, "btpair")) {
        sim_bt_pair((uint32_t)strtoul(arg, NULL, 10));
    } else if (!strcmp(line, "mesh")) {
        mesh_demo();
    } else if (!strcmp(line, "end")) {
        exit(0);
    } else {
        fprintf(stderr, "sim: unknown script command '%s'\n", line);
    }
}
