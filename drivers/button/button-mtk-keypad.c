// SPDX-License-Identifier: GPL-2.0
/*
 * MediaTek keypad matrix, as buttons
 *
 * The keypad controller scans the matrix by itself and keeps the state of
 * every key in its KP_MEM registers (a clear bit means pressed), so each key
 * of the linux,keymap property is bound as a button reading its bit.
 *
 * Based on the Linux mt6779-keypad driver.
 */

#include <button.h>
#include <clk.h>
#include <dm.h>
#include <log.h>
#include <asm/io.h>
#include <linux/delay.h>
#include <dm/device-internal.h>
#include <dm/lists.h>
#include <dt-bindings/input/linux-event-codes.h>
#include <linux/bitfield.h>
#include <linux/bitops.h>

#define MTK_KPD_MEM		0x0004
#define MTK_KPD_DEBOUNCE	0x0018
#define  MTK_KPD_DEBOUNCE_MASK	GENMASK(13, 0)
#define  MTK_KPD_DEBOUNCE_MAX_MS	256
#define MTK_KPD_SEL		0x0020
#define  MTK_KPD_SEL_DOUBLE_KP_MODE	BIT(0)
#define  MTK_KPD_SEL_COL	GENMASK(15, 10)
#define  MTK_KPD_SEL_ROW	GENMASK(9, 4)
#define  MTK_KPD_SEL_COLMASK(c)	GENMASK((c) + 9, 10)
#define  MTK_KPD_SEL_ROWMASK(r)	GENMASK((r) + 3, 4)
/*
 * KP_MEM1..KP_MEM4 hold 16 key bits each and KP_MEM5 the last 8: 72 keys,
 * 8 rows of 9 columns, at 32-bit register offsets
 */
#define MTK_KPD_MEM_BITS	16
#define MTK_KPD_NUM_BITS	72

/* In single keypad mode, the state of key (row, col) is bit row * 9 + col */
#define MTK_KPD_KEY_BIT(row, col)	((row) * 9 + (col))

/* Labels for the keys that buttons are usually looked up by */
static const struct {
	u32 code;
	const char *label;
} mtk_keypad_labels[] = {
	{ KEY_PREVIOUSSONG, "Previous" },
	{ KEY_NEXTSONG, "Next" },
	{ KEY_PLAYPAUSE, "Play/Pause" },
	{ KEY_UP, "Up" },
	{ KEY_DOWN, "Down" },
	{ KEY_ENTER, "Enter" },
	{ KEY_VOLUMEUP, "Volume Up" },
	{ KEY_VOLUMEDOWN, "Volume Down" },
	{ KEY_HOMEPAGE, "Home" },
	{ KEY_BACK, "Back" },
	{ KEY_MENU, "Menu" },
};

struct mtk_keypad_key_plat {
	u32 bit;
	u32 code;
};

static void __iomem *mtk_keypad_base(struct udevice *dev)
{
	return dev_read_addr_ptr(dev_get_parent(dev));
}

static enum button_state_t mtk_keypad_key_get_state(struct udevice *dev)
{
	struct mtk_keypad_key_plat *plat = dev_get_plat(dev);
	u32 val;

	val = readl(mtk_keypad_base(dev) + MTK_KPD_MEM +
		    plat->bit / MTK_KPD_MEM_BITS * 4);

	return val & BIT(plat->bit % MTK_KPD_MEM_BITS) ? BUTTON_OFF : BUTTON_ON;
}

static int mtk_keypad_key_get_code(struct udevice *dev)
{
	struct mtk_keypad_key_plat *plat = dev_get_plat(dev);

	return plat->code;
}

static const struct button_ops mtk_keypad_key_ops = {
	.get_state	= mtk_keypad_key_get_state,
	.get_code	= mtk_keypad_key_get_code,
};

U_BOOT_DRIVER(mtk_keypad_key) = {
	.name		= "mtk_keypad_key",
	.id		= UCLASS_BUTTON,
	.ops		= &mtk_keypad_key_ops,
	.plat_auto	= sizeof(struct mtk_keypad_key_plat),
};

static const char *mtk_keypad_label(u32 code)
{
	char name[16];
	int i;

	for (i = 0; i < ARRAY_SIZE(mtk_keypad_labels); i++) {
		if (mtk_keypad_labels[i].code == code)
			return mtk_keypad_labels[i].label;
	}

	snprintf(name, sizeof(name), "key-%u", code);

	return strdup(name);
}

static int mtk_keypad_bind(struct udevice *parent)
{
	u32 rows, cols, keymap[MTK_KPD_NUM_BITS];
	int i, len, ret;

	if (dev_read_u32(parent, "keypad,num-rows", &rows) ||
	    dev_read_u32(parent, "keypad,num-columns", &cols) ||
	    !rows || rows > 8 || !cols || cols > 8)
		return -EINVAL;

	len = dev_read_size(parent, "linux,keymap");
	if (len < 0 || len % sizeof(u32) || len > sizeof(keymap))
		return -EINVAL;
	len /= sizeof(u32);
	ret = dev_read_u32_array(parent, "linux,keymap", keymap, len);
	if (ret)
		return ret;

	for (i = 0; i < len; i++) {
		struct mtk_keypad_key_plat *plat;
		struct button_uc_plat *uc_plat;
		u32 row = keymap[i] >> 24;
		u32 col = (keymap[i] >> 16) & 0xff;
		u32 code = keymap[i] & 0xffff;
		struct udevice *dev;
		char name[20];
		char *str;

		if (row >= rows || col >= cols) {
			log_warning("%s: key %u at (%u, %u) is outside the matrix\n",
				    parent->name, code, row, col);
			continue;
		}

		snprintf(name, sizeof(name), "key@%u,%u", row, col);
		str = strdup(name);
		if (!str)
			return -ENOMEM;
		ret = device_bind_driver_to_node(parent, "mtk_keypad_key", str,
						 ofnode_null(), &dev);
		if (ret)
			return ret;
		device_set_name_alloced(dev);

		plat = dev_get_plat(dev);
		plat->bit = MTK_KPD_KEY_BIT(row, col);
		plat->code = code;
		uc_plat = dev_get_uclass_plat(dev);
		uc_plat->label = mtk_keypad_label(code);
		if (!uc_plat->label)
			return -ENOMEM;
	}

	return 0;
}

static int mtk_keypad_probe(struct udevice *dev)
{
	void __iomem *base = dev_read_addr_ptr(dev);
	u32 rows, cols, debounce;
	struct clk_bulk clks;
	int ret;

	if (!base)
		return -EINVAL;

	ret = clk_get_bulk(dev, &clks);
	if (!ret)
		ret = clk_enable_bulk(&clks);
	if (ret && ret != -ENOENT)
		return ret;

	rows = dev_read_u32_default(dev, "keypad,num-rows", 1);
	cols = dev_read_u32_default(dev, "keypad,num-columns", 1);
	debounce = dev_read_u32_default(dev, "debounce-delay-ms", 16);
	debounce = min_t(u32, debounce, MTK_KPD_DEBOUNCE_MAX_MS);

	/* The debounce time is counted in 32 kHz clock cycles */
	writel(FIELD_PREP(MTK_KPD_DEBOUNCE_MASK, debounce * 32),
	       base + MTK_KPD_DEBOUNCE);
	clrsetbits_le32(base + MTK_KPD_SEL,
			MTK_KPD_SEL_ROW | MTK_KPD_SEL_COL |
			MTK_KPD_SEL_DOUBLE_KP_MODE,
			MTK_KPD_SEL_ROWMASK(rows) | MTK_KPD_SEL_COLMASK(cols));

	/*
	 * KP_MEM is only valid once the controller has scanned the new
	 * configuration (and the pins have settled to their new pulls) for a
	 * debounce period. Keys are read right after probe, e.g. by the
	 * button_cmd boot-time check, so wait for that here, as the MediaTek
	 * preloader does (33 ms with the 32 ms default debounce).
	 */
	mdelay(debounce + 1);

	return 0;
}

static const struct udevice_id mtk_keypad_ids[] = {
	{ .compatible = "mediatek,mt6779-keypad" },
	{ }
};

/* The keypad itself is a button without a label, like gpio-keys */
U_BOOT_DRIVER(mtk_keypad) = {
	.name		= "mtk_keypad",
	.id		= UCLASS_BUTTON,
	.of_match	= mtk_keypad_ids,
	.bind		= mtk_keypad_bind,
	.probe		= mtk_keypad_probe,
};
