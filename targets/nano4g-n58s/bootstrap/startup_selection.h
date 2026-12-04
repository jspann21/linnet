#ifndef LINNET_N58_STARTUP_SELECTION_H
#define LINNET_N58_STARTUP_SELECTION_H

/* Words 13 through 15 of the existing loader return record. The loader
 * clears the record on entry, then publishes these words before entering R.
 * Recovery consumes them before it can admit a native storage owner. */
#define LN_N58_STARTUP_MAGIC 0x31534e4cu
#define LN_N58_RETURN_TAG 0x32524e4cu
#define LN_N58_RETURN_APPLE 0x50414e4cu
#define LN_N58_STARTUP_RECOVERY 5u
#define LN_N58_STARTUP_CLOSED_MASK (0x05u | (1u << (LN_N58_STARTUP_RECOVERY - 1u)))
#define LN_N58_STARTUP_TARGET 1285u

#endif
