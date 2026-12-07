/* BlackDeck - battery gauge and charging detection.
 *
 * The T-Deck Plus gives the firmware exactly one power signal: the battery
 * voltage on an ADC pin. There is no "charger active" line, so charging is
 * inferred from three pieces of evidence, strongest first:
 *
 *   1. a USB host is attached (hal_usb_power): certain, but only seen when the
 *      cable goes to a computer, not to a plain wall charger;
 *   2. the voltage is above what a resting cell can show (CHG_FULL_MV): the
 *      charger is holding the rail up;
 *   3. the voltage jumped up between two samples (CHG_STEP_MV): a cable was
 *      plugged in. The flag is dropped again on a matching fall.
 *
 * sys_tick() feeds power_sample() every few seconds; the status bar and SETUP
 * read the result through sys_batt_pct() and sys_charging(). */
#include "core/bd.h"
#include "hal/hal.h"
#include "core/sys_i.h"

#define BATT_MIN_VALID_MV 2500               /* below this the ADC is floating: no battery / no reading */
#define CHG_FULL_MV       4220               /* a resting Li-ion cell never reads this high */
#define CHG_STEP_MV       70                 /* sudden rise/fall that means "cable plugged/unplugged" */
#define BATT_LOW_PCT      15                 /* first warning */
#define BATT_CRITICAL_PCT 5                  /* second, louder warning */

static int  batt_mv_avg;                     /* smoothed voltage used for the percentage, 0 = none yet */
static int  batt_mv_last;                    /* previous raw sample, for step detection */
static bool step_latch;                      /* evidence 3: a plug-in step was seen and not undone */
static bool charging;
static int  warned_pct = 101;                /* lowest warning level already announced (101 = none) */

static void low_battery_check(void);

/* Take one battery reading and update the gauge and the charging state. */
void power_sample(void)
{
    int mv = hal_batt_mv();
    if (mv < BATT_MIN_VALID_MV) {             /* no usable reading: only a USB host can still prove power */
        step_latch = false;
        charging = hal_usb_power();
        return;
    }
    batt_mv_avg = batt_mv_avg ? (batt_mv_avg * 3 + mv) / 4 : mv;
    if (batt_mv_last) {
        if (mv - batt_mv_last >= CHG_STEP_MV) step_latch = true;
        else if (batt_mv_last - mv >= CHG_STEP_MV) step_latch = false;
    }
    batt_mv_last = mv;
    charging = hal_usb_power() || mv >= CHG_FULL_MV || step_latch;
    low_battery_check();
}

/* Warn once when the battery falls to BATT_LOW_PCT and once more at
 * BATT_CRITICAL_PCT: a toast in the hint bar plus beeps. The warnings re-arm
 * when the device is charged or the level recovers. */
static void low_battery_check(void)
{
    int pct = sys_batt_pct();
    if (pct < 0)
        return;
    if (charging || pct > BATT_LOW_PCT + 3) { /* +3: hysteresis against a level hovering at the threshold */
        warned_pct = 101;
        return;
    }
    if (pct <= BATT_CRITICAL_PCT && warned_pct > BATT_CRITICAL_PCT) {
        warned_pct = BATT_CRITICAL_PCT;
        sys_wake();
        sys_beep(880, 150);
        ui_toast("BATTERY ALMOST EMPTY (%d%%): plug in now", pct);
    } else if (pct <= BATT_LOW_PCT && warned_pct > BATT_LOW_PCT) {
        warned_pct = BATT_LOW_PCT;
        sys_wake();
        sys_beep(1320, 80);
        ui_toast("battery low: %d%%", pct);
    }
}

/* True at or below the low-battery threshold while not charging (the status bar marks the level). */
bool sys_batt_low(void)
{
    int pct = sys_batt_pct();
    return pct >= 0 && pct <= BATT_LOW_PCT && !charging;
}

/* True while the device appears to be on external power (see the file header). */
bool sys_charging(void) { return charging; }

/* Battery level 0..100 from the smoothed voltage, or -1 when there is no reading.
 * The table is a typical single-cell Li-ion discharge curve, interpolated linearly. */
int sys_batt_pct(void)
{
    static const struct { int mv, pct; } curve[] = {
        { 4180, 100 }, { 4100, 92 }, { 4000, 80 }, { 3900, 65 }, { 3800, 48 },
        { 3700, 30 }, { 3600, 15 }, { 3500, 6 }, { 3300, 0 }
    };
    int mv = batt_mv_avg;
    if (mv < BATT_MIN_VALID_MV) return -1;
    if (mv >= curve[0].mv) return 100;
    for (int i = 1; i < ARRAY_N(curve); i++)
        if (mv >= curve[i].mv)
            return curve[i].pct + (mv - curve[i].mv) * (curve[i - 1].pct - curve[i].pct) / (curve[i - 1].mv - curve[i].mv);
    return 0;
}
