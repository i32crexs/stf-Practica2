#include <math.h>
#include "sensor_model.h"

bool chg_update(chg_detector_t *d, int16_t now_centi, int16_t delta_centi)
{
    int diff = (int)now_centi - (int)d->last;
    if (diff < 0) diff = -diff;

    if (!d->have || diff >= delta_centi)
    {
        d->have = true;
        d->last = now_centi;
        return true;
    }
    return false;
}

int16_t sim_temp_centi(uint32_t t_ms)
{
    double t = (double)t_ms / 1000.0;
    double v = 25.0
             + 4.0 * sin(t / 14.0)          /* deriva lenta                 */
             + 0.8 * sin(t / 2.3)           /* rizado                       */
             + ((((uint32_t)t) % 97u) < 3u ? 3.5 : 0.0);   /* pico cada ~97 s */
    return (int16_t)lround(v * 100.0);
}

uint16_t sim_lsb_from_centi(int16_t centi)
{
    double tk = (double)centi / 100.0 + 273.15;
    double r = 10000.0 * exp(3950.0 * (1.0 / tk - 1.0 / 298.15));
    double lsb = 4095.0 * 10000.0 / (10000.0 + r);
    if (lsb < 0) lsb = 0;
    if (lsb > 4095) lsb = 4095;
    return (uint16_t)lround(lsb);
}

uint16_t median3_u16(uint16_t a, uint16_t b, uint16_t c)
{
    if (a > b) { uint16_t t = a; a = b; b = t; }
    if (b > c) { uint16_t t = b; b = c; c = t; }
    if (a > b) { b = a; }
    return b;
}
