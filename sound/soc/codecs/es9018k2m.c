// SPDX-License-Identifier: GPL-2.0-only
/*
 * es9018k2m.c -- ESS ES9018K2M SABRE32 Reference DAC ASoC codec driver
 *
 * The ES9018K2M is a stereo 32-bit hi-fi DAC controlled over I2C.
 * This driver supports the serial (I2S) input in clock-consumer mode
 * with the chip clocked from a local oscillator (asynchronous mode,
 * the internal DPLL locks to the incoming serial stream).
 *
 * Two chips are commonly used in a dual-mono configuration, one per
 * channel; the "ess,mono-channel" device tree property selects which
 * channel a chip reproduces on both of its outputs.
 *
 * The chip is powered from the "vcc" supply and optionally held in
 * reset through "reset-gpios". Power is gated by the "Ext DAC Switch"
 * control so the DAC is only powered while the audio path to it is up.
 *
 * On MediaTek legacy-audio designs the serial audio data reaches the
 * DAC directly from the AFE (out of band from ASoC), so this codec is
 * normally bound to the sound card as an auxiliary device rather than
 * on a DAI link: it exposes the "Ext DAC Switch" control which the
 * audio HAL turns on and off as part of the output device sequence,
 * powering, configuring (fixed 32-bit I2S) and unmuting the DAC. A DAI
 * is still provided so the same driver can be used on a conventional
 * DAI-link design, where the serial word length is tracked per stream.
 *
 * Copyright (C) 2026 Iscle <albertiscle9@gmail.com>
 */

#include <linux/delay.h>
#include <linux/gpio/consumer.h>
#include <linux/i2c.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regmap.h>
#include <linux/regulator/consumer.h>
#include <sound/pcm_params.h>
#include <sound/soc.h>
#include <sound/tlv.h>

/* Register map */
#define ES9018K2M_SYSTEM_SETTING	0x00
#define ES9018K2M_INPUT_CONFIG		0x01
#define ES9018K2M_AUTOMUTE_TIME		0x04
#define ES9018K2M_AUTOMUTE_LEVEL	0x05
#define ES9018K2M_DEEMPHASIS		0x06
#define ES9018K2M_GENERAL_SETTING	0x07
#define ES9018K2M_GPIO_CONFIG		0x08
#define ES9018K2M_W_MODE_CONTROL	0x09
#define ES9018K2M_V_MODE_CONTROL	0x0a
#define ES9018K2M_CHANNEL_MAP		0x0b
#define ES9018K2M_DPLL			0x0c
#define ES9018K2M_THD_COMPENSATION	0x0d
#define ES9018K2M_SOFT_START		0x0e
#define ES9018K2M_VOLUME1		0x0f
#define ES9018K2M_VOLUME2		0x10
#define ES9018K2M_MASTER_TRIM0		0x11
#define ES9018K2M_MASTER_TRIM1		0x12
#define ES9018K2M_MASTER_TRIM2		0x13
#define ES9018K2M_MASTER_TRIM3		0x14
#define ES9018K2M_INPUT_SELECT		0x15
#define ES9018K2M_2ND_HARMONIC_COMP0	0x16
#define ES9018K2M_2ND_HARMONIC_COMP1	0x17
#define ES9018K2M_3RD_HARMONIC_COMP0	0x18
#define ES9018K2M_3RD_HARMONIC_COMP1	0x19
#define ES9018K2M_FIR_ADDR		0x1a
#define ES9018K2M_FIR_DATA1		0x1b
#define ES9018K2M_FIR_DATA2		0x1c
#define ES9018K2M_FIR_DATA3		0x1d
#define ES9018K2M_FIR_CONTROL		0x1e
#define ES9018K2M_CHIP_STATUS		0x40

#define ES9018K2M_MAX_REGISTER		0x5d

/* ES9018K2M_SYSTEM_SETTING */
#define ES9018K2M_SOFT_RESET		BIT(0)

/* ES9018K2M_INPUT_CONFIG */
#define ES9018K2M_SERIAL_LENGTH_MASK	GENMASK(7, 6)
#define ES9018K2M_SERIAL_LENGTH_16	(0x0 << 6)
#define ES9018K2M_SERIAL_LENGTH_24	(0x1 << 6)
#define ES9018K2M_SERIAL_LENGTH_32	(0x2 << 6)
#define ES9018K2M_SERIAL_MODE_MASK	GENMASK(5, 4)
#define ES9018K2M_SERIAL_MODE_I2S	(0x0 << 4)

/* ES9018K2M_GENERAL_SETTING */
#define ES9018K2M_MUTE_MASK		GENMASK(1, 0)
#define ES9018K2M_MUTE			(0x3 << 0)

/* ES9018K2M_CHANNEL_MAP */
#define ES9018K2M_CH_MAP_MASK		GENMASK(1, 0)
#define ES9018K2M_CH_MAP_MONO_LEFT	0x0
#define ES9018K2M_CH_MAP_STEREO		0x2
#define ES9018K2M_CH_MAP_MONO_RIGHT	0x3

/* reset pin timing used by the stock firmware */
#define ES9018K2M_RESET_PULSE_MS	1
#define ES9018K2M_RESET_SETTLE_MS	4

struct es9018k2m_priv {
	struct regmap *regmap;
	struct regulator *vcc;
	struct gpio_desc *reset_gpio;
	struct mutex lock;	/* serialises enable against controls */
	unsigned int channel_map;
	bool enabled;
	bool playback_muted;
};

static const struct reg_default es9018k2m_reg_defaults[] = {
	{ ES9018K2M_SYSTEM_SETTING,	0x00 },
	{ ES9018K2M_INPUT_CONFIG,	0x8c },
	{ ES9018K2M_AUTOMUTE_TIME,	0x00 },
	{ ES9018K2M_AUTOMUTE_LEVEL,	0x68 },
	{ ES9018K2M_DEEMPHASIS,		0x42 },
	{ ES9018K2M_GENERAL_SETTING,	0x80 },
	{ ES9018K2M_GPIO_CONFIG,	0x10 },
	{ ES9018K2M_V_MODE_CONTROL,	0x05 },
	{ ES9018K2M_CHANNEL_MAP,	0x02 },
	{ ES9018K2M_DPLL,		0x5a },
	{ ES9018K2M_THD_COMPENSATION,	0x40 },
	{ ES9018K2M_SOFT_START,		0x8a },
	{ ES9018K2M_VOLUME1,		0x00 },
	{ ES9018K2M_VOLUME2,		0x00 },
	{ ES9018K2M_MASTER_TRIM0,	0xff },
	{ ES9018K2M_MASTER_TRIM1,	0xff },
	{ ES9018K2M_MASTER_TRIM2,	0xff },
	{ ES9018K2M_MASTER_TRIM3,	0x7f },
	{ ES9018K2M_INPUT_SELECT,	0x00 },
};

/*
 * Board tuning recovered from the stock firmware: raised serial DPLL
 * bandwidth for asynchronous (local oscillator) operation, and THD
 * compensation enabled with coefficients matched to the output stage.
 */
static const struct reg_sequence es9018k2m_init_seq[] = {
	{ 0x02,				0x18 },
	{ 0x03,				0x10 },
	{ ES9018K2M_DEEMPHASIS,		0x4a },
	{ ES9018K2M_W_MODE_CONTROL,	0x22 },
	{ ES9018K2M_DPLL,		0x8a },
	{ ES9018K2M_THD_COMPENSATION,	0x00 },
	{ ES9018K2M_2ND_HARMONIC_COMP0,	0xd0 },
	{ ES9018K2M_2ND_HARMONIC_COMP1,	0xff },
	{ ES9018K2M_3RD_HARMONIC_COMP0,	0x90 },
	{ ES9018K2M_3RD_HARMONIC_COMP1,	0xf6 },
};

static bool es9018k2m_writeable_reg(struct device *dev, unsigned int reg)
{
	return reg <= ES9018K2M_FIR_CONTROL;
}

static bool es9018k2m_readable_reg(struct device *dev, unsigned int reg)
{
	if (es9018k2m_writeable_reg(dev, reg))
		return true;

	return reg >= ES9018K2M_CHIP_STATUS && reg <= ES9018K2M_MAX_REGISTER;
}

static bool es9018k2m_volatile_reg(struct device *dev, unsigned int reg)
{
	/* the soft reset bit self-restores, status registers are read-only */
	return reg == ES9018K2M_SYSTEM_SETTING || reg >= ES9018K2M_CHIP_STATUS;
}

static const struct regmap_config es9018k2m_regmap_config = {
	.reg_bits = 8,
	.val_bits = 8,
	.max_register = ES9018K2M_MAX_REGISTER,

	.reg_defaults = es9018k2m_reg_defaults,
	.num_reg_defaults = ARRAY_SIZE(es9018k2m_reg_defaults),

	.writeable_reg = es9018k2m_writeable_reg,
	.readable_reg = es9018k2m_readable_reg,
	.volatile_reg = es9018k2m_volatile_reg,

	.cache_type = REGCACHE_MAPLE,
};

static void es9018k2m_reset_pulse(struct es9018k2m_priv *es9018k2m)
{
	if (!es9018k2m->reset_gpio)
		return;

	/* reset sequence and timing taken from the stock firmware */
	gpiod_set_value_cansleep(es9018k2m->reset_gpio, 0);
	msleep(ES9018K2M_RESET_PULSE_MS);
	gpiod_set_value_cansleep(es9018k2m->reset_gpio, 1);
	msleep(ES9018K2M_RESET_PULSE_MS);
	gpiod_set_value_cansleep(es9018k2m->reset_gpio, 0);
	msleep(ES9018K2M_RESET_SETTLE_MS);
}

static int es9018k2m_power_on(struct es9018k2m_priv *es9018k2m)
{
	int ret;

	ret = regulator_enable(es9018k2m->vcc);
	if (ret < 0)
		return ret;

	es9018k2m_reset_pulse(es9018k2m);

	regcache_cache_only(es9018k2m->regmap, false);

	ret = regcache_sync(es9018k2m->regmap);
	if (ret < 0) {
		/* Leave a clean, balanced state on a mid-power-on I2C failure:
		 * without this the caller returns with the rail still enabled and
		 * enabled==false, so the next attempt calls regulator_enable()
		 * again -> the shared DAC rail refcount never drops and the chip
		 * stays half-programmed/muted. Undo the enable and re-dirty the
		 * cache so a retry re-runs the full init. */
		regcache_cache_only(es9018k2m->regmap, true);
		regcache_mark_dirty(es9018k2m->regmap);
		gpiod_set_value_cansleep(es9018k2m->reset_gpio, 1);
		regulator_disable(es9018k2m->vcc);
	}

	return ret;
}

static void es9018k2m_power_off(struct es9018k2m_priv *es9018k2m)
{
	regcache_cache_only(es9018k2m->regmap, true);
	regcache_mark_dirty(es9018k2m->regmap);
	gpiod_set_value_cansleep(es9018k2m->reset_gpio, 1);
	regulator_disable(es9018k2m->vcc);
}

static int es9018k2m_set_mute(struct es9018k2m_priv *es9018k2m, bool mute)
{
	return regmap_update_bits(es9018k2m->regmap, ES9018K2M_GENERAL_SETTING,
				  ES9018K2M_MUTE_MASK,
				  mute ? ES9018K2M_MUTE : 0);
}

static int es9018k2m_enable(struct es9018k2m_priv *es9018k2m, bool enable)
{
	int ret = 0;

	mutex_lock(&es9018k2m->lock);

	if (enable == es9018k2m->enabled)
		goto out;

	if (enable) {
		ret = es9018k2m_power_on(es9018k2m);
		if (ret < 0)
			goto out;
		ret = es9018k2m_set_mute(es9018k2m, es9018k2m->playback_muted);
		if (ret < 0) {
			es9018k2m_power_off(es9018k2m);
			goto out;
		}
	} else {
		es9018k2m_set_mute(es9018k2m, true);
		es9018k2m_power_off(es9018k2m);
	}

	es9018k2m->enabled = enable;
out:
	mutex_unlock(&es9018k2m->lock);
	return ret;
}

static int es9018k2m_switch_get(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component =
		snd_soc_kcontrol_component(kcontrol);
	struct es9018k2m_priv *es9018k2m =
		snd_soc_component_get_drvdata(component);

	ucontrol->value.integer.value[0] = es9018k2m->enabled;
	return 0;
}

static int es9018k2m_switch_put(struct snd_kcontrol *kcontrol,
				struct snd_ctl_elem_value *ucontrol)
{
	struct snd_soc_component *component =
		snd_soc_kcontrol_component(kcontrol);
	struct es9018k2m_priv *es9018k2m =
		snd_soc_component_get_drvdata(component);
	bool enable = ucontrol->value.integer.value[0];
	int ret;

	if (enable == es9018k2m->enabled)
		return 0;

	ret = es9018k2m_enable(es9018k2m, enable);
	if (ret < 0) {
		dev_err(component->dev, "failed to %s: %d\n",
			enable ? "enable" : "disable", ret);
		return ret;
	}

	return 1;
}

static int es9018k2m_playback_get(struct snd_kcontrol *kcontrol,
                                struct snd_ctl_elem_value *ucontrol)
{
    struct es9018k2m_priv *dac = snd_soc_component_get_drvdata(
            snd_soc_kcontrol_component(kcontrol));
    mutex_lock(&dac->lock);
    ucontrol->value.integer.value[0] = !dac->playback_muted;
    mutex_unlock(&dac->lock);
    return 0;
}

static int es9018k2m_playback_put(struct snd_kcontrol *kcontrol,
                                struct snd_ctl_elem_value *ucontrol)
{
    struct es9018k2m_priv *dac = snd_soc_component_get_drvdata(
            snd_soc_kcontrol_component(kcontrol));
    bool muted = !ucontrol->value.integer.value[0];
    int ret = 0;

    mutex_lock(&dac->lock);
    if (dac->playback_muted != muted) {
        ret = es9018k2m_set_mute(dac, muted || !dac->enabled);
        if (!ret) {
            dac->playback_muted = muted;
            ret = 1;
        }
    }
    mutex_unlock(&dac->lock);
    return ret;
}

/* -127.5 dB to 0 dB in 0.5 dB steps; mute is a separate control. */
static const DECLARE_TLV_DB_SCALE(es9018k2m_vol_tlv, -12750, 50, 0);

static const struct snd_kcontrol_new es9018k2m_controls[] = {
    SOC_SINGLE_BOOL_EXT("Digital Playback Switch", 0,
                        es9018k2m_playback_get, es9018k2m_playback_put),
	SOC_DOUBLE_R_TLV("Digital Playback Volume",
			 ES9018K2M_VOLUME1, ES9018K2M_VOLUME2,
			 0, 255, 1, es9018k2m_vol_tlv),
	SOC_SINGLE_BOOL_EXT("Ext DAC Switch", 0,
			    es9018k2m_switch_get, es9018k2m_switch_put),
};

static const struct snd_soc_dapm_widget es9018k2m_dapm_widgets[] = {
	SND_SOC_DAPM_DAC("DAC", "Playback", SND_SOC_NOPM, 0, 0),
	SND_SOC_DAPM_OUTPUT("OUT"),
};

static const struct snd_soc_dapm_route es9018k2m_dapm_routes[] = {
	{ "OUT", NULL, "DAC" },
};

static int es9018k2m_hw_params(struct snd_pcm_substream *substream,
			       struct snd_pcm_hw_params *params,
			       struct snd_soc_dai *dai)
{
	struct snd_soc_component *component = dai->component;
	struct es9018k2m_priv *es9018k2m =
		snd_soc_component_get_drvdata(component);
	unsigned int length;

	switch (params_width(params)) {
	case 16:
		length = ES9018K2M_SERIAL_LENGTH_16;
		break;
	case 24:
		length = ES9018K2M_SERIAL_LENGTH_24;
		break;
	case 32:
		length = ES9018K2M_SERIAL_LENGTH_32;
		break;
	default:
		return -EINVAL;
	}

	return regmap_update_bits(es9018k2m->regmap, ES9018K2M_INPUT_CONFIG,
				  ES9018K2M_SERIAL_LENGTH_MASK |
				  ES9018K2M_SERIAL_MODE_MASK,
				  length | ES9018K2M_SERIAL_MODE_I2S);
}

static int es9018k2m_set_fmt(struct snd_soc_dai *dai, unsigned int fmt)
{
	struct snd_soc_component *component = dai->component;

	switch (fmt & SND_SOC_DAIFMT_FORMAT_MASK) {
	case SND_SOC_DAIFMT_I2S:
		break;
	default:
		dev_err(component->dev, "unsupported dai format 0x%x\n", fmt);
		return -EINVAL;
	}

	switch (fmt & SND_SOC_DAIFMT_CLOCK_PROVIDER_MASK) {
	case SND_SOC_DAIFMT_CBC_CFC:
		break;
	default:
		dev_err(component->dev, "only clock-consumer mode supported\n");
		return -EINVAL;
	}

	return 0;
}

static int es9018k2m_mute_stream(struct snd_soc_dai *dai, int mute,
				 int direction)
{
	struct snd_soc_component *component = dai->component;
	struct es9018k2m_priv *es9018k2m =
		snd_soc_component_get_drvdata(component);

	return es9018k2m_set_mute(es9018k2m, mute);
}

static const struct snd_soc_dai_ops es9018k2m_dai_ops = {
	.hw_params = es9018k2m_hw_params,
	.set_fmt = es9018k2m_set_fmt,
	.mute_stream = es9018k2m_mute_stream,
	.no_capture_mute = 1,
};

#define ES9018K2M_RATES		(SNDRV_PCM_RATE_8000_192000)
#define ES9018K2M_FORMATS	(SNDRV_PCM_FMTBIT_S16_LE | \
				 SNDRV_PCM_FMTBIT_S24_LE | \
				 SNDRV_PCM_FMTBIT_S32_LE)

static struct snd_soc_dai_driver es9018k2m_dai = {
	.name = "es9018k2m-hifi",
	.playback = {
		.stream_name = "Playback",
		.channels_min = 2,
		.channels_max = 2,
		.rates = ES9018K2M_RATES,
		.formats = ES9018K2M_FORMATS,
	},
	.ops = &es9018k2m_dai_ops,
};

static int es9018k2m_component_probe(struct snd_soc_component *component)
{
	struct es9018k2m_priv *es9018k2m =
		snd_soc_component_get_drvdata(component);
	int ret;

	ret = regmap_multi_reg_write(es9018k2m->regmap, es9018k2m_init_seq,
				     ARRAY_SIZE(es9018k2m_init_seq));
	if (ret < 0)
		return ret;

	/* start muted, unmuted on stream start */
	ret = regmap_update_bits(es9018k2m->regmap, ES9018K2M_GENERAL_SETTING,
				 ES9018K2M_MUTE_MASK, ES9018K2M_MUTE);
	if (ret < 0)
		return ret;

	return regmap_update_bits(es9018k2m->regmap, ES9018K2M_CHANNEL_MAP,
				  ES9018K2M_CH_MAP_MASK,
				  es9018k2m->channel_map);
}

static void es9018k2m_component_remove(struct snd_soc_component *component)
{
	struct es9018k2m_priv *es9018k2m =
		snd_soc_component_get_drvdata(component);

	/* balance the "vcc" regulator if the DAC was left enabled */
	es9018k2m_enable(es9018k2m, false);
}

static const struct snd_soc_component_driver es9018k2m_component_driver = {
	.probe			= es9018k2m_component_probe,
	.remove			= es9018k2m_component_remove,
	.controls		= es9018k2m_controls,
	.num_controls		= ARRAY_SIZE(es9018k2m_controls),
	.dapm_widgets		= es9018k2m_dapm_widgets,
	.num_dapm_widgets	= ARRAY_SIZE(es9018k2m_dapm_widgets),
	.dapm_routes		= es9018k2m_dapm_routes,
	.num_dapm_routes	= ARRAY_SIZE(es9018k2m_dapm_routes),
	.use_pmdown_time	= 1,
	.endianness		= 1,
};

static int es9018k2m_parse_channel_map(struct device *dev,
				       struct es9018k2m_priv *es9018k2m)
{
	const char *channel;
	int ret;

	es9018k2m->channel_map = ES9018K2M_CH_MAP_STEREO;

	ret = device_property_read_string(dev, "ess,mono-channel", &channel);
	if (ret == -EINVAL)	/* property absent: stereo operation */
		return 0;
	if (ret < 0)
		return dev_err_probe(dev, ret,
				     "failed to read ess,mono-channel\n");

	if (!strcmp(channel, "left")) {
		es9018k2m->channel_map = ES9018K2M_CH_MAP_MONO_LEFT;
	} else if (!strcmp(channel, "right")) {
		es9018k2m->channel_map = ES9018K2M_CH_MAP_MONO_RIGHT;
	} else {
		dev_err(dev, "invalid ess,mono-channel value '%s'\n", channel);
		return -EINVAL;
	}

	return 0;
}

static int es9018k2m_i2c_probe(struct i2c_client *i2c)
{
	struct device *dev = &i2c->dev;
	struct es9018k2m_priv *es9018k2m;
	unsigned int status;
	int ret;

	es9018k2m = devm_kzalloc(dev, sizeof(*es9018k2m), GFP_KERNEL);
	if (!es9018k2m)
		return -ENOMEM;

	mutex_init(&es9018k2m->lock);

	es9018k2m->regmap = devm_regmap_init_i2c(i2c,
						 &es9018k2m_regmap_config);
	if (IS_ERR(es9018k2m->regmap))
		return dev_err_probe(dev, PTR_ERR(es9018k2m->regmap),
				     "failed to init regmap\n");

	es9018k2m->vcc = devm_regulator_get(dev, "vcc");
	if (IS_ERR(es9018k2m->vcc))
		return dev_err_probe(dev, PTR_ERR(es9018k2m->vcc),
				     "failed to get vcc supply\n");

	es9018k2m->reset_gpio = devm_gpiod_get_optional(dev, "reset",
							GPIOD_OUT_HIGH);
	if (IS_ERR(es9018k2m->reset_gpio))
		return dev_err_probe(dev, PTR_ERR(es9018k2m->reset_gpio),
				     "failed to get reset gpio\n");

	ret = es9018k2m_parse_channel_map(dev, es9018k2m);
	if (ret < 0)
		return ret;

	i2c_set_clientdata(i2c, es9018k2m);

	/* power up once to verify the chip responds */
	ret = regulator_enable(es9018k2m->vcc);
	if (ret < 0)
		return dev_err_probe(dev, ret, "failed to enable vcc\n");

	es9018k2m_reset_pulse(es9018k2m);

	ret = regmap_read(es9018k2m->regmap, ES9018K2M_CHIP_STATUS, &status);

	es9018k2m_power_off(es9018k2m);

	if (ret < 0)
		return dev_err_probe(dev, ret, "failed to read chip status\n");

	dev_dbg(dev, "chip status 0x%02x\n", status);

	return devm_snd_soc_register_component(dev,
					       &es9018k2m_component_driver,
					       &es9018k2m_dai, 1);
}

static const struct of_device_id es9018k2m_of_match[] = {
	{ .compatible = "ess,es9018k2m" },
	{ }
};
MODULE_DEVICE_TABLE(of, es9018k2m_of_match);

static const struct i2c_device_id es9018k2m_i2c_id[] = {
	{ "es9018k2m" },
	{ }
};
MODULE_DEVICE_TABLE(i2c, es9018k2m_i2c_id);

static struct i2c_driver es9018k2m_i2c_driver = {
	.driver = {
		.name = "es9018k2m",
		.of_match_table = es9018k2m_of_match,
	},
	.probe = es9018k2m_i2c_probe,
	.id_table = es9018k2m_i2c_id,
};
module_i2c_driver(es9018k2m_i2c_driver);

MODULE_DESCRIPTION("ESS ES9018K2M DAC codec driver");
MODULE_AUTHOR("Iscle <albertiscle9@gmail.com>");
MODULE_LICENSE("GPL");
