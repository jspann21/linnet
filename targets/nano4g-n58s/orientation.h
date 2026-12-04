#ifndef LINNET_N58_ORIENTATION_H
#define LINNET_N58_ORIENTATION_H
#include <stdbool.h>
#include <stdint.h>
/* Relative device pose runs clockwise from screen upright and uses the
 * sensor's board orientation. The presentation owner applies pose changes. */
enum ln_n58_orientation {LN_N58_UPRIGHT,LN_N58_WHEEL_LEFT,LN_N58_INVERTED,LN_N58_WHEEL_RIGHT};
enum ln_n58_face {LN_N58_FACE_UNKNOWN,LN_N58_FACE_EDGE,LN_N58_FACE_UP,LN_N58_FACE_DOWN};
struct ln_n58_orientation_state {
    uint32_t current,candidate,face,locked,changes,samples,rejected;
    uint32_t candidate_since,candidate_samples,last_sample;
    bool have_sample,have_candidate;
};
void ln_n58_orientation_init(struct ln_n58_orientation_state *state);
void ln_n58_orientation_lock(struct ln_n58_orientation_state *state,bool locked);
/* Consume fresh normal +/-2g LIS302DL samples only, with wrapping microseconds.
 * Screen-plane gravity supports a backward reading tilt. Near-flat face
 * classification has entry/exit hysteresis and keeps the last accepted pose.
 * Invalid/stale, dynamic, face-up/down or ambiguous diagonal samples abandon
 * the candidate and retain the last accepted pose. Duplicates never add dwell.
 * True means the accepted pose changed; the presentation owner decides when
 * to apply it. Lock/unlock both require a new stable candidate afterwards. */
bool ln_n58_orientation_sample(struct ln_n58_orientation_state *state,uint32_t now,
                                uint32_t timestamp,const int8_t xyz[3],bool valid);
#endif
