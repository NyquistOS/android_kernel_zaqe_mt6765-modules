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

lcm_dcs_write_seq_static(ctx, 0xB9, 0x83, 0x10, 0x21, 0x55, 0x00);
lcm_dcs_write_seq_static(ctx, 0xE0, 0x00, 0x07, 0x10, 0x17, 0x1D, 0x31, 0x48, 0x4D, 0x50, 0x4D, 0x64, 0x6C, 0x6D, 0x7A, 0x7A, 0x7F, 0x8A, 0x99, 0x9D, 0x50, 0x57, 0x60, 0x73, 0x00, 0x04, 0x0E, 0x13, 0x1C, 0x30, 0x48, 0x4D, 0x50, 0x4D, 0x64, 0x6C, 0x6D, 0x7A, 0x7A, 0x7F, 0x8A, 0x99, 0x9D, 0x50, 0x57, 0x60, 0x73);
//lcm_dcs_write_seq_static(ctx, 0xCF, 0xFF),//打开后会开启自测模式
lcm_dcs_write_seq_static(ctx, 0xB1, 0x2C, 0xAB, 0xAB, 0x27, 0xE7, 0x32, 0xCD, 0x43, 0x36, 0x36, 0x36, 0x36, 0x32, 0x8B, 0x11, 0x65, 0x00, 0x88, 0xFA, 0xFF, 0xFF, 0x8F, 0xFF, 0x08, 0x9A, 0x33);
lcm_dcs_write_seq_static(ctx, 0xB2, 0x00, 0x47, 0xB0, 0x80, 0x01, 0x22, 0x3E, 0x3C, 0x8F, 0x00, 0x00, 0x00, 0x00, 0x88, 0x61);
lcm_dcs_write_seq_static(ctx, 0xB4, 0x58, 0x58, 0x58, 0x58, 0x58, 0x58, 0x58, 0x58, 0x58, 0x58, 0x01, 0x8C, 0x01, 0x00, 0x03, 0x05, 0x03);
lcm_dcs_write_seq_static(ctx, 0xB6, 0x63, 0x63, 0x03);
lcm_dcs_write_seq_static(ctx, 0xE9, 0xCD);
lcm_dcs_write_seq_static(ctx, 0xBA, 0x84);
lcm_dcs_write_seq_static(ctx, 0xE9, 0x3F);
lcm_dcs_write_seq_static(ctx, 0xBC, 0x1B, 0x00);
lcm_dcs_write_seq_static(ctx, 0xBE, 0x20);
lcm_dcs_write_seq_static(ctx, 0xBF, 0xFC, 0xC4, 0x80, 0x9C, 0x36, 0x00, 0x0D, 0x04);
lcm_dcs_write_seq_static(ctx, 0xC0, 0x34, 0x34, 0x22, 0x11, 0x22, 0xA0, 0x31, 0x08, 0xF5, 0x03);
lcm_dcs_write_seq_static(ctx, 0xC2, 0x43, 0xFF, 0x00);
lcm_dcs_write_seq_static(ctx, 0xC7, 0x0D, 0x83, 0x14, 0xAF, 0x24, 0x89, 0x00, 0x00, 0xBE, 0x00, 0x60, 0x80, 0x03, 0xB2, 0x04, 0x60, 0x10, 0x80, 0x22, 0x40);
lcm_dcs_write_seq_static(ctx, 0xE9, 0xC6);
lcm_dcs_write_seq_static(ctx, 0xC8, 0x97);
lcm_dcs_write_seq_static(ctx, 0xE9, 0x3F);
lcm_dcs_write_seq_static(ctx, 0xC9, 0x00, 0x1E, 0x13, 0x88, 0x01);
lcm_dcs_write_seq_static(ctx, 0xCB, 0x08, 0x13, 0x07, 0x00, 0x0D, 0xBA);//0x08, 0x9F);
lcm_dcs_write_seq_static(ctx, 0xCC, 0x0E, 0x03, 0x44);
lcm_dcs_write_seq_static(ctx, 0xE9, 0xC4);
lcm_dcs_write_seq_static(ctx, 0xD0, 0x03);
lcm_dcs_write_seq_static(ctx, 0xE9, 0x3F);
lcm_dcs_write_seq_static(ctx, 0xD1, 0x37, 0x06, 0x00, 0x02, 0x04, 0x2C, 0xFF);
lcm_dcs_write_seq_static(ctx, 0xD2, 0x01);
lcm_dcs_write_seq_static(ctx, 0xD3, 0x06, 0x00, 0x00, 0x00, 0x00, 0x08, 0x08, 0x08, 0x08, 0x37, 0x07, 0x74, 0x37, 0x20, 0x20, 0x03, 0x03, 0x32, 0x10, 0x1B, 0x00, 0x1B, 0x32, 0x17, 0xAA, 0x07, 0xAA, 0x32, 0x10, 0x08, 0x00, 0x08, 0x00, 0x00);
lcm_dcs_write_seq_static(ctx, 0xD5, 0x25, 0x25, 0x24, 0x24, 0x19, 0x19, 0x18, 0x18, 0x18, 0x18, 0x1E, 0x1E, 0x1F, 0x1F, 0x18, 0x18, 0x00, 0x00, 0x01, 0x01, 0x02, 0x02, 0x03, 0x03, 0x04, 0x04, 0x05, 0x05, 0x06, 0x06, 0x07, 0x07, 0x21, 0x21, 0x20, 0x20, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18);
lcm_dcs_write_seq_static(ctx, 0xD6, 0x20, 0x20, 0x21, 0x21, 0x18, 0x18, 0x19, 0x19, 0x18, 0x18, 0x1E, 0x1E, 0x1F, 0x1F, 0x40, 0x40, 0x07, 0x07, 0x06, 0x06, 0x05, 0x05, 0x04, 0x04, 0x03, 0x03, 0x02, 0x02, 0x01, 0x01, 0x00, 0x00, 0x24, 0x24, 0x25, 0x25, 0x40, 0x40, 0x18, 0x18, 0x18, 0x18, 0x18, 0x18);
lcm_dcs_write_seq_static(ctx, 0xD8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00);
lcm_dcs_write_seq_static(ctx, 0xE1, 0x11, 0x00, 0x00, 0x89, 0x30, 0x80, 0x07, 0x80, 0x02, 0x58, 0x00, 0x28, 0x02, 0x58, 0x02, 0x58, 0x02, 0x00, 0x02, 0x2C, 0x00, 0x20, 0x04, 0x12, 0x00, 0x08, 0x00, 0x0C, 0x02, 0x77, 0x02, 0x4A, 0x18, 0x00, 0x10, 0xF0, 0x03, 0x0C, 0x20, 0x00, 0x06, 0x0B, 0x0B, 0x33, 0x0E);
lcm_dcs_write_seq_static(ctx, 0xE7, 0x3A, 0x0A, 0x0A, 0x5D, 0x33, 0x5D, 0x01, 0x35, 0x5D, 0x14, 0x14, 0x00, 0x00, 0x00, 0x00, 0x19, 0x0C, 0x01, 0x02, 0x00, 0x33, 0x02, 0x04, 0x18, 0x01, 0x69, 0x77);
lcm_dcs_write_seq_static(ctx, 0xBD, 0x01);
lcm_dcs_write_seq_static(ctx, 0xB1, 0x01, 0x7F, 0x11, 0xFD);
lcm_dcs_write_seq_static(ctx, 0xCB, 0x80);
lcm_dcs_write_seq_static(ctx, 0xE9, 0xC5);
lcm_dcs_write_seq_static(ctx, 0xD3, 0x20, 0x00, 0x00, 0x80, 0x80, 0x0C, 0x81);
lcm_dcs_write_seq_static(ctx, 0xE9, 0x3F);
lcm_dcs_write_seq_static(ctx, 0xE1, 0x40, 0x09, 0xBE, 0x19, 0xFC, 0x19, 0xFA, 0x19, 0xF8, 0x1A, 0x38, 0x1A, 0x78, 0x1A, 0xB6, 0x2A, 0xF6, 0x2B, 0x34, 0x2B, 0x74, 0x3B, 0x74, 0x6B, 0xF4);
lcm_dcs_write_seq_static(ctx, 0xE7, 0x01, 0x00, 0xB4, 0x01, 0xC8, 0x09, 0xB4, 0x0A, 0xA0, 0x00, 0x04);
lcm_dcs_write_seq_static(ctx, 0xBD, 0x02);
lcm_dcs_write_seq_static(ctx, 0xCB, 0x03, 0x07, 0x00, 0x09, 0x67);
lcm_dcs_write_seq_static(ctx, 0xBF, 0xF2);
lcm_dcs_write_seq_static(ctx, 0xD8, 0xFF, 0xFE, 0xFF, 0xFF, 0xFA, 0xB0, 0xFF, 0xFE, 0xFF, 0xFF, 0xFA, 0xB0);
lcm_dcs_write_seq_static(ctx, 0xE7, 0xFD, 0x03, 0xFD, 0x03, 0xFD, 0x03, 0x02, 0x02, 0x02, 0x06, 0x00, 0x06, 0x81, 0x02, 0x40, 0x00, 0x20, 0x73, 0x01, 0x00, 0x03, 0x02, 0x01, 0x00);
lcm_dcs_write_seq_static(ctx, 0xBD, 0x03);
lcm_dcs_write_seq_static(ctx, 0xD8, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xA0, 0xAA, 0xAA, 0xAA, 0xAA, 0xAA, 0xA0, 0xFF, 0xFE, 0xFF, 0xFF, 0xFA, 0xB0, 0xFF, 0xFE, 0xFF, 0xFF, 0xFA);
lcm_dcs_write_seq_static(ctx, 0xE1, 0x00);
lcm_dcs_write_seq_static(ctx, 0xE9, 0xC6);
lcm_dcs_write_seq_static(ctx, 0xB4, 0x03, 0xFF, 0xF8);
lcm_dcs_write_seq_static(ctx, 0xE9, 0x3F);
lcm_dcs_write_seq_static(ctx, 0xBD, 0x00);
lcm_dcs_write_seq_static(ctx, 0xE9, 0xC4);
lcm_dcs_write_seq_static(ctx, 0xBA, 0x96);
lcm_dcs_write_seq_static(ctx, 0xE9, 0x3F);
lcm_dcs_write_seq_static(ctx, 0xBD, 0x01);
lcm_dcs_write_seq_static(ctx, 0xE9, 0xC5);
lcm_dcs_write_seq_static(ctx, 0xBA, 0x4F);
lcm_dcs_write_seq_static(ctx, 0xE9, 0x3F);
lcm_dcs_write_seq_static(ctx, 0xBD, 0x00);
lcm_dcs_write_seq_static(ctx, 0xBE, 0x21, 0x96);
lcm_dcs_write_seq_static(ctx, 0xD9, 0x3F, 0x04);
lcm_dcs_write_seq_static(ctx, 0x11, 0x00);
msleep(120);
lcm_dcs_write_seq_static(ctx, 0x29, 0x00);
msleep(50);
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

#define FRAME_WIDTH                 1200
#define FRAME_HEIGHT                1920

#define PHYSICAL_WIDTH              71000
#define PHYSICAL_HEIGHT             150000
#define VAC (1920)
#define HAC (1200)

#define VSA                         8
#define VBP                         28
#define HSA                         20
#define HBP                         40

/*Parameter setting for mode 0 Start*/
#define MODE_0_FPS                  60
#define MODE_0_VFP                  320
#define MODE_0_HFP                  60
/*Parameter setting for mode 0 End*/

/*Parameter setting for mode 1 Start*/
#define MODE_1_FPS                  90
#define MODE_1_VFP                  80
#define MODE_1_HFP                  165
/*Parameter setting for mode 1 End*/

#define PLL_CLK                550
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
	{ .compatible = "hx83102j,hdplus1920,lcd", },
	{ }
};

MODULE_DEVICE_TABLE(of, lcm_of_match);

static struct mipi_dsi_driver lcm_driver = {
	.probe = lcm_probe,
	.remove = lcm_remove,
	.driver = {
		.name = "panel-hx83102j-dsi-vdo-fhdp-1920-1200",
		.owner = THIS_MODULE,
		.of_match_table = lcm_of_match,
	},
};

module_mipi_dsi_driver(lcm_driver);

MODULE_AUTHOR("MEDIATEK");
MODULE_DESCRIPTION("plz ilitek_7807 VDO LCD Panel Driver");
MODULE_LICENSE("GPL v2");
