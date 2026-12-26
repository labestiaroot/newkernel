#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only
"""Exercise the IPU display driver's planes and frame counter in a trusted Linux 6.12.120 tree.

Run python3 tests/ipu-planes.py [--case NAME] [--runs N] PATH/TO/linux-6.12.120.
The driver's functions, the DRM layer's frame counter and Linux's handling of a
level interrupt run unchanged against a model of the display controller: its
picture channels, its overlay blender and its end-of-frame interrupt. The parts
of the interrupt core around that are short stand-ins. After every frame the
model checks the addresses, sizes, pixel layouts, colour conversion, colour
matrix, colour key and blending that the driver has set up, and that the app
hears of its picture neither early nor late. Nothing here says how the real controller answers.
Not covered: bursts, how the FIFOs fill, panel and clock set-up, the tiling units of
newer chips, most work on two processors at once, and system suspend.
"""
import argparse
import subprocess
import tempfile
from pathlib import Path

GPU = "drivers/gpu"
VBLANK = (
    "static bool\ndrm_get_last_vbltimestamp(struct drm_device *dev, unsigned int pipe,\n\t\t\t  ktime_t *tvblank, bool in_vblank_irq);",
    "static struct drm_vblank_crtc *\ndrm_vblank_crtc(",
    "struct drm_vblank_crtc *\ndrm_crtc_vblank_crtc(",
    "static void store_vblank(",
    "static u32 drm_max_vblank_count(",
    "static u32 drm_vblank_no_hw_counter(",
    "static u32 __get_vblank_counter(",
    "static void drm_reset_vblank_timestamp(",
    "static void drm_update_vblank_count(",
    "static void __disable_vblank(",
    "void drm_vblank_disable_and_save(",
    "static void vblank_disable_fn(",
    "static bool\ndrm_crtc_get_last_vbltimestamp(",
    "static bool\ndrm_get_last_vbltimestamp(struct drm_device *dev, unsigned int pipe,\n\t\t\t  ktime_t *tvblank, bool in_vblank_irq)\n{",
    "static u64 drm_vblank_count_and_time(",
    "u64 drm_crtc_vblank_count_and_time(",
    "static void send_vblank_event(",
    "void drm_crtc_send_vblank_event(",
    "static int __enable_vblank(",
    "static int drm_vblank_enable(",
    "int drm_vblank_get(",
    "int drm_crtc_vblank_get(",
    "void drm_vblank_put(",
    "void drm_crtc_vblank_put(",
    "void drm_crtc_vblank_off(",
    "void drm_crtc_vblank_reset(",
    "void drm_crtc_vblank_on_config(",
    "void drm_crtc_vblank_on(",
    "static void drm_handle_vblank_events(",
    "bool drm_handle_vblank(",
    "bool drm_crtc_handle_vblank(",
)
PLANE = (
    "struct ipu_plane_state {",
    "static struct drm_plane_state *\nipu_plane_duplicate_state(",
    "static int ipu_plane_atomic_set_property(",
    "static int ipu_plane_atomic_get_property(",
    "static s32 ipu_plane_key(",
    "static unsigned int ipu_src_rect_width(",
    "static const uint32_t ipu_plane_all_formats[] = {",
    "static const uint32_t ipu_plane_rgb_formats[] = {",
    "static inline unsigned long\ndrm_plane_state_to_eba(",
    "static inline unsigned long\ndrm_plane_state_to_ubo(",
    "static inline unsigned long\ndrm_plane_state_to_vbo(",
    "static bool ipu_plane_separate_alpha(",
    "static void ipu_plane_enable(",
    "void ipu_plane_disable(",
    "void ipu_plane_disable_deferred(",
    "static int ipu_plane_atomic_check(",
    "static void ipu_plane_atomic_disable(",
    "static int ipu_chan_assign_axi_id(",
    "static void ipu_calculate_bursts(",
    "static void ipu_plane_atomic_update(",
    "bool ipu_plane_blends_alike(",
    "void ipu_plane_settle(",
    "bool ipu_plane_other_picture(",
    "bool ipu_plane_turns(",
    "bool ipu_plane_atomic_update_pending(",
)
CRTC = (
    "struct ipu_crtc {",
    "static inline struct ipu_crtc *to_ipu_crtc(",
    "static void ipu_crtc_atomic_enable(",
    "static void ipu_crtc_disable_planes(",
    "static void ipu_crtc_atomic_disable(",
    "static int ipu_enable_vblank(",
    "static void ipu_disable_vblank(",
    "static bool ipu_get_vblank_timestamp(",
    "static irqreturn_t ipu_irq_time(",
    "static irqreturn_t ipu_irq_handler(",
    "static int ipu_crtc_atomic_check(",
    "static void ipu_crtc_set_colours(",
    "static int ipu_crtc_overlay_starts(", "static int ipu_crtc_time(",
    "static void ipu_crtc_hold_blender(",
    "static void ipu_crtc_atomic_begin(",
    "static int ipu_frames_ended(", "static void ipu_crtc_atomic_flush(",
)
CHIP = (
    "void mask_irq(",
    "void unmask_irq(",
    "static void cond_unmask_irq(",
    "static inline void mask_ack_irq(",
    "static void __irq_disable(struct irq_desc *desc, bool mask)\n{",
    "void irq_disable(",
    "void irq_enable(",
    "void handle_level_irq(",
)
CASES = ("flips", "ask", "restart", "rest", "mode", "late", "race", "twice", "close", "told", "alpha", "blend", "move", "soon", "looks", "cursor", "pan", "size", "edge",
         "blind", "colour", "formats", "matrix", "tint", "curve", "key", "random")


def piece(path, first, last=None):
    source = path.read_text()
    start = source.index(first)
    if last is None:
        last = "\n};" if first.endswith("= {") or first.startswith("struct") and "(" not in first else "\n}"
        last = ";" if first.endswith(";") else last
    end = source.index(last, start) + len(last)
    line = source.count("\n", 0, start) + 1
    return f'#line {line} "{path.name}"\n{source[start:end]}\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("linux", type=Path)
    parser.add_argument("--case", action="append", choices=CASES)
    parser.add_argument("--runs", type=int, default=2000, help="random sequences")
    args = parser.parse_args()
    linux = args.linux.resolve()
    gpu, driver = linux / GPU, linux / GPU / "drm/imx/ipuv3"
    failed = []
    with tempfile.TemporaryDirectory(prefix="ipu-planes-") as scratch:
        root = Path(scratch)
        cpmem, common = gpu / "ipu-v3/ipu-cpmem.c", gpu / "ipu-v3/ipu-common.c"
        colours = "".join(piece(cpmem, line) for line in cpmem.read_text().splitlines()
                          if line.startswith("static const struct ipu_rgb def_"))
        headers = linux / "include"
        (root / "types.h").write_text(
            piece(headers / "drm/drm_fourcc.h", "struct drm_format_info {") +
            piece(headers / "drm/drm_vblank.h", "struct drm_pending_vblank_event {") +
            piece(headers / "drm/drm_vblank.h", "struct drm_vblank_crtc_config {") +
            piece(headers / "drm/drm_vblank.h", "struct drm_vblank_crtc {") +
            piece(headers / "uapi/linux/fb.h", "struct fb_bitfield {") +
            piece(headers / "video/imx-ipu-v3.h", "struct ipu_rgb {") +
            piece(headers / "video/imx-ipu-v3.h", "enum ipu_color_space {", "\n};"))
        (root / "plane.h").write_text(piece(driver / "ipuv3-plane.h", "struct ipu_plane {"))
        (root / "layer.h").write_text(
            piece(gpu / "drm/drm_fourcc.c", "const struct drm_format_info *__drm_format_info(") +
            piece(gpu / "drm/drm_fourcc.c", "const struct drm_format_info *drm_format_info(") +
            piece(gpu / "drm/drm_rect.c", "static u32 clip_scaled(") +
            piece(gpu / "drm/drm_rect.c", "bool drm_rect_clip_scaled(") +
            piece(headers / "drm/drm_color_mgmt.h", "static inline int drm_color_lut_size(") +
            piece(gpu / "drm/drm_color_mgmt.c", "int drm_color_lut_check(") +
            piece(gpu / "drm/drm_internal.h", "static inline bool drm_vblank_passed(") +
            "".join(piece(gpu / "drm/drm_vblank.c", name) for name in VBLANK) +
            piece(cpmem, "#define IPU_CPMEM_WORD(", "IPU_FIELD_DEC_SEL2\tIPU_CPMEM_WORD(1, 150, 1)") +
            piece(cpmem, "int ipu_cpmem_set_format_rgb(") + colours +
            piece(cpmem, "int ipu_cpmem_set_fmt(") +
            piece(cpmem, "void ipu_cpmem_set_yuv_planar_full(") +
            piece(common, "enum ipu_color_space ipu_drm_fourcc_to_colorspace(") +
            piece(gpu / "ipu-v3/ipu-dp.c", "#define DP_SYNC 0", "EXPORT_SYMBOL_GPL(ipu_dp_put);") +
            piece(gpu / "ipu-v3/ipu-dp.c", "int ipu_dp_init("))
        generic = linux / "kernel/irq/generic-chip.c"
        (root / "irq.h").write_text(
            piece(gpu / "ipu-v3/ipu-prv.h", "#define IPU_INT_CTRL(", "\n") +
            piece(gpu / "ipu-v3/ipu-prv.h", "#define IPU_INT_STAT(", "\n") +
            piece(headers / "video/imx-ipu-v3.h", "enum ipu_channel_irq {", "\n};") +
            piece(gpu / "ipu-v3/ipu-prv.h", "#define IPU_SRM_PRI2", "\n") +
            piece(gpu / "ipu-v3/ipu-prv.h", "#define IPU_SRM_STAT", "\n") +
            piece(gpu / "ipu-v3/ipu-prv.h", "#define DP_S_SRM_STAT", "\n") +
            piece(gpu / "ipu-v3/ipu-prv.h", "#define DP_S_SRM_MODE_MASK", "DP_S_SRM_MODE_NOW\t\t(0x3 << 3)\n"[:-1]) +
            piece(gpu / "ipu-v3/ipu-prv.h", "#define DP_S_SRM_MODE_NEXT_FRAME", "\n"))
        (root / "chip.h").write_text(
            "".join(piece(generic, f"void irq_gc_{name}(") for name in ("ack_set_bit", "mask_set_bit", "mask_clr_bit")) +
            "".join(piece(linux / "kernel/irq/chip.c", name) for name in CHIP) +
            piece(linux / "kernel/irq/resend.c", "int check_irq_resend(") +
            "".join(piece(common, name) for name in
                    ("void ipu_srm_dp_update(", "void ipu_srm_dp_hold(", "bool ipu_idmac_irq_pending(",
                     "static void ipu_irq_handle(", "static void ipu_irq_enable(", "static int ipu_irq_init(")
                    if name in common.read_text()))
        (root / "request.h").write_text(piece(driver / "ipuv3-crtc.c", "\tirq_set_status_flags(", "\n"))
        (root / "driver.h").write_text(
            piece(gpu / "ipu-v3/ipu-di.c", "struct ipu_di {") +
            piece(gpu / "ipu-v3/ipu-di.c", "int ipu_di_enable(") +
            piece(driver / "ipuv3-plane.c", "#define IPU_COLORKEY_ON", "\n") +
            piece(driver / "ipuv3-plane.c", PLANE[0]) +
            piece(driver / "ipuv3-plane.c", "static inline struct ipu_plane_state *\nto_ipu_plane_state(") +
            piece(driver / "ipuv3-plane.c", "static inline struct ipu_plane *to_ipu_plane(") +
            "".join(piece(driver / "ipuv3-plane.c", name) for name in PLANE[1:] if name in (driver / "ipuv3-plane.c").read_text()) +
            "".join(piece(driver / "ipuv3-crtc.c", name) for name in CRTC if name in (driver / "ipuv3-crtc.c").read_text()) +
            piece(driver / "imx-drm-core.c", "static void imx_drm_atomic_commit_tail("))
        subprocess.run(["cc", "-std=gnu11", "-O1", "-g", "-fwrapv", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
                        "-Wno-unused-function", "-Wno-sign-compare", "-Wno-missing-field-initializers",
                        "-Wno-unused-const-variable", "-fsanitize=undefined", "-fno-sanitize-recover=all",
                        "-I", root, "-I", linux / "include/uapi/drm",
                        Path(__file__).resolve().with_suffix(".c"), "-o", "check", "-lm"], cwd=root, check=True)
        for case in args.case or CASES:
            if subprocess.run(["./check", case, str(args.runs)], cwd=root, timeout=120).returncode:
                failed.append(case)
    if failed:
        raise SystemExit("FAILED: " + ", ".join(failed))


if __name__ == "__main__":
    main()
