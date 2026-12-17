/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16_rt_guard.h - SP-16 Mainline 6.12 PREEMPT_RT audio/panel/IRQ guards
 *
 * Implements VFPv3 FPSCR FZ|DN enablement, deterministic SMP IRQ affinity
 * mapping, cyclictest p99 latency gating, panel RGB LED clamping, DAC7811
 * framing, RED-09 slave-first SSI teardown validation, and galcore absence.
 */

#ifndef SP16_RT_GUARD_H
#define SP16_RT_GUARD_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define SP16_FPSCR_FZ               (1U << 24)
#define SP16_FPSCR_DN               (1U << 25)
#define SP16_FPSCR_FZ_DN            (SP16_FPSCR_FZ | SP16_FPSCR_DN)

#define SP16_IRQ_MASK_CORE0         0x1U
#define SP16_IRQ_MASK_CORE1         0x2U
#define SP16_IRQ_MASK_CORE2         0x4U
#define SP16_IRQ_MASK_CORE3         0x8U

#define SP16_CYCLICTEST_P99_LIMIT_US 150U

#define SP16_PANEL_FRAME_BYTES      128U
#define SP16_PANEL_LED_MAX          74U
#define SP16_PANEL_DIM_MIN          1U
#define SP16_PANEL_DIM_MAX          4U

#define SP16_DAC7811_MIN            4U
#define SP16_DAC7811_MAX            3276U
#define SP16_DAC7811_MAX_RAW        4095U
#define SP16_DAC7811_CMD_WRITE      0x1000U

#define SP16_DAC7811_MIN_CODE       4U
#define SP16_DAC7811_MAX_CODE       3276U
#define SP16_DAC7811_CMD_WRITE_LOAD 0x1000U
#define SP16_DAC7811_SLEW_MIN_MS    50U
#define SP16_DSF_NET_LAG_SAMPLES    36U
#define SP16_DSF_PHASE_INVERTED     (-1)

#define SP16_SSI_TEARDOWN_COUNT     5U

uint32_t sp16_fpscr_apply_fz_dn(uint32_t fpscr);
uint32_t sp16_fpscr_enable_current_thread(void);

uint32_t sp16_irq_affinity_mask_for_name(const char *irq_name);
int sp16_rt_check_cyclictest_p99(uint32_t p99_us);

int sp16_panel_clamp_rgb_frame(uint8_t *tx, size_t len);
int sp16_dac7811_encode_word(uint16_t raw_12bit, uint16_t *out_word);
int sp16_ssi_validate_teardown_order(const char *const *devs, size_t count);
int sp16_modules_has_galcore(const char *proc_modules_text);

uint16_t sp16_dac7811_clamp_code(uint32_t raw_code);
int sp16_dac7811_encode_clamped_word(uint32_t raw_code, uint16_t *out_word);
int sp16_dac7811_validate_slew_ms(uint32_t slew_ms);
int sp16_dsf_validate_relay_gpio_state(int pin133_value, int factory_test_unlocked);
int sp16_dsf_is_forbidden_device_path(const char *path);
int32_t sp16_dsf_apply_phase_negate(int32_t sample);

#ifdef __cplusplus
}
#endif

#endif /* SP16_RT_GUARD_H */
