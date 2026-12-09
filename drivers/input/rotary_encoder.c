// SPDX-License-Identifier: GPL-2.0+
/*
 * Rotary encoder connected to GPIOs, as a keyboard
 *
 * Turning the encoder clockwise by one step sends the Down arrow key and
 * turning it counter-clockwise sends Up, so that a menu can be driven with
 * the encoder. The GPIOs are polled whenever the console looks for input;
 * steps taken while nobody reads the console are lost.
 *
 * Uses the binding and the state machines of the Linux rotary-encoder driver.
 */

#include <dm.h>
#include <input.h>
#include <keyboard.h>
#include <log.h>
#include <stdio_dev.h>
#include <asm/gpio.h>
#include <linux/input.h>

#define ROTENC_MAX_GPIOS	2

struct rotary_encoder_priv {
	struct gpio_desc gpios[ROTENC_MAX_GPIOS];
	unsigned int steps_per_period;
	bool gray;
	bool armed;
	int dir;
	unsigned int last_stable;
};

static int rotary_encoder_get_state(struct rotary_encoder_priv *priv)
{
	unsigned int ret = 0;
	int i, val;

	for (i = 0; i < ROTENC_MAX_GPIOS; i++) {
		val = dm_gpio_get_value(&priv->gpios[i]);
		if (val < 0)
			return val;
		/* Convert from gray encoding to binary */
		if (priv->gray && ret & 1)
			val = !val;
		ret = ret << 1 | val;
	}

	return ret & 3;
}

static void rotary_encoder_report(struct input_config *input,
				  struct rotary_encoder_priv *priv)
{
	int code = priv->dir > 0 ? KEY_DOWN : KEY_UP;

	input_add_keycode(input, code, true);
	input_add_keycode(input, code, false);
}

static int rotary_encoder_read_keys(struct input_config *input)
{
	struct rotary_encoder_priv *priv = dev_get_priv(input->dev);
	int state;

	state = rotary_encoder_get_state(priv);
	if (state < 0)
		return 0;

	switch (priv->steps_per_period) {
	case 4:
		if ((priv->last_stable + 1) % 4 == state)
			priv->dir = 1;
		else if (priv->last_stable == (state + 1) % 4)
			priv->dir = -1;
		else
			break;
		rotary_encoder_report(input, priv);
		break;
	case 2:
		if (state & 1) {
			priv->dir = ((priv->last_stable - state + 1) % 4) - 1;
		} else if (state != priv->last_stable) {
			rotary_encoder_report(input, priv);
			priv->last_stable = state;
		}
		return 0;
	default:
		switch (state) {
		case 0x0:
			if (priv->armed) {
				rotary_encoder_report(input, priv);
				priv->armed = false;
			}
			break;
		case 0x1:
		case 0x3:
			if (priv->armed)
				priv->dir = 2 - state;
			break;
		case 0x2:
			priv->armed = true;
			break;
		}
		return 0;
	}
	priv->last_stable = state;

	return 0;
}

static int rotary_encoder_probe(struct udevice *dev)
{
	struct rotary_encoder_priv *priv = dev_get_priv(dev);
	struct keyboard_priv *uc_priv = dev_get_uclass_priv(dev);
	struct stdio_dev *sdev = &uc_priv->sdev;
	struct input_config *input = &uc_priv->input;
	const char *encoding;
	int ret, state;

	ret = gpio_request_list_by_name(dev, "gpios", priv->gpios,
					ROTENC_MAX_GPIOS, GPIOD_IS_IN);
	if (ret < 0)
		return ret;
	if (ret != ROTENC_MAX_GPIOS) {
		log_err("%s: %d GPIOs are not supported\n", dev->name, ret);
		gpio_free_list(dev, priv->gpios, ret);
		return -EINVAL;
	}

	encoding = dev_read_string(dev, "rotary-encoder,encoding");
	priv->gray = encoding && !strcmp(encoding, "gray");
	priv->steps_per_period =
		dev_read_u32_default(dev, "rotary-encoder,steps-per-period",
				     dev_read_bool(dev,
						   "rotary-encoder,half-period") ?
				     2 : 1);

	state = rotary_encoder_get_state(priv);
	priv->last_stable = state < 0 ? 0 : state;

	input_init(input, false);
	input_add_tables(input, false);
	input->dev = dev;
	input->read_keys = rotary_encoder_read_keys;
	snprintf(sdev->name, sizeof(sdev->name), "%s", dev->name);

	return input_stdio_register(sdev);
}

static int rotary_encoder_remove(struct udevice *dev)
{
	struct rotary_encoder_priv *priv = dev_get_priv(dev);

	return gpio_free_list(dev, priv->gpios, ROTENC_MAX_GPIOS);
}

static const struct udevice_id rotary_encoder_ids[] = {
	{ .compatible = "rotary-encoder" },
	{ }
};

U_BOOT_DRIVER(rotary_encoder) = {
	.name		= "rotary_encoder",
	.id		= UCLASS_KEYBOARD,
	.of_match	= rotary_encoder_ids,
	.probe		= rotary_encoder_probe,
	.remove		= rotary_encoder_remove,
	.priv_auto	= sizeof(struct rotary_encoder_priv),
};
