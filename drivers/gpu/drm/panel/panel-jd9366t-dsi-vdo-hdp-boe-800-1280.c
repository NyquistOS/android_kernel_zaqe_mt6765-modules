// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (c) 2019 MediaTek Inc.
 */

#include <linux/backlight.h>
#include <drm/drm_mipi_dsi.h>
#include <drm/drm_panel.h>
#include <drm/drm_modes.h>
#include <linux/delay.h>
#include <drm/drm_connector.h>
#include <drm/drm_device.h>

#include <linux/gpio/consumer.h>
#include <linux/regulator/consumer.h>

#include <video/mipi_display.h>
#include <video/of_videomode.h>
#include <video/videomode.h>

#include <linux/module.h>
#include <linux/of_platform.h>
#include <linux/of_graph.h>
#include <linux/platform_device.h>

#include <linux/i2c-dev.h>
#include <linux/i2c.h>

#define CONFIG_MTK_PANEL_EXT
#if defined(CONFIG_MTK_PANEL_EXT)
#include "../mediatek/mediatek_v2/mtk_panel_ext.h"
#include "../mediatek/mediatek_v2/mtk_drm_graphics_base.h"
#endif

#ifdef CONFIG_MTK_ROUND_CORNER_SUPPORT
#include "../mediatek/mediatek_v2/mtk_corner_pattern/mtk_data_hw_roundedpattern.h"
#endif

//#define DSC_ENABLE

//#define BYPASSI2C
#ifndef BYPASSI2C
/* i2c control start */
#define LCM_I2C_ID_NAME "I2C_LCD_BIAS"
static struct i2c_client *_lcm_i2c_client;

/*****************************************************************************
 * Function Prototype
 *****************************************************************************/
static int _lcm_i2c_probe(struct i2c_client *client);
static void _lcm_i2c_remove(struct i2c_client *client);

/*****************************************************************************
 * Data Structure
 *****************************************************************************/
struct _lcm_i2c_dev {
	struct i2c_client *client;
};

static const struct of_device_id _lcm_i2c_of_match[] = {
	{
		.compatible = "mediatek,I2C_LCD_BIAS",
	},
	{},
};

static const struct i2c_device_id _lcm_i2c_id[] = { { LCM_I2C_ID_NAME, 0 },
						    {} };

static struct i2c_driver _lcm_i2c_driver = {
	.id_table = _lcm_i2c_id,
	.probe = _lcm_i2c_probe,
	.remove = _lcm_i2c_remove,
	/* .detect		   = _lcm_i2c_detect, */
	.driver = {
		.owner = THIS_MODULE,
		.name = LCM_I2C_ID_NAME,
		.of_match_table = _lcm_i2c_of_match,
	},
};

/*****************************************************************************
 * Function
 *****************************************************************************/

#ifdef VENDOR_EDIT
// shifan@bsp.tp 20191226 add for loading tp fw when screen lighting on
extern void lcd_queue_load_tp_fw(void);
#endif /*VENDOR_EDIT*/

static int _lcm_i2c_probe(struct i2c_client *client)
{
	pr_debug("[LCM][I2C] %s\n", __func__);
	pr_debug("[LCM][I2C] NT: info==>name=%s addr=0x%x\n", client->name, client->addr);
	_lcm_i2c_client = client;
	return 0;
}

static void _lcm_i2c_remove(struct i2c_client *client)
{
	pr_debug("[LCM][I2C] %s\n", __func__);
	_lcm_i2c_client = NULL;
	i2c_unregister_device(client);
}

static int _lcm_i2c_write_bytes(unsigned char addr, unsigned char value)
{
	int ret = 0;
	struct i2c_client *client = _lcm_i2c_client;
	char write_data[2] = { 0 };

	if (client == NULL) {
		pr_debug("ERROR!! _lcm_i2c_client is null\n");
		return 0;
	}

	write_data[0] = addr;
	write_data[1] = value;
	ret = i2c_master_send(client, write_data, 2);
	if (ret < 0)
		pr_info("[LCM][ERROR] _lcm_i2c write data fail !!\n");

	return ret;
}

/*
 * module load/unload record keeping
 */
/***********************************/
#endif

struct lcm {
	struct device *dev;
	struct drm_panel panel;
	struct backlight_device *backlight;
	struct gpio_desc *lcm_iovcc;
	struct gpio_desc *tp_rst_gpio;
	struct gpio_desc *reset_gpio;
	struct gpio_desc *bias_pos, *bias_neg;

	bool prepared;
	bool enabled;

	unsigned int gate_ic;

	int error;
};

static int current_fps = 60;
//static u32 bdg_support = 0;

#define lcm_dcs_write_seq(ctx, seq...) \
({\
	const u8 d[] = { seq };\
	BUILD_BUG_ON_MSG(ARRAY_SIZE(d) > 64, "DCS sequence too big for stack");\
	lcm_dcs_write(ctx, d, ARRAY_SIZE(d));\
})

#define lcm_dcs_write_seq_static(ctx, seq...) \
({\
	static const u8 d[] = { seq };\
	lcm_dcs_write(ctx, d, ARRAY_SIZE(d));\
	udelay(100);\
})

static inline struct lcm *panel_to_lcm(struct drm_panel *panel)
{
	return container_of(panel, struct lcm, panel);
}

#ifdef PANEL_SUPPORT_READBACK
static int lcm_dcs_read(struct lcm *ctx, u8 cmd, void *data, size_t len)
{
	struct mipi_dsi_device *dsi = to_mipi_dsi_device(ctx->dev);
	ssize_t ret;

	if (ctx->error < 0)
		return 0;

	ret = mipi_dsi_dcs_read(dsi, cmd, data, len);
	if (ret < 0) {
		dev_info(ctx->dev, "error %d reading dcs seq:(%#x)\n", ret, cmd);
		ctx->error = ret;
	}

	return ret;
}

static void lcm_panel_get_data(struct lcm *ctx)
{
	u8 buffer[3] = {0};
	static int ret;

	if (ret == 0) {
		ret = lcm_dcs_read(ctx,  0x0A, buffer, 1);
		dev_info(ctx->dev, "return %d data(0x%08x) to dsi engine\n",
			ret, buffer[0] | (buffer[1] << 8));
	}
}
#endif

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
	ctx->lcm_iovcc = devm_gpiod_get(ctx->dev, "lcm_iovcc", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->lcm_iovcc)) {
		dev_info(ctx->dev, "%s: cannot get lcm_iovcc-gpios %ld\n",
			__func__, PTR_ERR(ctx->lcm_iovcc));
		return;
	}
	
	//~ ctx->tp_rst_gpio = devm_gpiod_get(ctx->dev, "tp_rst", GPIOD_OUT_HIGH);
	//~ if (IS_ERR(ctx->tp_rst_gpio)) {
		//~ dev_info(ctx->dev, "%s: cannot get tp_rst_gpio %ld\n",
			//~ __func__, PTR_ERR(ctx->tp_rst_gpio));
		//~ return;
	//~ }
	
	ctx->reset_gpio = devm_gpiod_get(ctx->dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio)) {
		dev_info(ctx->dev, "%s: cannot get reset_gpio %ld\n",
			__func__, PTR_ERR(ctx->reset_gpio));
		return;
	}
	
	ctx->bias_pos = devm_gpiod_get(ctx->dev, "lcm_avdd", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->bias_pos)) {
		dev_info(ctx->dev, "%s: cannot get lcm_avdd-gpios %ld\n",
			__func__, PTR_ERR(ctx->bias_pos));
		return;
	}
	
	ctx->bias_neg = devm_gpiod_get(ctx->dev, "lcm_avee", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->bias_neg)) {
		dev_info(ctx->dev, "%s: cannot get lcm_avee-gpios %ld\n",
			__func__, PTR_ERR(ctx->bias_neg));
		return;
	}
	pr_info("%s, fps:%d\n", __func__, current_fps);
	
	gpiod_set_value(ctx->lcm_iovcc, 1);
	mdelay(3);
	devm_gpiod_put(ctx->dev, ctx->lcm_iovcc);
	mdelay(3);
#ifndef BYPASSI2C
	_lcm_i2c_write_bytes(0x0, 0x12);
	_lcm_i2c_write_bytes(0x1, 0x12);
#endif
	mdelay(3);
	gpiod_set_value(ctx->bias_pos, 1);
	mdelay(3);
	devm_gpiod_put(ctx->dev, ctx->bias_pos);
	mdelay(3);
	gpiod_set_value(ctx->bias_neg, 1);
	mdelay(3);
	devm_gpiod_put(ctx->dev, ctx->bias_neg);
	mdelay(3);
	//~ gpiod_set_value(ctx->tp_rst_gpio, 1);
	//~ mdelay(3);
	//~ devm_gpiod_put(ctx->dev, ctx->tp_rst_gpio);
    //~ msleep(3);
	gpiod_set_value(ctx->reset_gpio, 1);
	udelay(5 * 1000);
	gpiod_set_value(ctx->reset_gpio, 0);
	msleep(20);
	gpiod_set_value(ctx->reset_gpio, 1);
	msleep(100);
	devm_gpiod_put(ctx->dev, ctx->reset_gpio);
	lcm_dcs_write_seq_static(ctx,0x30,0x01);
	lcm_dcs_write_seq_static(ctx,0x78,0x49,0x61,0x02,0x00);
	lcm_dcs_write_seq_static(ctx,0x30,0x02);
	lcm_dcs_write_seq_static(ctx,0x31,0x22);
	lcm_dcs_write_seq_static(ctx,0x32,0x08);
	lcm_dcs_write_seq_static(ctx,0x33,0x3F);
	lcm_dcs_write_seq_static(ctx,0x3C,0x04);
	lcm_dcs_write_seq_static(ctx,0x3d,0x78);
	lcm_dcs_write_seq_static(ctx,0x3E,0x43);
	lcm_dcs_write_seq_static(ctx,0x3f,0x33);
	lcm_dcs_write_seq_static(ctx,0x42,0xA2);
	lcm_dcs_write_seq_static(ctx,0x43,0x30);
	lcm_dcs_write_seq_static(ctx,0x44,0x21);
	lcm_dcs_write_seq_static(ctx,0x49,0xC0);
	lcm_dcs_write_seq_static(ctx,0x6D,0x3A);
	lcm_dcs_write_seq_static(ctx,0x6E,0x19);
	lcm_dcs_write_seq_static(ctx,0x4E,0x92,0x92);
	lcm_dcs_write_seq_static(ctx,0x50,0x92,0x92);
	lcm_dcs_write_seq_static(ctx,0x55,0xFF,0xFF);
	lcm_dcs_write_seq_static(ctx,0x56,0x00,0x00);
	lcm_dcs_write_seq_static(ctx,0x66,0x7F,0x7F);
	lcm_dcs_write_seq_static(ctx,0x67,0x7F,0x7F);
	lcm_dcs_write_seq_static(ctx,0x64,0xFC,0xFF,0x0F);
	lcm_dcs_write_seq_static(ctx,0x65,0xFC,0xFF,0x0F);
	lcm_dcs_write_seq_static(ctx,0x6F,0x30,0x00,0x00);
	lcm_dcs_write_seq_static(ctx,0x70,0x30,0x00,0x00);
	lcm_dcs_write_seq_static(ctx,0x41,0x03,0x03,0x03,0x03,0x03,0x03,0x0B,0x0B,0x03,0x03,0x03,0x03);
	lcm_dcs_write_seq_static(ctx,0x5a,0x23,0x23,0x01,0x01,0x1F,0x1F,0x23,0x23,0x25,0x25,0x22);
	lcm_dcs_write_seq_static(ctx,0x5b,0x22,0x34,0x34,0x0B,0x0B,0x09,0x09,0x0F,0x0F,0x0D,0x0D);
	lcm_dcs_write_seq_static(ctx,0x5c,0x23,0x23,0x00,0x00,0x1E,0x1E,0x23,0x23,0x25,0x25,0x22);
	lcm_dcs_write_seq_static(ctx,0x5d,0x22,0x34,0x34,0x0A,0x0A,0x08,0x08,0x0E,0x0E,0x0C,0x0C);
	lcm_dcs_write_seq_static(ctx,0x5e,0x23,0x23,0x20,0x20,0x21,0x21,0x2C,0x2C,0x22,0x22,0x23);
	lcm_dcs_write_seq_static(ctx,0x5f,0x23,0x0E,0x0E,0x0C,0x0C,0x0A,0x0A,0x08,0x08,0x04,0x06);
	lcm_dcs_write_seq_static(ctx,0x60,0x23,0x23,0x20,0x20,0x21,0x21,0x2C,0x2C,0x22,0x22,0x23);
	lcm_dcs_write_seq_static(ctx,0x61,0x23,0x0F,0x0F,0x0D,0x0D,0x0B,0x0B,0x09,0x09,0x05,0x07);
	lcm_dcs_write_seq_static(ctx,0x4C,0x10,0x10);
	lcm_dcs_write_seq_static(ctx,0x6A,0x30);
	lcm_dcs_write_seq_static(ctx,0x6B,0xA6);
	lcm_dcs_write_seq_static(ctx,0x30,0x07);
	lcm_dcs_write_seq_static(ctx,0x31,0xC0);
	lcm_dcs_write_seq_static(ctx,0x30,0x08);
	lcm_dcs_write_seq_static(ctx,0x33,0x05);
	lcm_dcs_write_seq_static(ctx,0x40,0x50);
	lcm_dcs_write_seq_static(ctx,0x41,0x80);
	lcm_dcs_write_seq_static(ctx,0x42,0x1A);
	lcm_dcs_write_seq_static(ctx,0x47,0x0A);
	lcm_dcs_write_seq_static(ctx,0x48,0x0C);
	lcm_dcs_write_seq_static(ctx,0x50,0x20);
	lcm_dcs_write_seq_static(ctx,0x5A,0x20);
	lcm_dcs_write_seq_static(ctx,0x5B,0x00);
	lcm_dcs_write_seq_static(ctx,0x5C,0x53);
	lcm_dcs_write_seq_static(ctx,0x62,0x04);
	lcm_dcs_write_seq_static(ctx,0x65,0x5F);
	lcm_dcs_write_seq_static(ctx,0x5D,0x81);
	lcm_dcs_write_seq_static(ctx,0x5E,0x20);
	lcm_dcs_write_seq_static(ctx,0x5F,0x10);
	lcm_dcs_write_seq_static(ctx,0x60,0xE1);
	lcm_dcs_write_seq_static(ctx,0x73,0x01);
	lcm_dcs_write_seq_static(ctx,0x30,0x0a);
	lcm_dcs_write_seq_static(ctx,0x32,0xFF);
	lcm_dcs_write_seq_static(ctx,0x33,0x28);
	lcm_dcs_write_seq_static(ctx,0x3f,0x53);
	lcm_dcs_write_seq_static(ctx,0x47,0x20);
	lcm_dcs_write_seq_static(ctx,0x48,0x80);
	lcm_dcs_write_seq_static(ctx,0x49,0x03);
	lcm_dcs_write_seq_static(ctx,0x30,0x0b);
	lcm_dcs_write_seq_static(ctx,0x33,0x00,0x4C);
	lcm_dcs_write_seq_static(ctx,0x3c,0x00,0x4C);
	lcm_dcs_write_seq_static(ctx,0x43,0xA3);//AF
	lcm_dcs_write_seq_static(ctx,0x44,0x23);//AF
	lcm_dcs_write_seq_static(ctx,0x3e,0x00,0x05,0x0F,0x17,0x20);
	lcm_dcs_write_seq_static(ctx,0x3f,0x37,0x52,0x58,0x5F,0x5C,0x76,0x7B,0x80,0x8F,0x8F,0x98,0x9A,0xA9,0xAF);
	lcm_dcs_write_seq_static(ctx,0x40,0x55,0x57,0x5F,0x65,0x00,0x05,0x0F,0x17,0x20);
	lcm_dcs_write_seq_static(ctx,0x41,0x37,0x52,0x58,0x5F,0x5C,0x76,0x7B,0x80,0x8F,0x8F,0x98,0x9A,0xA9,0xAF);
	lcm_dcs_write_seq_static(ctx,0x42,0x55,0x57,0x5F,0x65);
	lcm_dcs_write_seq_static(ctx,0x45,0x75);
	lcm_dcs_write_seq_static(ctx,0x46,0x3A);
	lcm_dcs_write_seq_static(ctx,0x48,0x3F);
	lcm_dcs_write_seq_static(ctx,0x49,0x18);
	lcm_dcs_write_seq_static(ctx,0x4A,0x2B);
	lcm_dcs_write_seq_static(ctx,0x30,0x0c);
	lcm_dcs_write_seq_static(ctx,0x32,0x62);
	lcm_dcs_write_seq_static(ctx,0x62,0x40);
	lcm_dcs_write_seq_static(ctx,0x71,0x43);
	lcm_dcs_write_seq_static(ctx,0x30,0x0d);
	lcm_dcs_write_seq_static(ctx,0x4c,0x74);
	lcm_dcs_write_seq_static(ctx,0x30,0x08);
	lcm_dcs_write_seq_static(ctx,0x52,0xC3);
	lcm_dcs_write_seq_static(ctx,0x54,0x20);
	lcm_dcs_write_seq_static(ctx,0x30,0x00);
	lcm_dcs_write_seq_static(ctx,0x35,0x00);

	lcm_dcs_write_seq_static(ctx,0x11, 0);
	mdelay(120);
	lcm_dcs_write_seq_static(ctx,0x29, 0);
	mdelay(50);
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
		
	lcm_dcs_write_seq_static(ctx, 0x28,0x00);
	msleep(50);
	lcm_dcs_write_seq_static(ctx, 0x10,0x00);
	msleep(120);

	ctx->error = 0;
	ctx->prepared = false;

	ctx->lcm_iovcc = devm_gpiod_get(ctx->dev, "lcm_iovcc", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->lcm_iovcc)) {
		dev_info(ctx->dev, "%s: cannot get lcm_iovcc-gpios %ld\n",
			__func__, PTR_ERR(ctx->lcm_iovcc));
		return PTR_ERR(ctx->lcm_iovcc);
	}

	//~ ctx->tp_rst_gpio = devm_gpiod_get(ctx->dev, "tp_rst", GPIOD_OUT_HIGH);
	//~ if (IS_ERR(ctx->tp_rst_gpio)) {
		//~ dev_info(ctx->dev, "%s: cannot get tp_rst_gpio %ld\n",
			//~ __func__, PTR_ERR(ctx->tp_rst_gpio));
		//~ return PTR_ERR(ctx->tp_rst_gpio);
	//~ }

	ctx->reset_gpio = devm_gpiod_get(ctx->dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio)) {
		dev_info(ctx->dev, "%s: cannot get reset_gpio %ld\n",
			__func__, PTR_ERR(ctx->reset_gpio));
		return PTR_ERR(ctx->reset_gpio);
	}
	
	ctx->bias_pos = devm_gpiod_get(ctx->dev, "lcm_avdd", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->bias_pos)) {
		dev_info(ctx->dev, "%s: cannot get lcm_avdd-gpios %ld\n",
			__func__, PTR_ERR(ctx->bias_pos));
		return PTR_ERR(ctx->bias_pos);
	}
	
	ctx->bias_neg = devm_gpiod_get(ctx->dev, "lcm_avee", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->bias_neg)) {
		dev_info(ctx->dev, "%s: cannot get lcm_avee-gpios %ld\n",
			__func__, PTR_ERR(ctx->bias_neg));
		return PTR_ERR(ctx->bias_neg);
	}
	
	gpiod_set_value(ctx->reset_gpio, 0);
	//~ gpiod_set_value(ctx->tp_rst_gpio, 0);
	devm_gpiod_put(ctx->dev, ctx->reset_gpio);
	//~ devm_gpiod_put(ctx->dev, ctx->tp_rst_gpio);
	mdelay(10);
	gpiod_set_value(ctx->bias_pos, 0);
	gpiod_set_value(ctx->bias_neg, 0);
	devm_gpiod_put(ctx->dev, ctx->bias_pos);
	devm_gpiod_put(ctx->dev, ctx->bias_neg);
	mdelay(5);
	gpiod_set_value(ctx->lcm_iovcc, 0);
	devm_gpiod_put(ctx->dev, ctx->lcm_iovcc);

	return 0;
}

static int lcm_prepare(struct drm_panel *panel)
{
	struct lcm *ctx = panel_to_lcm(panel);
	int ret;

	if (ctx->prepared)
		return 0;

	lcm_panel_init(ctx);

	ret = ctx->error;
	if (ret < 0)
		lcm_unprepare(panel);

	ctx->prepared = true;

#if defined(CONFIG_MTK_PANEL_EXT)
	mtk_panel_tch_rst(panel);
#endif
#ifdef PANEL_SUPPORT_READBACK
	lcm_panel_get_data(ctx);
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

#define FRAME_WIDTH                 800
#define FRAME_HEIGHT                1280

#define PHYSICAL_WIDTH              71000
#define PHYSICAL_HEIGHT             150000
#define VAC (1280)
#define HAC (800)

#define VSA                         8
#define VBP                         20
#define HSA                         8
#define HBP                         28

/*Parameter setting for mode 0 Start*/
#define MODE_0_FPS                  60
#define MODE_0_VFP                  140
#define MODE_0_HFP                  40
/*Parameter setting for mode 0 End*/

/*Parameter setting for mode 1 Start*/
#define MODE_1_FPS                  90
#define MODE_1_VFP                  80
#define MODE_1_HFP                  165
/*Parameter setting for mode 1 End*/

#define PLL_CLK                228
#define DATA_RATE           (PLL_CLK * 2)

#define PCLK_IN_KHZ  ((HAC+MODE_0_HFP+HSA+HBP)*(VAC+MODE_0_VFP+VSA+VBP)*(60)/1000)

#ifdef DSC_ENABLE
#define PCLK2_IN_KHZ ((HAC+MODE_1_HFP+HSA+HBP)*(VAC+MODE_1_VFP+VSA+VBP)*(90)/1000)
#endif

static const struct drm_display_mode default_mode = {
	.clock = PCLK_IN_KHZ,
	.hdisplay = FRAME_WIDTH,
	.hsync_start = FRAME_WIDTH + MODE_0_HFP,
	.hsync_end = FRAME_WIDTH + MODE_0_HFP + HSA,
	.htotal = FRAME_WIDTH + MODE_0_HFP + HSA + HBP,
	.vdisplay = FRAME_HEIGHT,
	.vsync_start = FRAME_HEIGHT + MODE_0_VFP,
	.vsync_end = FRAME_HEIGHT + MODE_0_VFP + VSA,
	.vtotal = FRAME_HEIGHT + MODE_0_VFP + VSA + VBP,
};

#ifdef DSC_ENABLE
static const struct drm_display_mode performance_mode_1 = {
	.clock = PCLK2_IN_KHZ,
	.hdisplay = FRAME_WIDTH,
	.hsync_start = FRAME_WIDTH + MODE_1_HFP,
	.hsync_end = FRAME_WIDTH + MODE_1_HFP + HSA,
	.htotal = FRAME_WIDTH + MODE_1_HFP + HSA + HBP,
	.vdisplay = FRAME_HEIGHT,
	.vsync_start = FRAME_HEIGHT + MODE_1_VFP,
	.vsync_end = FRAME_HEIGHT + MODE_1_VFP + VSA,
	.vtotal = FRAME_HEIGHT + MODE_1_VFP + VSA + VBP,
};
#endif

#if defined(CONFIG_MTK_PANEL_EXT)
static struct mtk_panel_params ext_params = {
	.pll_clk = PLL_CLK,
	//.vfp_low_power = 2526,//60hz
	.cust_esd_check = 0,
	.esd_check_enable = 0,
	.lcm_esd_check_table[0] = {
		.cmd = 0x0a,
		.count = 1,
		.para_list[0] = 0x9c,
	},
	.data_rate = DATA_RATE,
	.bdg_ssc_enable = 0,
	.ssc_enable = 0,
	.physical_width_um = PHYSICAL_WIDTH,
	.physical_height_um = PHYSICAL_HEIGHT,
	.rotate = 1,// 180°
#ifdef DSC_ENABLE
	.dsc_params = {
		.bdg_dsc_enable = 1,
		.ver   =  17,
		.slice_mode =  1,
		.rgb_swap   =  0,
		.dsc_cfg    =  34,
		.rct_on     =  1,
		.bit_per_channel    =  8,
		.dsc_line_buf_depth =  9,
		.bp_enable =  1,
		.bit_per_pixel =  128,
		.pic_height =  FRAME_HEIGHT,
		.pic_width  =  FRAME_WIDTH,
		.slice_height  =  8,
		.slice_width   =  540,
		.chunk_size =  540,
		.xmit_delay =  512,
		.dec_delay  =  616,
		.scale_value   =  32,
		.increment_interval =  187,
		.decrement_interval =  7,
		.line_bpg_offset   =  12,
		.nfl_bpg_offset =  3511,
		.slice_bpg_offset  =  3255,
		.initial_offset =  6144,
		.final_offset   =  4336,
		.flatness_minqp =  3,
		.flatness_maxqp =  12,
		.rc_model_size  =  8192,
		.rc_edge_factor =  6,
		.rc_quant_incr_limit0  =  11,
		.rc_quant_incr_limit1  =  11,
		.rc_tgt_offset_hi  =  3,
		.rc_tgt_offset_lo  =  3,
	},

	.dyn_fps = {
		.switch_en = 0,
		.vact_timing_fps = 60,
	},
#endif
};

#ifdef DSC_ENABLE
static struct mtk_panel_params ext_params_mode_1 = {
	//.pll_clk = PLL_CLK,
	//.vfp_low_power = 2526,//90hz
	.cust_esd_check = 0,
	.esd_check_enable = 0,
	.lcm_esd_check_table[0] = {
		.cmd = 0x0a,
		.count = 1,
		.para_list[0] = 0x08,
	},
	.data_rate = DATA_RATE,
	.bdg_ssc_enable = 0,
	.ssc_enable = 0,
	.physical_width_um = PHYSICAL_WIDTH,
	.physical_height_um = PHYSICAL_HEIGHT,
	.dsc_params = {
		.bdg_dsc_enable = 1,
		.ver   =  17,
		.slice_mode =  1,
		.rgb_swap   =  0,
		.dsc_cfg    =  34,
		.rct_on     =  1,
		.bit_per_channel    =  8,
		.dsc_line_buf_depth =  9,
		.bp_enable =  1,
		.bit_per_pixel =  128,
		.pic_height =  FRAME_HEIGHT,
		.pic_width  =  FRAME_WIDTH,
		.slice_height  =  8,
		.slice_width   =  540,
		.chunk_size =  540,
		.xmit_delay =  512,
		.dec_delay  =  616,
		.scale_value   =  32,
		.increment_interval =  187,
		.decrement_interval =  7,
		.line_bpg_offset   =  12,
		.nfl_bpg_offset =  3511,
		.slice_bpg_offset  =  3255,
		.initial_offset =  6144,
		.final_offset   =  4336,
		.flatness_minqp =  3,
		.flatness_maxqp =  12,
		.rc_model_size  =  8192,
		.rc_edge_factor =  6,
		.rc_quant_incr_limit0  =  11,
		.rc_quant_incr_limit1  =  11,
		.rc_tgt_offset_hi  =  3,
		.rc_tgt_offset_lo  =  3,
	},

	.dyn_fps = {
		.switch_en = 0,
		.vact_timing_fps = 90,
	},
};
#endif

static int lcm_setbacklight_cmdq(void *dsi, dcs_write_gce cb,
	void *handle, unsigned int level)
{
	char bl_tb0[] = {0x51, 0xFF};

	bl_tb0[1] = level;

	if (!cb)
		return -1;

	cb(dsi, handle, bl_tb0, ARRAY_SIZE(bl_tb0));

	return 0;
}

static struct drm_display_mode *get_mode_by_id(struct drm_connector *connector,
	unsigned int mode)
{
	struct drm_display_mode *m;
	unsigned int i = 0;

	list_for_each_entry(m, &connector->modes, head) {
		if (i == mode)
			return m;
		i++;
	}
	return NULL;
}

static int mtk_panel_ext_param_set(struct drm_panel *panel,
			struct drm_connector *connector, unsigned int mode)
{
	struct mtk_panel_ext *ext = find_panel_ext(panel);
	int ret = 0;
	struct drm_display_mode *m = get_mode_by_id(connector, mode);

	if (m == NULL) {
		pr_info("%s: invalid display_mode\n", __func__);
		return -1;
	}

	if (drm_mode_vrefresh(m) == MODE_0_FPS)
		ext->params = &ext_params;
#ifdef DSC_ENABLE
	else if (drm_mode_vrefresh(m) == MODE_1_FPS)
		ext->params = &ext_params_mode_1;
#endif
	else
		ret = 1;
	if (!ret) {
		current_fps = drm_mode_vrefresh(m);
		pr_info("%s, current_fps:%d\n", __func__, current_fps);
	}
	return ret;
}

static int panel_ext_reset(struct drm_panel *panel, int on)
{
	//~ struct lcm *ctx = panel_to_lcm(panel);
//~ 
	//~ ctx->reset_gpio =
		//~ devm_gpiod_get(ctx->dev, "reset", GPIOD_OUT_HIGH);
	//~ if (IS_ERR(ctx->reset_gpio)) {
		//~ dev_info(ctx->dev, "%s: cannot get reset-gpios %ld\n",
			//~ __func__, PTR_ERR(ctx->reset_gpio));
		//~ return PTR_ERR(ctx->reset_gpio);
	//~ }
	//~ gpiod_set_value(ctx->reset_gpio, on);
	//~ devm_gpiod_put(ctx->dev, ctx->reset_gpio);

	return 0;
}

static int panel_ata_check(struct drm_panel *panel)
{
#ifdef BDG_PORTING_DBG
	struct lcm *ctx = panel_to_lcm(panel);
	struct mipi_dsi_device *dsi = to_mipi_dsi_device(ctx->dev);
	unsigned char data[3] = {0x00, 0x00, 0x00};
	unsigned char id[3] = {0x6e, 0x48, 0x00};
	ssize_t ret;

	ret = mipi_dsi_dcs_read(dsi, 0x4, data, 3);
	if (ret < 0) {
		dev_info("%s error\n", __func__);
		return 0;
	}

	pr_info("ATA read data %x %x %x\n", data[0], data[1], data[2]);

	if (data[0] == id[0])
		return 1;

	pr_info("ATA expect read data is %x %x %x\n",
			id[0], id[1], id[2]);
#endif
	return 1;
}

static struct mtk_panel_funcs ext_funcs = {
	.reset = panel_ext_reset,
	.set_backlight_cmdq = lcm_setbacklight_cmdq,
	.ata_check = panel_ata_check,
	.ext_param_set = mtk_panel_ext_param_set,
};
#endif

struct panel_desc {
	const struct drm_display_mode *modes;
	unsigned int num_modes;

	unsigned int bpc;

	struct {
		unsigned int width;
		unsigned int height;
	} size;

	struct {
		unsigned int prepare;
		unsigned int enable;
		unsigned int disable;
		unsigned int unprepare;
	} delay;
};

static int lcm_get_modes(struct drm_panel *panel, struct drm_connector *connector)
{
	struct drm_display_mode *mode;
#ifdef DSC_ENABLE
	struct drm_display_mode *mode_1;
#endif
#if 1
	mode = drm_mode_duplicate(connector->dev, &default_mode);
	if (!mode) {
		dev_info(connector->dev->dev, "failed to add mode %ux%ux@%u\n",
			default_mode.hdisplay, default_mode.vdisplay,
			drm_mode_vrefresh(&default_mode));
		return -ENOMEM;
	}
	drm_mode_set_name(mode);
	mode->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_probed_add(connector, mode);
#endif
#if 0
	mode_1 = drm_mode_duplicate(connector->dev, &performance_mode_1);
	if (!mode_1) {
		dev_info(connector->dev->dev, "failed to add mode %ux%ux@%u\n",
			performance_mode_1.hdisplay,
			performance_mode_1.vdisplay,
			drm_mode_vrefresh(&performance_mode_1));
		return -ENOMEM;
	}
	drm_mode_set_name(mode_1);
	mode_1->type = DRM_MODE_TYPE_DRIVER;
	drm_mode_probed_add(connector, mode_1);
#endif

	connector->display_info.width_mm = (unsigned int)PHYSICAL_WIDTH/1000;
	connector->display_info.height_mm = (unsigned int)PHYSICAL_HEIGHT/1000;

	return 1;
}

static const struct drm_panel_funcs lcm_drm_funcs = {
	.disable = lcm_disable,
	.unprepare = lcm_unprepare,
	.prepare = lcm_prepare,
	.enable = lcm_enable,
	.get_modes = lcm_get_modes,
};
/*
static void check_is_bdg_support(struct device *dev)
{
	unsigned int ret = 0;

	ret = of_property_read_u32(dev->of_node, "bdg-support", &bdg_support);
	if (!ret && bdg_support == 1) {
		pr_info("%s, bdg support 1", __func__);
	} else {
		pr_info("%s, bdg support 0", __func__);
		bdg_support = 0;
	}
}
*/
static int lcm_probe(struct mipi_dsi_device *dsi)
{
	struct device *dev = &dsi->dev;
	struct device_node *dsi_node, *remote_node = NULL, *endpoint = NULL;
	struct lcm *ctx;
	struct device_node *backlight;
	unsigned int value;
	int ret;

	pr_info("%s+\n", __func__);

#ifndef BYPASSI2C
	pr_debug("[LCM][I2C] %s\n", __func__);
	i2c_add_driver(&_lcm_i2c_driver);
	pr_debug("[LCM][I2C] %s success\n", __func__);
#endif
	dsi_node = of_get_parent(dev->of_node);
	if (dsi_node) {
		endpoint = of_graph_get_next_endpoint(dsi_node, NULL);
		if (endpoint) {
			remote_node = of_graph_get_remote_port_parent(endpoint);
			if (!remote_node) {
				pr_info("No panel connected,skip probe lcm\n");
				return -ENODEV;
			}
			pr_info("device node name:%s\n", remote_node->name);
		}
	}
	if (remote_node != dev->of_node) {
		pr_info("%s+ skip probe due to not current lcm\n", __func__);
		return -ENODEV;
	}

	ctx = devm_kzalloc(dev, sizeof(struct lcm), GFP_KERNEL);
	if (!ctx)
		return -ENOMEM;

	mipi_dsi_set_drvdata(dsi, ctx);

	ctx->dev = dev;
	dsi->lanes = 4;
	dsi->format = MIPI_DSI_FMT_RGB888;
	//dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE |
     //                      MIPI_DSI_MODE_LPM | MIPI_DSI_MODE_NO_EOT_PACKET;
                           
	dsi->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE;

	ret = of_property_read_u32(dev->of_node, "gate-ic", &value);
	if (ret < 0)
		value = 0;
	else
		ctx->gate_ic = value;

	backlight = of_parse_phandle(dev->of_node, "backlight", 0);
	if (backlight) {
		ctx->backlight = of_find_backlight_by_node(backlight);
		of_node_put(backlight);
		pr_info("plz backlight success!\n");
		if (!ctx->backlight)
			return -EPROBE_DEFER;
	}

	ctx->lcm_iovcc = devm_gpiod_get(dev, "lcm_iovcc", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->lcm_iovcc)) {
		dev_info(dev, "%s: cannot get lcm_iovcc-gpios %ld\n",
			__func__, PTR_ERR(ctx->lcm_iovcc));
		return PTR_ERR(ctx->lcm_iovcc);
	}
	gpiod_set_value(ctx->lcm_iovcc, 1);
	mdelay(10);
	devm_gpiod_put(dev, ctx->lcm_iovcc);
	
	ctx->bias_pos = devm_gpiod_get(ctx->dev, "lcm_avdd", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->bias_pos)) {
		dev_info(ctx->dev, "%s: cannot get lcm_avdd-gpios %ld\n",
			__func__, PTR_ERR(ctx->bias_pos));
		return PTR_ERR(ctx->bias_pos);
	}
	
	ctx->bias_neg =	devm_gpiod_get(ctx->dev, "lcm_avee", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->bias_neg)) {
		dev_info(ctx->dev, "%s: cannot get lcm_avee-gpios %ld\n",
			__func__, PTR_ERR(ctx->bias_neg));
		return PTR_ERR(ctx->bias_neg);
	}

	_lcm_i2c_write_bytes(0x00,0x12);
	_lcm_i2c_write_bytes(0x01,0x12);
	mdelay(3);
	gpiod_set_value(ctx->bias_pos, 1);
	mdelay(3);
	devm_gpiod_put(ctx->dev, ctx->bias_pos);
	mdelay(3);
	gpiod_set_value(ctx->bias_neg, 1);
	mdelay(3);
	devm_gpiod_put(ctx->dev, ctx->bias_neg);
	mdelay(10);

	ctx->reset_gpio = devm_gpiod_get(dev, "reset", GPIOD_OUT_HIGH);
	if (IS_ERR(ctx->reset_gpio)) {
		dev_info(dev, "%s: cannot get reset-gpios %ld\n",
			__func__, PTR_ERR(ctx->reset_gpio));
			pr_info("plz reset error\n");
		return PTR_ERR(ctx->reset_gpio);
	}
	devm_gpiod_put(dev, ctx->reset_gpio);
	
	ctx->prepared = true;
	ctx->enabled = true;

	drm_panel_init(&ctx->panel, dev, &lcm_drm_funcs, DRM_MODE_CONNECTOR_DSI);

	drm_panel_add(&ctx->panel);

	ret = mipi_dsi_attach(dsi);
	if (ret < 0){
		pr_info("plz mipi_dsi_attach error\n");
		drm_panel_remove(&ctx->panel);
	}
		
	//check_is_bdg_support(dev);
	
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

#ifndef BYPASSI2C
	i2c_del_driver(&_lcm_i2c_driver);
#endif
}

static const struct of_device_id lcm_of_match[] = {
	{ .compatible = "jd9366t,hdplus1280,boe,lcd", },
	{ }
};

MODULE_DEVICE_TABLE(of, lcm_of_match);

static struct mipi_dsi_driver lcm_driver = {
	.probe = lcm_probe,
	.remove = lcm_remove,
	.driver = {
		.name = "panel-jd9366t-dsi-vdo-hdp-boe-800-1280",
		.owner = THIS_MODULE,
		.of_match_table = lcm_of_match,
	},
};

module_mipi_dsi_driver(lcm_driver);

MODULE_AUTHOR("MEDIATEK");
MODULE_DESCRIPTION("plz jd9366t VDO LCD Panel Driver");
MODULE_LICENSE("GPL v2");
