#ifndef LINNET_N58_ROOT_PREPARE_H
#define LINNET_N58_ROOT_PREPARE_H
#include <stdbool.h>
#include <stdint.h>
/* Initial Root4 preparation from native current evidence. Begin/poll/read alone
 * grant no mutation. Publication is a separate development compile-time gate;
 * no erase or normal installation grant exists here. The separate INITIAL_OS
 * candidate natively reads the exact preallocated OS0 and proposes it without
 * confirmation. It never supplies an execution or healthy acknowledgement.
 * Read selectors return the preparation snapshot; selector5 is the complete
 * PREPUBLICATION boot-block hashes, never a live postpublication readback.
 * Status word11 advertises fixed-candidate observation version1; selector6 is
 * its256-byte immutable read-only report, without Recovery pin admission.
 * Version2 adds selector7 (352-byte provisional R placement proof) and selector8
 * (its exact serialized map), after a fresh read-only FAT capture and independent
 * physical double reads. The resulting private whole-block deny set supplies
 * no write/OPEN/namespace authority. Partial-Root resume retains version1. */
bool ln_n58_root_prepare_begin(unsigned usb_logical_bytes);
void ln_n58_root_prepare_poll(void);
void ln_n58_root_prepare_status(uint32_t out[14]);
bool ln_n58_root_prepare_read(unsigned selector,unsigned offset,uint8_t *out,unsigned bytes);
/* One-shot publication of this lifetime's exact native-generated initial Root.
 * No host-provided record, physical status, address or admission is accepted. */
bool ln_n58_root_prepare_publish(void);
void ln_n58_root_prepare_publication_status(uint32_t out[14]);
#ifdef LINNET_N58_INITIAL_COMMISSION_CANDIDATE
/* Separate fixed native commissioning request. Queued once in SETUP; all
 * storage ownership and NAND work run in the foreground after acknowledgement.
 * No record, address, status, payload or program lease is accepted from USB. */
#define LN_N58_COMMISSION_PENDING UINT32_MAX
#define LN_N58_COMMISSION_REFUSED (UINT32_MAX-1u)
bool ln_n58_root_prepare_commission(void);
void ln_n58_root_prepare_commission_status(uint32_t out[14]);
bool ln_n58_root_prepare_commission_return_ready(void);
#endif
#endif
