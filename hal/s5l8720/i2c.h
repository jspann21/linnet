#ifndef LINNET_S5L8720_I2C_H
#define LINNET_S5L8720_I2C_H
#include <stdbool.h>
#include <stdint.h>
struct ln_s5l8720_i2c_status {
    uint32_t phase,error,transactions,failures,completed,elapsed_us,max_elapsed_us;
    uint32_t hardware_status,restore_mask;
};
/* One executive owner, I2C0 only. Reads/writes include a register pointer.
 * Device register policy belongs to the board/part driver. No calls from IRQ.
 * A failed cleanup retains ownership and clocks until explicit recovery; the
 * engine never pulses GPIO, touches PMU rails, or stops an inherited transfer. */
bool ln_s5l8720_i2c_read(uint8_t slave,uint8_t reg,uint8_t *out,uint32_t bytes);
bool ln_s5l8720_i2c_write(uint8_t slave,uint8_t reg,const uint8_t *data,uint32_t bytes);
bool ln_s5l8720_i2c_recover(void);
bool ln_s5l8720_i2c_active(void);
void ln_s5l8720_i2c_snapshot(struct ln_s5l8720_i2c_status *out);
#endif
