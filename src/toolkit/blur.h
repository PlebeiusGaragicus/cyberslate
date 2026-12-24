#ifndef CYBERSLATE_BLUR_H
#define CYBERSLATE_BLUR_H
#include <stddef.h>

/* SRC (the panel's size in greys, rows SSTRIDE apart; SRC_INV: 0 is white) blurred as the quick-settings panel's
 * backdrop is (8×8 blocks scaled back up), washed toward white by FADE (0–255): W × H fb bytes, malloc'd */
unsigned char *blur_backdrop(const unsigned char *src, size_t sstride, int src_inv, int fade);
/* its two halves, for a caller that samples before it draws: a malloc'd BW × BH block per 8×8 pixels (NULL: no memory),
 * then those blocks (smoothed in place) spread over OUT (W × H fb bytes) from row Y_FROM down */
unsigned short *blur_blocks(const unsigned char *src, size_t sstride, int inv, int *bw, int *bh);
void blur_spread(unsigned short *small, int bw, int bh, int fade, unsigned char *out, int y_from);
#endif
