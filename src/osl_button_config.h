/* Adds the face buttons to the ones Refined's Button Config offers for Evade. Classic has no Evade. */
#ifndef OSL_BUTTON_CONFIG_H
#define OSL_BUTTON_CONFIG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define OSL_EVADE_BUTTONS_ORIGINAL 0xf0 /* a bit per button code: L1, R1, L2, R2 */
#define OSL_EVADE_BUTTONS_WIDENED 0xff  /* and Circle, Cross, Square, Triangle */

/* The offset of Evade's button list in the image, or 0 with `error` set unless the menu's selector is there exactly once
 * and unchanged. */
uint64_t osl_find_evade_buttons(const unsigned char *image, uint64_t size, char *error, size_t error_size);
/* Widens the list; 0 with `error` set and nothing written when it is not found. */
int osl_apply_evade_buttons(unsigned char *image, uint64_t size, char *error, size_t error_size);

#ifdef __cplusplus
}
#endif

#endif
