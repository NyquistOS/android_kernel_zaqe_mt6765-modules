// SPDX-License-Identifier: GPL-2.0-only
/*
 * wsp6580q.c -- Winsemi WSP6580Q anti-pop audio switch driver
 *
 * The WSP6580Q sits between the DAC outputs and the headphone jack and
 * is controlled through two select lines (one per channel) driven
 * together: high connects the DAC output to the jack, low mutes it.
 *
 * The switch is bound to the sound card as an auxiliary device and
 * exposes the "Anti-Pop Switch" control. The audio HAL connects the
 * switch after the DAC in front of it is powered and settled, and
 * disconnects it before the DAC powers down, which together with the
 * part's built-in pop suppression keeps the headphone output click-free.
 *
 * The two-line control scheme was recovered from the stock firmware.
 *
 * Copyright (C) 2026 Iscle <albertiscle9@gmail.com>
 */

#include <linux/bitmap.h>
#include <linux/bits.h>
#include <linux/gpio/consumer.h>
#include <linux/module.h>
#include <linux/mod_devicetable.h>
#include <linux/platform_device.h>
#include <sound/soc.h>

struct wsp6580q_priv {
	struct gpio_descs *sel_gpios;
	bool connected;
};

static void wsp6580q_set_connected(struct wsp6580q_priv *wsp6580q,
				   bool connected)
{
	DECLARE_BITMAP(values, BITS_PER_TYPE(long));

	if (connected)
		bitmap_fill(values, wsp6580q->sel_gpios->ndescs);
	else
		bitmap_zero(values, wsp6580q->sel_gpios->ndescs);

	gpiod_set_array_value_cansleep(wsp6580q->sel_gpios->ndescs,
				       wsp6580q->sel_gpios->desc,
				       wsp6580q->sel_gpios->info, values);
	wsp6580q->connected = connected;
}

static int wsp6580q_switch_get(struct snd_kcontrol *kcontrol,
			       struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component =
		snd_soc_kcontrol_component(kcontrol);
	struct wsp6580q_priv *wsp6580q =
		snd_soc_component_get_drvdata(component);

	ucontrol->value.integer.value[0] = wsp6580q->connected;
	return 0;
}

static int wsp6580q_switch_put(struct snd_kcontrol *kcontrol,
			       struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component =
		snd_soc_kcontrol_component(kcontrol);
	struct wsp6580q_priv *wsp6580q =
		snd_soc_component_get_drvdata(component);
	bool connect = ucontrol->value.integer.value[0];

	if (connect == wsp6580q->connected)
		return 0;

	wsp6580q_set_connected(wsp6580q, connect);
	return 1;
}

static const struct snd_kcontrol_new wsp6580q_controls[] = {
	SOC_SINGLE_BOOL_EXT("Switch", 0,
			    wsp6580q_switch_get, wsp6580q_switch_put),
};

static const struct snd_soc_component_driver wsp6580q_component_driver = {
	.controls		= wsp6580q_controls,
	.num_controls		= ARRAY_SIZE(wsp6580q_controls),
};

static int wsp6580q_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct wsp6580q_priv *wsp6580q;

	wsp6580q = devm_kzalloc(dev, sizeof(*wsp6580q), GFP_KERNEL);
	if (!wsp6580q)
		return -ENOMEM;

	/* keep the switch disconnected until the DAC is powered */
	wsp6580q->sel_gpios = devm_gpiod_get_array(dev, "sel", GPIOD_OUT_LOW);
	if (IS_ERR(wsp6580q->sel_gpios))
		return dev_err_probe(dev, PTR_ERR(wsp6580q->sel_gpios),
				     "failed to get sel gpios\n");

	if (wsp6580q->sel_gpios->ndescs > BITS_PER_TYPE(long))
		return dev_err_probe(dev, -EINVAL, "too many sel gpios\n");

	platform_set_drvdata(pdev, wsp6580q);

	return devm_snd_soc_register_component(dev,
					       &wsp6580q_component_driver,
					       NULL, 0);
}

static const struct of_device_id wsp6580q_of_match[] = {
	{ .compatible = "winsemi,wsp6580q" },
	{ }
};
MODULE_DEVICE_TABLE(of, wsp6580q_of_match);

static struct platform_driver wsp6580q_driver = {
	.driver = {
		.name = "wsp6580q",
		.of_match_table = wsp6580q_of_match,
	},
	.probe = wsp6580q_probe,
};
module_platform_driver(wsp6580q_driver);

MODULE_DESCRIPTION("Winsemi WSP6580Q anti-pop audio switch driver");
MODULE_AUTHOR("Iscle <albertiscle9@gmail.com>");
MODULE_LICENSE("GPL");
