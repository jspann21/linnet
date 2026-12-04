#ifndef LINNET_N58_HARDWARE_H
#define LINNET_N58_HARDWARE_H
/* Target policy only. ARM926 IRAM hashing and Classic runtime power/clock
 * transitions are not admitted on ARM1176. Native build/installer gates stay
 * closed while the target's remaining hardware drivers are implemented. */
#define LINNET_BOOT_HASH_IRAM 0
#define LINNET_DISPLAY_SERVICE_PAIRS 256u
#define LINNET_RUNTIME_POWER_POLICY 0
#if defined(LINNET_AUDIO)
#define LINNET_HEADPHONE_CLICKER 1
#endif
#endif
