#ifndef LINNET_S5L8720_INPUT_H
#define LINNET_S5L8720_INPUT_H
#include "targets/nano4g-n58s/orientation.h"
/* Accepted sensor pose only. Presentation must apply it at its own frame
 * boundary; neither this snapshot nor a fresh sample proves screen rotation. */
void ln_n58_input_orientation_snapshot(struct ln_n58_orientation_state *out);
void ln_n58_input_rotation_lock(bool locked);
#endif
