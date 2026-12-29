/* SPDX-License-Identifier: GPL-3.0-only
 *
 * What an online career needs before GT7 01.710.000 can take it over.
 *
 * A newer GT7 wrote it (1.72, 1.73): GT7 only ever adds fields at the end of a
 * structure, so each of its records is read as 1.71 reads it, and what is
 * behind that is left out. So is everything about cars that 1.71 does not
 * have. All the rest stays byte for byte as it is.
 *
 * Styles that do not fit the cars: a car names its style (paint, wheels, aero)
 * by number, and GT7 does not look whether it is one for that car. Offline
 * play writes its styles into the online save, but not its cars; when cars were
 * sold there, the numbers in the online save's own cars are wrong. Such a car
 * gets the style it had in the first copy of the online save, or a plain one.
 */
#pragma once

#include "career.h"

typedef struct
{
    char newer[128];       /* the records that a newer GT7 wrote; empty: none, nothing was converted */
    unsigned cars;         /* that come over; 0 when the garage was not looked at */
    unsigned cars_out;     /* unknown to 1.71 */
    unsigned books_out;    /* menu books unknown to 1.71 */
    unsigned level_from;   /* the collector level when it was above the highest of 1.71, else 0 */
    unsigned styles_first; /* cars that got their style from the first copy */
    unsigned styles_plain; /* cars that got a plain one */
    uint8_t *made[32];     /* the new bodies; online points into them */
    size_t made_count;
    uint8_t *first; /* what the records of the first copy point into; freed with the rest */
} gt7_fit;

/* Changes online so that GT7 1.71 takes it; its records then point into fit,
 * which has to live as long. first: the first copy of the online save, or
 * NULL. Returns -1 with a reason when a newer save is of a kind that was never
 * looked at, or when something in it does not add up; online is not to be used
 * then. A save of 1.71 whose styles fit is not touched. */
int gt7_fit_career(gt7_records *online, const gt7_records *first, gt7_fit *fit, char *err, size_t errlen);
void gt7_fit_free(gt7_fit *fit);
