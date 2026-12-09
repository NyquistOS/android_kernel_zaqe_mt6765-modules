// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2024 MediaTek Inc.
 * Modified for ILI9806E (zaqe,p30-panel) based on LK implementation
 */

#include <drm/drm_mipi_dsi.h>
#include <drm/drm_panel.h>
#include <drm/drm_modes.h>
#include <drm/drm_device.h>

#include <linux/backlight.h>
#include <linux/delay.h>
#include <linux/gpio/consumer.h>

#include <video/mipi_display.h>
#include <video/of_videomode.h>
#include <video/videomode.h>

#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/of_graph.h>
#include <linux/platform_device.h>

#define CONFIG_MTK_PANEL_EXT
#if defined(CONFIG_MTK_PANEL_EXT)
#include "../mediatek/mediatek_v2/mtk_panel_ext.h"
#include "../mediatek/mediatek_v2/mtk_drm_graphics_base.h"
#endif

struct lcm {
    struct device *dev;
    struct drm_panel panel;
    struct backlight_device *backlight;
    struct gpio_desc *reset_gpio;

    bool prepared;
    bool enabled;
    bool inited;   /* full HW reset+init done once; subsequent wakes use sleep-out only */
    int error;
};

#define lcm_dcs_write_seq_static(ctx, seq...) \
({\
    static const u8 d[] = { seq };\
    lcm_dcs_write(ctx, d, ARRAY_SIZE(d));\
})

static inline struct lcm *panel_to_lcm(struct drm_panel *panel)
{
    return container_of(panel, struct lcm, panel);
}

static void lcm_dcs_write(struct lcm *ctx, const void *data, size_t len)
{
    struct mipi_dsi_device *dsi = to_mipi_dsi_device(ctx->dev);
    ssize_t ret;
    char *addr;

    if (ctx->error < 0)
        return;

    addr = (char *)data;
    if ((int)*addr < 0xB0)
        ret = mipi_dsi_dcs_write_buffer(dsi, data, len);
    else
        ret = mipi_dsi_generic_write(dsi, data, len);
        
    if (ret < 0) {
        dev_info(ctx->dev, "error %zd writing seq: %ph\n", ret, data);
        ctx->error = ret;
    }
}

static void lcm_panel_init(struct lcm *ctx)
{
    pr_info("%s+\n", __func__);
    
    /* Full hardware reset. Runs ONLY on the first kernel prepare (see lcm_prepare):
     * ordinary wake from sleep uses sleep-out only and never resets, so these
     * conservative LK-matching delays are off the hot path. */
    ctx->reset_gpio = devm_gpiod_get(ctx->dev, "reset", GPIOD_OUT_HIGH);
    if (!IS_ERR(ctx->reset_gpio)) {
        gpiod_set_value(ctx->reset_gpio, 1);
        msleep(50);
        gpiod_set_value(ctx->reset_gpio, 0);
        msleep(50);
        gpiod_set_value(ctx->reset_gpio, 1);
        msleep(120);
        devm_gpiod_put(ctx->dev, ctx->reset_gpio);
    } else {
        dev_warn(ctx->dev, "Failed to get reset GPIO, skipping hard reset\n");
    }

    /* ILI9806E P30-Panel DCS Initialization from LK init_setting */
    lcm_dcs_write_seq_static(ctx, 0xFF, 0xFF, 0x98, 0x06, 0x04, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x08, 0x10);
    lcm_dcs_write_seq_static(ctx, 0x21, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x30, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x31, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x40, 0x14);
    lcm_dcs_write_seq_static(ctx, 0x41, 0x55);
    lcm_dcs_write_seq_static(ctx, 0x42, 0x02);
    lcm_dcs_write_seq_static(ctx, 0x43, 0x83);
    lcm_dcs_write_seq_static(ctx, 0x44, 0x89);
    lcm_dcs_write_seq_static(ctx, 0x45, 0xD8);
    lcm_dcs_write_seq_static(ctx, 0x50, 0x78);
    lcm_dcs_write_seq_static(ctx, 0x51, 0x78);
    lcm_dcs_write_seq_static(ctx, 0x52, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x53, 0x63);
    lcm_dcs_write_seq_static(ctx, 0x57, 0x50);
    lcm_dcs_write_seq_static(ctx, 0x60, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x61, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x62, 0x08);
    lcm_dcs_write_seq_static(ctx, 0x63, 0x00);
    lcm_dcs_write_seq_static(ctx, 0xA0, 0x00);
    lcm_dcs_write_seq_static(ctx, 0xA1, 0x07);
    lcm_dcs_write_seq_static(ctx, 0xA2, 0x0C);
    lcm_dcs_write_seq_static(ctx, 0xA3, 0x0B);
    lcm_dcs_write_seq_static(ctx, 0xA4, 0x04);
    lcm_dcs_write_seq_static(ctx, 0xA5, 0x08);
    lcm_dcs_write_seq_static(ctx, 0xA6, 0x06);
    lcm_dcs_write_seq_static(ctx, 0xA7, 0x05);
    lcm_dcs_write_seq_static(ctx, 0xA8, 0x08);
    lcm_dcs_write_seq_static(ctx, 0xA9, 0x0C);
    lcm_dcs_write_seq_static(ctx, 0xAA, 0x12);
    lcm_dcs_write_seq_static(ctx, 0xAB, 0x08);
    lcm_dcs_write_seq_static(ctx, 0xAC, 0x0E);
    lcm_dcs_write_seq_static(ctx, 0xAD, 0x17);
    lcm_dcs_write_seq_static(ctx, 0xAE, 0x0D);
    lcm_dcs_write_seq_static(ctx, 0xAF, 0x00);
    lcm_dcs_write_seq_static(ctx, 0xC0, 0x00);
    lcm_dcs_write_seq_static(ctx, 0xC1, 0x06);
    lcm_dcs_write_seq_static(ctx, 0xC2, 0x0C);
    lcm_dcs_write_seq_static(ctx, 0xC3, 0x0A);
    lcm_dcs_write_seq_static(ctx, 0xC4, 0x04);
    lcm_dcs_write_seq_static(ctx, 0xC5, 0x08);
    lcm_dcs_write_seq_static(ctx, 0xC6, 0x07);
    lcm_dcs_write_seq_static(ctx, 0xC7, 0x04);
    lcm_dcs_write_seq_static(ctx, 0xC8, 0x08);
    lcm_dcs_write_seq_static(ctx, 0xC9, 0x0C);
    lcm_dcs_write_seq_static(ctx, 0xCA, 0x12);
    lcm_dcs_write_seq_static(ctx, 0xCB, 0x08);
    lcm_dcs_write_seq_static(ctx, 0xCC, 0x0E);
    lcm_dcs_write_seq_static(ctx, 0xCD, 0x17);
    lcm_dcs_write_seq_static(ctx, 0xCE, 0x0E);
    lcm_dcs_write_seq_static(ctx, 0xCF, 0x00);
    
    lcm_dcs_write_seq_static(ctx, 0xFF, 0xFF, 0x98, 0x06, 0x04, 0x06);
    lcm_dcs_write_seq_static(ctx, 0x00, 0x21);
    lcm_dcs_write_seq_static(ctx, 0x01, 0x0B);
    lcm_dcs_write_seq_static(ctx, 0x02, 0x63);
    lcm_dcs_write_seq_static(ctx, 0x03, 0x11);
    lcm_dcs_write_seq_static(ctx, 0x04, 0x04);
    lcm_dcs_write_seq_static(ctx, 0x05, 0x11);
    lcm_dcs_write_seq_static(ctx, 0x06, 0x9B);
    lcm_dcs_write_seq_static(ctx, 0x07, 0x06);
    lcm_dcs_write_seq_static(ctx, 0x08, 0x03);
    lcm_dcs_write_seq_static(ctx, 0x09, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x0A, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x0B, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x0C, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x0D, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x0E, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x0F, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x10, 0xF7);
    lcm_dcs_write_seq_static(ctx, 0x11, 0xF0);
    lcm_dcs_write_seq_static(ctx, 0x12, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x13, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x14, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x15, 0xC0);
    lcm_dcs_write_seq_static(ctx, 0x16, 0x08);
    lcm_dcs_write_seq_static(ctx, 0x17, 0x1E);
    lcm_dcs_write_seq_static(ctx, 0x18, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x19, 0x1E);
    lcm_dcs_write_seq_static(ctx, 0x1A, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x1B, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x1C, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x1D, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x20, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x21, 0x23);
    lcm_dcs_write_seq_static(ctx, 0x22, 0x44);
    lcm_dcs_write_seq_static(ctx, 0x23, 0x67);
    lcm_dcs_write_seq_static(ctx, 0x24, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x25, 0x23);
    lcm_dcs_write_seq_static(ctx, 0x26, 0x45);
    lcm_dcs_write_seq_static(ctx, 0x27, 0x67);
    lcm_dcs_write_seq_static(ctx, 0x30, 0x01);
    lcm_dcs_write_seq_static(ctx, 0x31, 0x22);
    lcm_dcs_write_seq_static(ctx, 0x32, 0x22);
    lcm_dcs_write_seq_static(ctx, 0x33, 0xBC);
    lcm_dcs_write_seq_static(ctx, 0x34, 0xAD);
    lcm_dcs_write_seq_static(ctx, 0x35, 0xDA);
    lcm_dcs_write_seq_static(ctx, 0x36, 0xCB);
    lcm_dcs_write_seq_static(ctx, 0x37, 0x22);
    lcm_dcs_write_seq_static(ctx, 0x38, 0x55);
    lcm_dcs_write_seq_static(ctx, 0x39, 0x76);
    lcm_dcs_write_seq_static(ctx, 0x3A, 0x67);
    lcm_dcs_write_seq_static(ctx, 0x3B, 0x88);
    lcm_dcs_write_seq_static(ctx, 0x3C, 0x22);
    lcm_dcs_write_seq_static(ctx, 0x3D, 0x11);
    lcm_dcs_write_seq_static(ctx, 0x3E, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x3F, 0x22);
    lcm_dcs_write_seq_static(ctx, 0x40, 0x22);
    lcm_dcs_write_seq_static(ctx, 0x52, 0x10);
    lcm_dcs_write_seq_static(ctx, 0x53, 0x10);
    
    lcm_dcs_write_seq_static(ctx, 0xFF, 0xFF, 0x98, 0x06, 0x04, 0x07);
    lcm_dcs_write_seq_static(ctx, 0x17, 0x22);
    lcm_dcs_write_seq_static(ctx, 0x02, 0x77);
    lcm_dcs_write_seq_static(ctx, 0xE1, 0x79);
    lcm_dcs_write_seq_static(ctx, 0x26, 0xB2);
    
    lcm_dcs_write_seq_static(ctx, 0xFF, 0xFF, 0x98, 0x06, 0x04, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x36, 0x00);
    lcm_dcs_write_seq_static(ctx, 0x3A, 0x70);

    /* Sleep Out */
    lcm_dcs_write_seq_static(ctx, 0x11);
    msleep(120);
    
    /* Display On */
    lcm_dcs_write_seq_static(ctx, 0x29);
}

static int lcm_disable(struct drm_panel *panel)
{
    struct lcm *ctx = panel_to_lcm(panel);

    if (!ctx->enabled)
        return 0;

    if (ctx->backlight) {
        ctx->backlight->props.power = FB_BLANK_POWERDOWN;
        backlight_update_status(ctx->backlight);
    }

    ctx->enabled = false;
    return 0;
}

static int lcm_unprepare(struct drm_panel *panel)
{
    struct lcm *ctx = panel_to_lcm(panel);

    if (!ctx->prepared)
        return 0;

    lcm_dcs_write_seq_static(ctx, 0x28); /* Display Off */
    msleep(20);
    lcm_dcs_write_seq_static(ctx, 0x10); /* Sleep In (low power, registers retained) */

    ctx->error = 0;
    ctx->prepared = false;

    /* Deliberately DO NOT assert the reset GPIO here. Panel VDD is a fixed
     * always-on rail (this driver manages no regulator), so leaving the IC in
     * sleep preserves its register state -> the next prepare wakes with a plain
     * sleep-out and skips the ~370ms reset+re-init. Resetting here was the reason
     * every wake ran the full init sequence. */
    return 0;
}

/* Wake from sleep: registers survived (power retained, no reset on unprepare),
 * so just exit sleep. Replaces the ~370ms reset+full-init with ~125ms. */
static void lcm_panel_resume(struct lcm *ctx)
{
    pr_info("%s+\n", __func__);
    lcm_dcs_write_seq_static(ctx, 0x11); /* Sleep Out */
    msleep(120);                         /* mandatory: charge-pump/oscillator settle */
    lcm_dcs_write_seq_static(ctx, 0x29); /* Display On */
}

static int lcm_prepare(struct drm_panel *panel)
{
    struct lcm *ctx = panel_to_lcm(panel);
    int ret;

    pr_info("%s+\n", __func__);
    if (ctx->prepared)
        return 0;

    if (!ctx->inited) {
        /* First power-on this boot: establish a kernel-owned known state (HW
         * reset + full DCS init + sleep-out + display-on). Screen is off here,
         * so the reset is not visible. */
        lcm_panel_init(ctx);
        ctx->inited = true;
    } else {
        lcm_panel_resume(ctx);
    }

    ret = ctx->error;
    if (ret < 0)
        lcm_unprepare(panel);

    ctx->prepared = true;

#if defined(CONFIG_MTK_PANEL_EXT)
    mtk_panel_tch_rst(panel);
#endif

    return ret;
}

static int lcm_enable(struct drm_panel *panel)
{
    struct lcm *ctx = panel_to_lcm(panel);

    if (ctx->enabled)
        return 0;

    if (ctx->backlight) {
        ctx->backlight->props.power = FB_BLANK_UNBLANK;
        backlight_update_status(ctx->backlight);
    }

    ctx->enabled = true;
    return 0;
}

#define FRAME_WIDTH                 480
#define FRAME_HEIGHT                854

#define HAC                         (480)
#define VAC                         (854)

#define VSA                         4
#define VBP                         16
#define HSA                         4
#define HBP                         40

#define MODE_0_FPS                  60
#define MODE_0_VFP                  20
#define MODE_0_HFP                  40

#define PCLK_IN_KHZ  ((HAC+MODE_0_HFP+HSA+HBP)*(VAC+MODE_0_VFP+VSA+VBP)*(MODE_0_FPS)/1000)

static struct drm_display_mode default_mode = {
    .clock          = PCLK_IN_KHZ,
    .hdisplay       = FRAME_WIDTH,
    .hsync_start    = FRAME_WIDTH + MODE_0_HFP,
    .hsync_end      = FRAME_WIDTH + MODE_0_HFP + HSA,
    .htotal         = FRAME_WIDTH + MODE_0_HFP + HSA + HBP,
    .vdisplay       = FRAME_HEIGHT,
    .vsync_start    = FRAME_HEIGHT + MODE_0_VFP,
    .vsync_end      = FRAME_HEIGHT + MODE_0_VFP + VSA,
    .vtotal         = FRAME_HEIGHT + MODE_0_VFP + VSA + VBP,
};

#if defined(CONFIG_MTK_PANEL_EXT)
static int panel_ext_reset(struct drm_panel *panel, int on)
{
    struct lcm *ctx = panel_to_lcm(panel);

    ctx->reset_gpio = devm_gpiod_get(ctx->dev, "reset", GPIOD_OUT_HIGH);
    if (!IS_ERR(ctx->reset_gpio)) {
        gpiod_set_value(ctx->reset_gpio, on);
        devm_gpiod_put(ctx->dev, ctx->reset_gpio);
    }
    /* A hardware reset invalidates the panel's register state, so the next
     * prepare must run the full init instead of a plain sleep-out. This is the
     * recovery path for any explicit reset (manual LCM_RESET, or ESD recovery if
     * it is ever enabled). Normal wake never toggles reset, so the fast
     * sleep-out path is preserved. */
    ctx->inited = false;
    return 0;
}

static struct mtk_panel_params ext_params = {
    .pll_clk = 180, /* Adjusted to match LK PLL_CLOCK = 180 */
};

static struct mtk_panel_funcs ext_funcs = {
    .reset = panel_ext_reset,
};
#endif

static int lcm_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
    struct drm_display_mode *mode;

    mode = drm_mode_duplicate(connector->dev, &default_mode);
    if (!mode) return -ENOMEM;

    drm_mode_set_name(mode);
    mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
    drm_mode_probed_add(connector, mode);

    connector->display_info.width_mm = 62;
    connector->display_info.height_mm = 110;

    return 1;
}

static const struct drm_panel_funcs lcm_drm_funcs = {
    .disable = lcm_disable,
    .unprepare = lcm_unprepare,
    .prepare = lcm_prepare,
    .enable = lcm_enable,
    .get_modes = lcm_get_modes,
};

static int lcm_probe(struct mipi_dsi_device *dsi)
{
    struct device *dev = &dsi->dev;
    struct lcm *ctx;
    struct device_node *backlight_node;
    int ret;

    pr_info("%s+\n", __func__);

    ctx = devm_kzalloc(dev, sizeof(struct lcm), GFP_KERNEL);
    if (!ctx)
        return -ENOMEM;

    mipi_dsi_set_drvdata(dsi, ctx);
    ctx->dev = dev;
    
    /* Configured to match LK: TWO_LANE, SYNC_PULSE_VDO_MODE */
    dsi->lanes = 2; 
    dsi->format = MIPI_DSI_FMT_RGB888;
    dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE;

    /* Gracefully handle optional backlight from DTS */
    backlight_node = of_parse_phandle(dev->of_node, "backlight", 0);
    if (backlight_node) {
        ctx->backlight = of_find_backlight_by_node(backlight_node);
        of_node_put(backlight_node);
    }

#ifndef CONFIG_MTK_DISP_NO_LK
    ctx->prepared = true;
    ctx->enabled = true;
#endif

    drm_panel_init(&ctx->panel, dev, &lcm_drm_funcs, DRM_MODE_CONNECTOR_DSI);
    ctx->panel.dev = dev;
    ctx->panel.funcs = &lcm_drm_funcs;

    drm_panel_add(&ctx->panel);

    ret = mipi_dsi_attach(dsi);
    if (ret < 0)
        drm_panel_remove(&ctx->panel);

#if defined(CONFIG_MTK_PANEL_EXT)
    mtk_panel_tch_handle_reg(&ctx->panel);
    ret = mtk_panel_ext_create(dev, &ext_params, &ext_funcs, &ctx->panel);
    if (ret < 0)
        return ret;
#endif
    pr_info("%s-\n", __func__);

    return ret;
}

static void lcm_remove(struct mipi_dsi_device *dsi)
{
    struct lcm *ctx = mipi_dsi_get_drvdata(dsi);
#if defined(CONFIG_MTK_PANEL_EXT)
    struct mtk_panel_ctx *ext_ctx = find_panel_ctx(&ctx->panel);
#endif
    mipi_dsi_detach(dsi);
    drm_panel_remove(&ctx->panel);
#if defined(CONFIG_MTK_PANEL_EXT)
    mtk_panel_detach(ext_ctx);
    mtk_panel_remove(ext_ctx);
#endif
}

static const struct of_device_id lcm_of_match[] = {
    { .compatible = "zaqe,p30-panel", },
    { }
};

MODULE_DEVICE_TABLE(of, lcm_of_match);

static struct mipi_dsi_driver lcm_driver = {
    .probe = lcm_probe,
    .remove = lcm_remove,
    .driver = {
        .name = "panel-ilitek-ili9806e-p30",
        .owner = THIS_MODULE,
        .of_match_table = lcm_of_match,
    },
};

module_mipi_dsi_driver(lcm_driver);

MODULE_AUTHOR("MediaTek Inc.");
MODULE_DESCRIPTION("Ilitek ILI9806E p30-panel LCD Driver");
MODULE_LICENSE("GPL v2");