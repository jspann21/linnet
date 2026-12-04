#ifndef LINNET_N58_ORIENTATION_FRAME_H
#define LINNET_N58_ORIENTATION_FRAME_H
#include <stdbool.h>
#include <stdint.h>
/* Native-size canvas: 240x320 for upright/inverted, 320x240 for sideways.
 * Every pixel is rotated once, without resampling or bars. Source/destination
 * each contain 76800 RGB565 pixels and must be disjoint. */
bool ln_n58_orientation_frame(const uint16_t source[76800],uint16_t destination[76800],unsigned pose);
struct ln_n58_frame_damage {uint16_t x,y,width,height;};
/* Preserve a complete snapshot and bound exactly the pixels that differ from
 * its previous contents in physical panel coordinates. Zero size means equal. */
bool ln_n58_orientation_frame_damage(const uint16_t source[76800],uint16_t destination[76800],
    unsigned pose,struct ln_n58_frame_damage *damage);
#endif
