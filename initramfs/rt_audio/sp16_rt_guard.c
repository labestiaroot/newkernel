/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * sp16_rt_guard.c - Pure C99 RT affinity, VFPv3 FPSCR, panel/DAC, and SSI guards
 */

#include "sp16_rt_guard.h"

#include <errno.h>
#include <string.h>

static char ascii_tolower(char ch)
{
	if (ch >= 'A' && ch <= 'Z') {
		return (char)(ch + ('a' - 'A'));
	}
	return ch;
}

static int contains_icase(const char *haystack, const char *needle)
{
	size_t h_len;
	size_t n_len;
	size_t i;

	if (haystack == NULL || needle == NULL) {
		return 0;
	}
	n_len = strlen(needle);
	if (n_len == 0U) {
		return 1;
	}
	h_len = strlen(haystack);
	if (h_len < n_len) {
		return 0;
	}

	for (i = 0U; i <= (h_len - n_len); i++) {
		size_t j;
		int matched = 1;
		for (j = 0U; j < n_len; j++) {
			if (ascii_tolower(haystack[i + j]) != ascii_tolower(needle[j])) {
				matched = 0;
				break;
			}
		}
		if (matched != 0) {
			return 1;
		}
	}

	return 0;
}

uint32_t sp16_fpscr_apply_fz_dn(uint32_t fpscr)
{
	return fpscr | SP16_FPSCR_FZ | SP16_FPSCR_DN;
}

#if defined(__arm__) && defined(__VFP_FP__) && !defined(__SOFTFP__)
uint32_t sp16_fpscr_enable_current_thread(void)
{
	uint32_t fpscr = 0U;

	__asm__ __volatile__("vmrs %0, fpscr" : "=r"(fpscr));
	fpscr = sp16_fpscr_apply_fz_dn(fpscr);
	__asm__ __volatile__("vmsr fpscr, %0" : : "r"(fpscr) : "memory");
	__asm__ __volatile__("vmrs %0, fpscr" : "=r"(fpscr));
	return fpscr;
}
#else
uint32_t sp16_fpscr_enable_current_thread(void)
{
	return sp16_fpscr_apply_fz_dn(0U);
}
#endif

uint32_t sp16_irq_affinity_mask_for_name(const char *irq_name)
{
	/*
	 * HAL-04 SMP partitioning:
	 *   Core 3 (0x8): 0-IRQ dedicated ForkJoin DSP worker core
	 *   Core 1 (0x2): Audio & SDMA DMA IRQs (ssi, audmux, audio, ak4458, sdma)
	 *   Core 2 (0x4): Front-panel SPI, MIDI UART2, USB EHCI
	 *   Core 0 (0x1): General, FEC Ethernet, IPU/DRM display (default)
	 *
	 * Names matched here are the v6.12.120 /proc/interrupts LAST-TOKEN
	 * names, which are device names: SSI/SDMA register IRQs with
	 * dev_name() (fsl_ssi.c:1682, imx-sdma.c:2285), giving
	 * "2028000.ssi"/"20ec000.sdma" -- the "ssi"/"sdma" substrings are
	 * therefore REQUIRED (an exact-match list would miss them). The
	 * loop checks Core1 first, so an audio name containing "spi"
	 * (none today) cannot be stolen by Core2; keep that order.
	 */
	static const char *const core1_names[] = {
		"ssi", "audmux", "audio", "ak4458", "sdma",
		/* v6.12.120 MMIO addresses (imx6qdl.dtsi): SSI1/2/3, SDMA,
		 * AUDMUX. Required for the truncated comm matching in
		 * sp16-rt-tune ("irq/71-2028000.s" keeps no "ssi"/"sdma")
		 * and harmless for /proc/interrupts names, which match
		 * by substring either way. */
		"2028000", "202c000", "2030000", "20ec000", "21d8000"
	};
	static const char *const core2_names[] = {
		"ecspi", "2008000", "2010000", "2018000", "uart2", "21e8000",
		"ehci", "ci_hdrc", "2184000", "2184200", "s1r72"
	};
	static const char *const core0_names[] = {
		"fec", "enet", "ipu", "ldb", "drm", "etnaviv"
	};
	size_t i;

	if (irq_name == NULL || irq_name[0] == '\0') {
		return SP16_IRQ_MASK_CORE0;
	}

	for (i = 0U; i < sizeof(core1_names) / sizeof(core1_names[0]); i++) {
		if (contains_icase(irq_name, core1_names[i])) {
			return SP16_IRQ_MASK_CORE1;
		}
	}
	for (i = 0U; i < sizeof(core2_names) / sizeof(core2_names[0]); i++) {
		if (contains_icase(irq_name, core2_names[i])) {
			return SP16_IRQ_MASK_CORE2;
		}
	}
	for (i = 0U; i < sizeof(core0_names) / sizeof(core0_names[0]); i++) {
		if (contains_icase(irq_name, core0_names[i])) {
			return SP16_IRQ_MASK_CORE0;
		}
	}

	return SP16_IRQ_MASK_CORE0;
}

int sp16_rt_check_cyclictest_p99(uint32_t p99_us)
{
	if (p99_us >= SP16_CYCLICTEST_P99_LIMIT_US) {
		return -ERANGE;
	}
	return 0;
}

int sp16_panel_clamp_rgb_frame(uint8_t *tx, size_t len)
{
	size_t i;

	if (tx == NULL || len != SP16_PANEL_FRAME_BYTES) {
		return -EINVAL;
	}

	for (i = 1U; i <= 96U; i++) {
		if (tx[i] > SP16_PANEL_LED_MAX) {
			tx[i] = SP16_PANEL_LED_MAX;
		}
	}

	if (tx[110] < SP16_PANEL_DIM_MIN) {
		tx[110] = SP16_PANEL_DIM_MIN;
	} else if (tx[110] > SP16_PANEL_DIM_MAX) {
		tx[110] = SP16_PANEL_DIM_MAX;
	}

	return 0;
}

int sp16_dac7811_encode_word(uint16_t raw_12bit, uint16_t *out_word)
{
	uint16_t clamped;

	if (out_word == NULL || raw_12bit > SP16_DAC7811_MAX_RAW) {
		return -EINVAL;
	}

	clamped = raw_12bit;
	if (clamped < SP16_DAC7811_MIN) {
		clamped = SP16_DAC7811_MIN;
	} else if (clamped > SP16_DAC7811_MAX) {
		clamped = SP16_DAC7811_MAX;
	}

	*out_word = (uint16_t)(SP16_DAC7811_CMD_WRITE | clamped);
	return 0;
}

int sp16_ssi_validate_teardown_order(const char *const *devs, size_t count)
{
	static const char *const expected[SP16_SSI_TEARDOWN_COUNT] = {
		"pcmC1D1c",
		"pcmC1D1p",
		"pcmC1D0c",
		"pcmC1D0p",
		"pcmC0D0p"
	};
	size_t i;

	if (devs == NULL || count != SP16_SSI_TEARDOWN_COUNT) {
		return -EINVAL;
	}

	for (i = 0U; i < SP16_SSI_TEARDOWN_COUNT; i++) {
		if (devs[i] == NULL || strcmp(devs[i], expected[i]) != 0) {
			return -EINVAL;
		}
	}

	return 0;
}

int sp16_modules_has_galcore(const char *proc_modules_text)
{
	const char *p;

	if (proc_modules_text == NULL) {
		return 0;
	}

	p = proc_modules_text;
	while (*p != '\0') {
		const char *line_end;
		const char *tok;
		const char *tok_end;
		size_t tok_len;

		line_end = strchr(p, '\n');
		if (line_end == NULL) {
			line_end = p + strlen(p);
		}

		tok = p;
		while (tok < line_end && (*tok == ' ' || *tok == '\t' || *tok == '\r')) {
			tok++;
		}

		if (tok < line_end) {
			tok_end = tok;
			while (tok_end < line_end &&
			       *tok_end != ' ' && *tok_end != '\t' && *tok_end != '\r') {
				tok_end++;
			}
			tok_len = (size_t)(tok_end - tok);
			if (tok_len == 7U && strncmp(tok, "galcore", 7U) == 0) {
				return 1;
			}
		}

		p = (*line_end == '\n') ? (line_end + 1) : line_end;
	}

	return 0;
}

static int starts_with_icase(const char *s, const char *prefix)
{
	size_t i = 0U;

	while (prefix[i] != '\0') {
		if (s[i] == '\0' || ascii_tolower(s[i]) != ascii_tolower(prefix[i])) {
			return 0;
		}
		i++;
	}
	return 1;
}

static int has_dir_token_icase(const char *path, const char *dir_prefix,
			       const char *name_prefix)
{
	size_t d_len;
	size_t p_len;
	size_t i;

	if (path == NULL || dir_prefix == NULL || name_prefix == NULL) {
		return 0;
	}
	d_len = strlen(dir_prefix);
	p_len = strlen(path);
	if (d_len == 0U || p_len < d_len) {
		return 0;
	}

	for (i = 0U; i <= (p_len - d_len); i++) {
		if (starts_with_icase(path + i, dir_prefix) != 0) {
			const char *q = path + i + d_len;
			while (*q == '/') {
				q++;
			}
			if (starts_with_icase(q, name_prefix) != 0) {
				return 1;
			}
		}
	}

	return 0;
}

uint16_t sp16_dac7811_clamp_code(uint32_t raw_code)
{
	if (raw_code < SP16_DAC7811_MIN_CODE) {
		return (uint16_t)SP16_DAC7811_MIN_CODE;
	}
	if (raw_code > SP16_DAC7811_MAX_CODE) {
		return (uint16_t)SP16_DAC7811_MAX_CODE;
	}
	return (uint16_t)raw_code;
}

int sp16_dac7811_encode_clamped_word(uint32_t raw_code, uint16_t *out_word)
{
	uint16_t clamped;

	if (out_word == NULL) {
		return -1;
	}

	clamped = sp16_dac7811_clamp_code(raw_code);
	*out_word = (uint16_t)(SP16_DAC7811_CMD_WRITE_LOAD | clamped);
	return 0;
}

int sp16_dac7811_validate_slew_ms(uint32_t slew_ms)
{
	if (slew_ms < SP16_DAC7811_SLEW_MIN_MS) {
		return -1;
	}
	return 0;
}

int sp16_dsf_validate_relay_gpio_state(int pin133_value, int factory_test_unlocked)
{
	if (pin133_value == 0) {
		return 0;
	}
	if (pin133_value == 1 && factory_test_unlocked != 0) {
		return 0;
	}
	return -1;
}

static int has_forbidden_sysfs_backlight(const char *path)
{
	static const char sys_class_dir[] = "/sys/class/";
	static const char bl_tok[] = "backlight";
	size_t d_len = sizeof(sys_class_dir) - 1U;
	size_t t_len = sizeof(bl_tok) - 1U;
	size_t p_len = strlen(path);
	size_t i;

	if (p_len < d_len) {
		return 0;
	}

	for (i = 0U; i <= (p_len - d_len); i++) {
		if (starts_with_icase(path + i, sys_class_dir) != 0) {
			const char *q = path + i + d_len;
			while (*q == '/') {
				q++;
			}
			if (starts_with_icase(q, bl_tok) != 0) {
				q += t_len;
				if (*q == '/') {
					while (*q == '/') {
						q++;
					}
					if (starts_with_icase(q, bl_tok) != 0) {
						return 1;
					}
				}
			}
		}
	}

	return 0;
}

int sp16_dsf_is_forbidden_device_path(const char *path)
{
	static const char *const dev_blocked[] = {
		"mtd",
		"ubi",
		"mmcblk0",
		"subucom_spi0.0",
		"ttymxc1"
	};
	size_t i;

	if (path == NULL || path[0] == '\0') {
		return 1;
	}
	if (strstr(path, "..") != NULL) {
		return 1;
	}
	if (contains_icase(path, "gpiodrv") != 0) {
		return 1;
	}
	if (contains_icase(path, "watchdog") != 0) {
		return 1;
	}
	if (has_forbidden_sysfs_backlight(path) != 0) {
		return 1;
	}
	for (i = 0U; i < sizeof(dev_blocked) / sizeof(dev_blocked[0]); i++) {
		if (has_dir_token_icase(path, "/dev/", dev_blocked[i]) != 0) {
			return 1;
		}
	}

	return 0;
}

int32_t sp16_dsf_apply_phase_negate(int32_t sample)
{
	if (sample == INT32_MIN) {
		return INT32_MAX;
	}
	return -sample;
}
