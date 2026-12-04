#ifndef LINNET_S5L8720_IRQ_H
#define LINNET_S5L8720_IRQ_H
#include <stdbool.h>
#include <stdint.h>
typedef bool (*ln_s5l8720_irq_handler)(void *context);
struct ln_s5l8720_irq_status {
    uint32_t initialized,error,entries,handled,unhandled,spurious,max_us;
    uint32_t peripheral_id[2],cell_id[2],enabled[2],last_pending[2];
};
/* Native software dispatch, SCTLR.VE=0. Init requires the admitted native VBAR
 * and banked stacks already installed, SVC ARM mode and IRQ/FIQ masked. It
 * masks all peripheral sources, verifies PL192 identity, and leaves CPU masks
 * unchanged. No device-level acknowledgement is invented here. */
bool ln_s5l8720_irq_init(const void *native_vectors);
/* Passive identity/state observation only; does not initialize the VICs. */
bool ln_s5l8720_irq_identify(void);
/* Terminal native handoff: SVC with IRQ/FIQ masked. Retires callbacks only
 * after both controllers report no enabled or software-asserted sources. */
bool ln_s5l8720_irq_shutdown(void);
bool ln_s5l8720_irq_register(unsigned source,ln_s5l8720_irq_handler handler,void *context);
bool ln_s5l8720_irq_enable(unsigned source,bool enabled);
bool ln_s5l8720_irq_software(unsigned source,bool asserted);
void ln_s5l8720_irq_dispatch(void);
void ln_s5l8720_irq_snapshot(struct ln_s5l8720_irq_status *out);
#endif
