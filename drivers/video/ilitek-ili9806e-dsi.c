// SPDX-License-Identifier: GPL-2.0+
/*
 * Ilitek ILI9806E based MIPI-DSI panels
 *
 * The panels are set up with a table of commands, each sent as a DCS write
 * if its first byte is below 0xb0 and as a generic write otherwise, as the
 * vendor code does: the 0xff command, which selects the register page of the
 * controller, is not a DCS command.
 */

#include <backlight.h>
#include <dm.h>
#include <mipi_dsi.h>
#include <panel.h>
#include <asm/gpio.h>
#include <dm/device_compat.h>
#include <linux/delay.h>
#include <power/regulator.h>

#define ILI9806E_CMD_MAX_LEN	6

struct ili9806e_cmd {
	u8 len;
	u8 data[ILI9806E_CMD_MAX_LEN];
};

struct ili9806e_dsi_desc {
	struct display_timing timing;
	unsigned int lanes;
	const struct ili9806e_cmd *init;
	unsigned int init_len;
};

struct ili9806e_dsi_priv {
	struct udevice *vdd;
	struct udevice *backlight;
	struct gpio_desc reset_gpio;
	const struct ili9806e_dsi_desc *desc;
};

#define CMD(...)	{						\
	.len = sizeof((u8[]){ __VA_ARGS__ }),				\
	.data = { __VA_ARGS__ },					\
}

#define PAGE(n)		CMD(0xff, 0xff, 0x98, 0x06, 0x04, (n))

/* panel of the ZAQE P30, from the vendor's boot loader */
static const struct ili9806e_cmd zaqe_p30_init[] = {
	PAGE(1),
	CMD(0x08, 0x10), CMD(0x21, 0x01), CMD(0x30, 0x01), CMD(0x31, 0x00),
	CMD(0x40, 0x14), CMD(0x41, 0x55), CMD(0x42, 0x02), CMD(0x43, 0x83),
	CMD(0x44, 0x89), CMD(0x45, 0xd8), CMD(0x50, 0x78), CMD(0x51, 0x78),
	CMD(0x52, 0x00), CMD(0x53, 0x63), CMD(0x57, 0x50), CMD(0x60, 0x00),
	CMD(0x61, 0x00), CMD(0x62, 0x08), CMD(0x63, 0x00),
	/* positive gamma */
	CMD(0xa0, 0x00), CMD(0xa1, 0x07), CMD(0xa2, 0x0c), CMD(0xa3, 0x0b),
	CMD(0xa4, 0x04), CMD(0xa5, 0x08), CMD(0xa6, 0x06), CMD(0xa7, 0x05),
	CMD(0xa8, 0x08), CMD(0xa9, 0x0c), CMD(0xaa, 0x12), CMD(0xab, 0x08),
	CMD(0xac, 0x0e), CMD(0xad, 0x17), CMD(0xae, 0x0d), CMD(0xaf, 0x00),
	/* negative gamma */
	CMD(0xc0, 0x00), CMD(0xc1, 0x06), CMD(0xc2, 0x0c), CMD(0xc3, 0x0a),
	CMD(0xc4, 0x04), CMD(0xc5, 0x08), CMD(0xc6, 0x07), CMD(0xc7, 0x04),
	CMD(0xc8, 0x08), CMD(0xc9, 0x0c), CMD(0xca, 0x12), CMD(0xcb, 0x08),
	CMD(0xcc, 0x0e), CMD(0xcd, 0x17), CMD(0xce, 0x0e), CMD(0xcf, 0x00),

	/* GIP timing */
	PAGE(6),
	CMD(0x00, 0x21), CMD(0x01, 0x0b), CMD(0x02, 0x63), CMD(0x03, 0x11),
	CMD(0x04, 0x04), CMD(0x05, 0x11), CMD(0x06, 0x9b), CMD(0x07, 0x06),
	CMD(0x08, 0x03), CMD(0x09, 0x00), CMD(0x0a, 0x00), CMD(0x0b, 0x00),
	CMD(0x0c, 0x01), CMD(0x0d, 0x01), CMD(0x0e, 0x00), CMD(0x0f, 0x00),
	CMD(0x10, 0xf7), CMD(0x11, 0xf0), CMD(0x12, 0x00), CMD(0x13, 0x00),
	CMD(0x14, 0x00), CMD(0x15, 0xc0), CMD(0x16, 0x08), CMD(0x17, 0x1e),
	CMD(0x18, 0x00), CMD(0x19, 0x1e), CMD(0x1a, 0x00), CMD(0x1b, 0x00),
	CMD(0x1c, 0x00), CMD(0x1d, 0x00), CMD(0x20, 0x01), CMD(0x21, 0x23),
	CMD(0x22, 0x44), CMD(0x23, 0x67), CMD(0x24, 0x01), CMD(0x25, 0x23),
	CMD(0x26, 0x45), CMD(0x27, 0x67), CMD(0x30, 0x01), CMD(0x31, 0x22),
	CMD(0x32, 0x22), CMD(0x33, 0xbc), CMD(0x34, 0xad), CMD(0x35, 0xda),
	CMD(0x36, 0xcb), CMD(0x37, 0x22), CMD(0x38, 0x55), CMD(0x39, 0x76),
	CMD(0x3a, 0x67), CMD(0x3b, 0x88), CMD(0x3c, 0x22), CMD(0x3d, 0x11),
	CMD(0x3e, 0x00), CMD(0x3f, 0x22), CMD(0x40, 0x22), CMD(0x52, 0x10),
	CMD(0x53, 0x10),

	PAGE(7),
	CMD(0x17, 0x22), CMD(0x02, 0x77), CMD(0xe1, 0x79), CMD(0x26, 0xb2),

	PAGE(0),
	CMD(MIPI_DCS_SET_ADDRESS_MODE, 0x00),
	CMD(MIPI_DCS_SET_PIXEL_FORMAT, 0x70),
};

/* 60 Hz */
static const struct ili9806e_dsi_desc zaqe_p30_desc = {
	.timing = {
		.pixelclock.typ = 30252960,
		.hactive.typ = 480,
		.hfront_porch.typ = 40,
		.hsync_len.typ = 4,
		.hback_porch.typ = 40,
		.vactive.typ = 854,
		.vfront_porch.typ = 20,
		.vsync_len.typ = 4,
		.vback_porch.typ = 16,
	},
	.lanes = 2,
	.init = zaqe_p30_init,
	.init_len = ARRAY_SIZE(zaqe_p30_init),
};

static int ili9806e_dsi_send_init(struct udevice *dev)
{
	struct ili9806e_dsi_priv *priv = dev_get_priv(dev);
	struct mipi_dsi_panel_plat *plat = dev_get_plat(dev);
	struct mipi_dsi_device *dsi = plat->device;
	const struct ili9806e_cmd *cmd;
	unsigned int i;
	ssize_t ret;

	for (i = 0; i < priv->desc->init_len; i++) {
		cmd = &priv->desc->init[i];
		if (cmd->data[0] < 0xb0)
			ret = mipi_dsi_dcs_write_buffer(dsi, cmd->data, cmd->len);
		else
			ret = mipi_dsi_generic_write(dsi, cmd->data, cmd->len);
		if (ret < 0) {
			dev_err(dev, "failed to send command %02x: %zd\n",
				cmd->data[0], ret);
			return ret;
		}
	}

	ret = mipi_dsi_dcs_exit_sleep_mode(dsi);
	if (ret)
		return ret;
	mdelay(120);

	return mipi_dsi_dcs_set_display_on(dsi);
}

static int ili9806e_dsi_enable_backlight(struct udevice *dev)
{
	struct ili9806e_dsi_priv *priv = dev_get_priv(dev);
	struct mipi_dsi_panel_plat *plat = dev_get_plat(dev);
	int ret;

	ret = mipi_dsi_attach(plat->device);
	if (ret)
		return ret;

	/*
	 * The reset pulse takes 10 us. The controller then needs 5 ms, or
	 * 120 ms if it was running before a warm reset.
	 */
	dm_gpio_set_value(&priv->reset_gpio, 1);
	mdelay(1);
	dm_gpio_set_value(&priv->reset_gpio, 0);
	mdelay(120);

	ret = ili9806e_dsi_send_init(dev);
	if (ret) {
		dev_err(dev, "failed to initialize the panel: %d\n", ret);
		return ret;
	}

	if (!priv->backlight)
		return 0;

	ret = backlight_enable(priv->backlight);
	if (ret)
		dev_err(dev, "failed to enable the backlight: %d\n", ret);

	return ret;
}

static int ili9806e_dsi_set_backlight(struct udevice *dev, int percent)
{
	struct ili9806e_dsi_priv *priv = dev_get_priv(dev);

	if (!priv->backlight)
		return -ENOSYS;

	return backlight_set_brightness(priv->backlight, percent);
}

static int ili9806e_dsi_get_display_timing(struct udevice *dev,
					   struct display_timing *timing)
{
	struct ili9806e_dsi_priv *priv = dev_get_priv(dev);

	memcpy(timing, &priv->desc->timing, sizeof(*timing));

	return 0;
}

static int ili9806e_dsi_of_to_plat(struct udevice *dev)
{
	struct ili9806e_dsi_priv *priv = dev_get_priv(dev);
	int ret;

	if (CONFIG_IS_ENABLED(DM_REGULATOR)) {
		ret = device_get_supply_regulator(dev, "vdd-supply", &priv->vdd);
		if (ret && ret != -ENOENT) {
			dev_err(dev, "cannot get vdd supply: %d\n", ret);
			return ret;
		}
	}

	ret = uclass_get_device_by_phandle(UCLASS_PANEL_BACKLIGHT, dev,
					   "backlight", &priv->backlight);
	if (ret && ret != -ENOENT) {
		dev_err(dev, "cannot get backlight: %d\n", ret);
		return ret;
	}

	ret = gpio_request_by_name(dev, "reset-gpios", 0, &priv->reset_gpio,
				   GPIOD_IS_OUT);
	if (ret) {
		dev_err(dev, "cannot get reset GPIO: %d\n", ret);
		return ret;
	}

	return 0;
}

static int ili9806e_dsi_probe(struct udevice *dev)
{
	struct ili9806e_dsi_priv *priv = dev_get_priv(dev);
	struct mipi_dsi_panel_plat *plat = dev_get_plat(dev);
	int ret;

	priv->desc = (const struct ili9806e_dsi_desc *)dev_get_driver_data(dev);

	ret = regulator_set_enable_if_allowed(priv->vdd, true);
	if (ret) {
		dev_err(dev, "cannot enable vdd supply: %d\n", ret);
		return ret;
	}

	/* the commands are sent in low power mode, as the vendor code does */
	plat->lanes = priv->desc->lanes;
	plat->format = MIPI_DSI_FMT_RGB888;
	plat->mode_flags = MIPI_DSI_MODE_VIDEO | MIPI_DSI_MODE_VIDEO_SYNC_PULSE |
			   MIPI_DSI_MODE_LPM;

	return 0;
}

static const struct panel_ops ili9806e_dsi_ops = {
	.enable_backlight = ili9806e_dsi_enable_backlight,
	.set_backlight = ili9806e_dsi_set_backlight,
	.get_display_timing = ili9806e_dsi_get_display_timing,
};

static const struct udevice_id ili9806e_dsi_ids[] = {
	{ .compatible = "zaqe,p30-panel", .data = (ulong)&zaqe_p30_desc },
	{ }
};

U_BOOT_DRIVER(ili9806e_dsi) = {
	.name		= "ili9806e_dsi",
	.id		= UCLASS_PANEL,
	.of_match	= ili9806e_dsi_ids,
	.ops		= &ili9806e_dsi_ops,
	.of_to_plat	= ili9806e_dsi_of_to_plat,
	.probe		= ili9806e_dsi_probe,
	.priv_auto	= sizeof(struct ili9806e_dsi_priv),
	.plat_auto	= sizeof(struct mipi_dsi_panel_plat),
};
