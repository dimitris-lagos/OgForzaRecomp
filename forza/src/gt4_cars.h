/*
 * gt4_cars.h - cars drawn the way Gran Turismo 4 draws them (gt4_cars.c).
 *
 * Both are called around the title's CarRender_DrawPieces (0x21ABF0) by its
 * wrapper in recomp_manual.c, with the registers and stack of its entry saved.
 */
#ifndef FORZA_GT4_CARS_H
#define FORZA_GT4_CARS_H

#include <stdint.h>

extern int gt4_cars_read;       /* below 0: read FZ_GT4_CARS again */

/* Before the title's function. 0: nothing to do for this car. */
int  gt4_cars_before(uint32_t car, uint32_t material);
/* After it, when gt4_cars_before() gave 1. */
void gt4_cars_after(uint32_t car, uint32_t material, uint32_t pass, uint32_t section);

/* The register combiners (60 dwords of a pixel shader definition) of a body
 * shader, changed for one kind of piece; 0 when they are not the ones known. */
#define GT4_SHADERS   3         /* day, day of the other cars, night */
#define GT4_DULL      0u        /* mirrors nothing */
#define GT4_SCALED    1u        /* mirrors as strongly as the picture's alpha says */
#define GT4_FULL      2u        /* mirrors at full strength */
#define GT4_ALPHA     4u        /* puts out the picture's alpha, for a test */
int gt4_cars_combiners(uint32_t *def, int shader, uint32_t kind);

#endif
