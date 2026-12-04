#ifndef LINNET_N58_NATIVE_WAL_LIMITS_H
#define LINNET_N58_NATIVE_WAL_LIMITS_H
/* In-memory transaction capacity. The on-media HEAD contains the complete
 * bitmap and the final sequence, independently of the submitting run size. */
#if defined(LINNET_N58_NATIVE_STORAGE_CANDIDATE) && defined(LINNET_IMAGE_OS)
#define LN_N58_WAL_RUN_PAGES 32u
#else
#define LN_N58_WAL_RUN_PAGES 8u
#endif
#endif
