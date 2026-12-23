// SPDX-License-Identifier: GPL-2.0
/*
 * Mediatek "glue layer"
 *
 * Copyright (C) 2019-2021 by Mediatek
 * Based on the AllWinner SUNXI "glue layer" code.
 * Copyright (C) 2015 Hans de Goede <hdegoede@redhat.com>
 * Copyright (C) 2013 Jussi Kivilinna <jussi.kivilinna@iki.fi>
 *
 * This file is part of the Inventra Controller Driver for Linux.
 */
#include <clk.h>
#include <dm.h>
#include <dm/device_compat.h>
#include <dm/lists.h>
#include <dm/root.h>
#include <generic-phy.h>
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/err.h>
#include <linux/printk.h>
#include <linux/usb/gadget.h>
#include <linux/usb/musb.h>
#include <power/regulator.h>
#include <usb.h>
#include "linux-compat.h"
#include "musb_core.h"
#include "musb_uboot.h"

/* the DMA interrupt status bits, and their write-one-to-set unmask bits */
#define MTK_DMA_INTR_STATUS_MSK		GENMASK(7, 0)
#define MTK_DMA_INTR_UNMASK_SET_MSK	GENMASK(31, 24)

/* MediaTek software reset register */
#define MTK_MUSB_SWRST			0x74
#define MTK_MUSB_SWRST_DISUSBRESET	BIT(0)

#define DBG_I(fmt, ...) \
	pr_info(fmt, ##__VA_ARGS__)

struct mtk_musb_config {
	struct musb_hdrc_config *config;
	/* the PHY fallback below only knows the MT8518 register layout */
	bool needs_phy;
};

struct mtk_musb_glue {
	struct musb_host_data mdata;
	struct clk_bulk clks;
	struct phy phy;
	struct udevice *vusb33;
	struct mtk_musb_config *cfg;
	struct device dev;
	bool powered;
};

#define to_mtk_musb_glue(d)	container_of(d, struct mtk_musb_glue, dev)

/******************************************************************************
 * phy settings
 ******************************************************************************/
#define USB20_PHY_BASE			0x11110800
#define USBPHY_READ8(offset)	 \
	readb((void *)(USB20_PHY_BASE + (offset)))
#define USBPHY_WRITE8(offset, value)	\
	writeb(value, (void *)(USB20_PHY_BASE + (offset)))
#define USBPHY_SET8(offset, mask)	\
	USBPHY_WRITE8(offset, (USBPHY_READ8(offset)) | (mask))
#define USBPHY_CLR8(offset, mask)	\
	USBPHY_WRITE8(offset, (USBPHY_READ8(offset)) & (~(mask)))

static void mt_usb_phy_poweron(void)
{
	/*
	 * switch to USB function.
	 * (system register, force ip into usb mode).
	 */
	USBPHY_CLR8(0x6b, 0x04);
	USBPHY_CLR8(0x6e, 0x01);
	USBPHY_CLR8(0x21, 0x03);

	/* RG_USB20_BC11_SW_EN = 1'b0 */
	USBPHY_SET8(0x22, 0x04);
	USBPHY_CLR8(0x1a, 0x80);

	/* RG_USB20_DP_100K_EN = 1'b0 */
	/* RG_USB20_DP_100K_EN = 1'b0 */
	USBPHY_CLR8(0x22, 0x03);

	/*OTG enable*/
	USBPHY_SET8(0x20, 0x10);
	/* release force suspendm */
	USBPHY_CLR8(0x6a, 0x04);

	mdelay(800);

	/* force enter device mode */
	USBPHY_CLR8(0x6c, 0x10);
	USBPHY_SET8(0x6c, 0x2E);
	USBPHY_SET8(0x6d, 0x3E);
}

static void mt_usb_phy_savecurrent(void)
{
	/*
	 * switch to USB function.
	 * (system register, force ip into usb mode).
	 */
	USBPHY_CLR8(0x6b, 0x04);
	USBPHY_CLR8(0x6e, 0x01);
	USBPHY_CLR8(0x21, 0x03);

	/* release force suspendm */
	USBPHY_CLR8(0x6a, 0x04);
	USBPHY_SET8(0x68, 0x04);
	/* RG_DPPULLDOWN./RG_DMPULLDOWN. */
	USBPHY_SET8(0x68, 0xc0);
	/* RG_XCVRSEL[1:0] = 2'b01 */
	USBPHY_CLR8(0x68, 0x30);
	USBPHY_SET8(0x68, 0x10);
	/* RG_TERMSEL = 1'b1 */
	USBPHY_SET8(0x68, 0x04);
	/* RG_DATAIN[3:0] = 4'b0000 */
	USBPHY_CLR8(0x69, 0x3c);

	/*
	 * force_dp_pulldown, force_dm_pulldown,
	 * force_xcversel, force_termsel.
	 */
	USBPHY_SET8(0x6a, 0xba);

	/* RG_USB20_BC11_SW_EN = 1'b0 */
	USBPHY_CLR8(0x1a, 0x80);
	/* RG_USB20_OTG_VBUSSCMP_EN = 1'b0 */
	USBPHY_CLR8(0x1a, 0x10);

	mdelay(800);

	USBPHY_CLR8(0x6a, 0x04);
	/* rg_usb20_pll_stable = 1 */
	//USBPHY_SET8(0x63, 0x02);

	mdelay(1);

	/* force suspendm = 1 */
	//USBPHY_SET8(0x6a, 0x04);
}

static void mt_usb_phy_recover(void)
{
	/* clean PUPD_BIST_EN */
	/* PUPD_BIST_EN = 1'b0 */
	/* PMIC will use it to detect charger type */
	USBPHY_CLR8(0x1d, 0x10);

	/* force_uart_en = 1'b0 */
	USBPHY_CLR8(0x6b, 0x04);
	/* RG_UART_EN = 1'b0 */
	USBPHY_CLR8(0x6e, 0x01);
	/* force_uart_en = 1'b0 */
	USBPHY_CLR8(0x6a, 0x04);

	USBPHY_CLR8(0x21, 0x03);
	USBPHY_CLR8(0x68, 0xf4);

	/* RG_DATAIN[3:0] = 4'b0000 */
	USBPHY_CLR8(0x69, 0x3c);

	USBPHY_CLR8(0x6a, 0xba);

	/* RG_USB20_BC11_SW_EN = 1'b0 */
	USBPHY_CLR8(0x1a, 0x80);
	/* RG_USB20_OTG_VBUSSCMP_EN = 1'b1 */
	USBPHY_SET8(0x1a, 0x10);

	//HQA adjustment
	USBPHY_CLR8(0x18, 0x08);
	USBPHY_SET8(0x18, 0x06);
	mdelay(800);

	/* force enter device mode */
	//USBPHY_CLR8(0x6c, 0x10);
	//USBPHY_SET8(0x6c, 0x2E);
	//USBPHY_SET8(0x6d, 0x3E);

	/* enable VRT internal R architecture */
	/* RG_USB20_INTR_EN = 1'b1 */
	USBPHY_SET8(0x00, 0x20);
}

/******************************************************************************
 * MUSB Glue code
 ******************************************************************************/

static irqreturn_t mtk_musb_interrupt(int irq, void *__hci)
{
	struct musb		*musb = __hci;
	irqreturn_t		retval = IRQ_NONE;

	/*
	 * Nothing interrupts U-Boot: poll the DMA controller first, so that
	 * the endpoint interrupts see the transfers it completed.
	 */
#ifdef CONFIG_USB_INVENTRA_DMA
	if (musb->dma_controller)
		retval |= musbhs_dma_controller_irq(musb->dma_controller);
#endif

	/* read and flush interrupts */
	musb->int_usb = musb_readb(musb->mregs, MUSB_INTRUSB);
//	last_int_usb = musb->int_usb;
	if (musb->int_usb)
		musb_writeb(musb->mregs, MUSB_INTRUSB, musb->int_usb);
	musb->int_tx = musb_readw(musb->mregs, MUSB_INTRTX);
	if (musb->int_tx)
		musb_writew(musb->mregs, MUSB_INTRTX, musb->int_tx);
	musb->int_rx = musb_readw(musb->mregs, MUSB_INTRRX);
	if (musb->int_rx)
		musb_writew(musb->mregs, MUSB_INTRRX, musb->int_rx);

	if (musb->int_usb || musb->int_tx || musb->int_rx)
		retval |= musb_interrupt(musb);

	return retval;
}

/* musb_core does not call enable / disable in a balanced manner <sigh> */
static bool enabled;

static int mtk_musb_enable(struct musb *musb)
{
	struct mtk_musb_glue *glue = to_mtk_musb_glue(musb->controller);

	DBG_I("%s():\n", __func__);

	musb_ep_select(musb->mregs, 0);
	musb_writeb(musb->mregs, MUSB_FADDR, 0);

	if (enabled)
		return 0;

	if (generic_phy_valid(&glue->phy)) {
		int ret = generic_phy_power_on(&glue->phy);

		if (ret)
			return ret;
	} else {
		mt_usb_phy_recover();
	}

	enabled = true;

	return 0;
}

static void mtk_musb_disable(struct musb *musb)
{
	struct mtk_musb_glue *glue = to_mtk_musb_glue(musb->controller);

	DBG_I("%s():\n", __func__);

	if (!enabled)
		return;

	if (generic_phy_valid(&glue->phy))
		generic_phy_power_off(&glue->phy);
	else
		mt_usb_phy_savecurrent();

	enabled = false;
}

static int mtk_musb_init(struct musb *musb)
{
	struct mtk_musb_glue *glue = to_mtk_musb_glue(musb->controller);
	int ret;

	DBG_I("%s():\n", __func__);

	if (glue->vusb33) {
		ret = regulator_set_enable_if_allowed(glue->vusb33, true);
		if (ret) {
			dev_err(musb->controller, "failed to enable vusb33\n");
			return ret;
		}
	}

	ret = clk_enable_bulk(&glue->clks);
	if (ret) {
		dev_err(musb->controller, "failed to enable clocks\n");
		if (glue->vusb33)
			regulator_set_enable_if_allowed(glue->vusb33, false);
		return ret;
	}

	glue->powered = true;
	musb->isr = mtk_musb_interrupt;

	/*
	 * MediaTek's preloader and LK set DISUSBRESET and reset the controller
	 * by software on each USB bus reset. Clear it so that the controller
	 * resets its address, index, FIFOs and endpoint registers itself on a
	 * bus reset, as the MUSB core code expects.
	 */
	musb_writew(musb->mregs, MTK_MUSB_SWRST,
		    musb_readw(musb->mregs, MTK_MUSB_SWRST) &
		    ~MTK_MUSB_SWRST_DISUSBRESET);

	/* the DMA controller only reports completions it may interrupt for */
	if (IS_ENABLED(CONFIG_USB_INVENTRA_DMA))
		musb_writel(musb->mregs, MUSB_HSDMA_INTR,
			    MTK_DMA_INTR_STATUS_MSK |
			    MTK_DMA_INTR_UNMASK_SET_MSK);

	return 0;
}

static int mtk_musb_exit(struct musb *musb)
{
	struct mtk_musb_glue *glue = to_mtk_musb_glue(musb->controller);

	clk_disable_bulk(&glue->clks);
	if (glue->vusb33)
		regulator_set_enable_if_allowed(glue->vusb33, false);
	glue->powered = false;

	return 0;
}

static const struct musb_platform_ops mtk_musb_ops = {
	.init		= mtk_musb_init,
	.exit		= mtk_musb_exit,
	.enable		= mtk_musb_enable,
	.disable	= mtk_musb_disable,
};

/* MTK OTG supports up to 7 endpoints */
#define MTK_MUSB_MAX_EP_NUM		8
#define MTK_MUSB_RAM_BITS		16

static struct musb_fifo_cfg mtk_musb_mode_cfg[] = {
	MUSB_EP_FIFO_SINGLE(1, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(1, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(2, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(2, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(3, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(3, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(4, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(4, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(5, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(5, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(6, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(6, FIFO_RX, 512),
	MUSB_EP_FIFO_SINGLE(7, FIFO_TX, 512),
	MUSB_EP_FIFO_SINGLE(7, FIFO_RX, 512),
};

static struct musb_hdrc_config musb_config = {
	.fifo_cfg       = mtk_musb_mode_cfg,
	.fifo_cfg_size  = ARRAY_SIZE(mtk_musb_mode_cfg),
	.multipoint	= true,
	.dyn_fifo	= true,
	.num_eps	= MTK_MUSB_MAX_EP_NUM,
	.ram_bits	= MTK_MUSB_RAM_BITS,
};

static int musb_usb_probe(struct udevice *dev)
{
	struct mtk_musb_glue *glue = dev_get_priv(dev);
	struct musb_host_data *host = &glue->mdata;
	struct musb_hdrc_platform_data pdata;
	void *base = dev_read_addr_ptr(dev);
	int ret;

	DBG_I("%s():\n", __func__);

#ifdef CONFIG_USB_MUSB_HOST
	struct usb_bus_priv *priv = dev_get_uclass_priv(dev);
#endif

	if (!base)
		return -EINVAL;

	glue->cfg = (struct mtk_musb_config *)dev_get_driver_data(dev);
	if (!glue->cfg)
		return -EINVAL;

	ret = clk_get_bulk(dev, &glue->clks);
	if (ret) {
		dev_err(dev, "failed to get clocks\n");
		return ret;
	}

	/* Older devicetrees lack the PHY, which is then programmed here */
	ret = generic_phy_get_by_index(dev, 0, &glue->phy);
	if (ret && ret != -ENOENT) {
		dev_err(dev, "failed to get PHY\n");
		return ret;
	}

	if (!generic_phy_valid(&glue->phy) && glue->cfg->needs_phy) {
		dev_err(dev, "no PHY described\n");
		return -EINVAL;
	}

	/* The PHY and the DP pull-up run from VUSB33 */
	ret = device_get_supply_regulator(dev, "vusb33-supply", &glue->vusb33);
	if (ret == -ENOENT) {
		glue->vusb33 = NULL;
	} else if (ret) {
		dev_err(dev, "failed to get vusb33: %d\n", ret);
		return ret;
	}

	if (generic_phy_valid(&glue->phy)) {
		ret = generic_phy_init(&glue->phy);
		if (ret)
			return ret;

		ret = generic_phy_set_mode(&glue->phy,
					   IS_ENABLED(CONFIG_USB_MUSB_HOST) ?
					   PHY_MODE_USB_HOST :
					   PHY_MODE_USB_DEVICE, 0);
		if (ret)
			return ret;
	}

	memset(&pdata, 0, sizeof(pdata));
	pdata.power = (u8)400;
	pdata.platform_ops = &mtk_musb_ops;
	pdata.config = glue->cfg->config;

#ifdef CONFIG_USB_MUSB_HOST
	priv->desc_before_addr = true;

	pdata.mode = MUSB_HOST;
	host->host = musb_init_controller(&pdata, &glue->dev, base);
	if (!host->host)
		return -EIO;

	ret = musb_lowlevel_init(host);
	if (!ret)
		printf("MTK MUSB OTG (Host)\n");
#elif CONFIG_IS_ENABLED(DM_USB_GADGET)
	pdata.mode = MUSB_PERIPHERAL;
	host->host = musb_init_controller(&pdata, &glue->dev, base);
	if (IS_ERR_OR_NULL(host->host)) {
		host->host = NULL;
		return -EIO;
	}

	ret = usb_add_gadget_udc(&glue->dev, &host->host->g);
	if (ret)
		return ret;
#else
	pdata.mode = MUSB_PERIPHERAL;
	host->host = musb_register(&pdata, &glue->dev, base);
	if (IS_ERR_OR_NULL(host->host)) {
		host->host = NULL;
		return -EIO;
	}

	printf("MTK MUSB OTG (Peripheral)\n");
#endif

	if (!generic_phy_valid(&glue->phy))
		mt_usb_phy_poweron();

	return ret;
}

static int musb_usb_remove(struct udevice *dev)
{
	struct mtk_musb_glue *glue = dev_get_priv(dev);
	struct musb_host_data *host = &glue->mdata;

#if !defined(CONFIG_USB_MUSB_HOST) && CONFIG_IS_ENABLED(DM_USB_GADGET)
	usb_del_gadget_udc(&host->host->g);
#endif
	/* removing the gadget driver has stopped the controller already */
	if (glue->powered)
		musb_stop(host->host);
	free(host->host);
	host->host = NULL;

	if (generic_phy_valid(&glue->phy))
		generic_phy_exit(&glue->phy);

	return 0;
}

#if !defined(CONFIG_USB_MUSB_HOST) && CONFIG_IS_ENABLED(DM_USB_GADGET)
static int mtk_musb_gadget_handle_interrupts(struct udevice *dev)
{
	struct mtk_musb_glue *glue = dev_get_priv(dev);
	struct musb *musb = glue->mdata.host;

	if (!musb || !musb->isr)
		return -EINVAL;

	musb->isr(0, musb);

	return 0;
}

static const struct usb_gadget_generic_ops mtk_musb_gadget_ops = {
	.handle_interrupts	= mtk_musb_gadget_handle_interrupts,
};
#endif

static const struct mtk_musb_config mt6765_cfg = {
	.config = &musb_config,
	.needs_phy = true,
};

static const struct mtk_musb_config mt8518_cfg = {
	.config = &musb_config,
};

static const struct udevice_id mtk_musb_ids[] = {
	{ .compatible = "mediatek,mt6765-musb",
	  .data = (ulong)&mt6765_cfg },
	{ .compatible = "mediatek,mt8518-musb",
	  .data = (ulong)&mt8518_cfg },
	{ }
};

U_BOOT_DRIVER(mtk_musb) = {
	.name		= "mtk_musb",
#ifdef CONFIG_USB_MUSB_HOST
	.id		= UCLASS_USB,
#else
	.id		= UCLASS_USB_GADGET_GENERIC,
#endif
	.of_match	= mtk_musb_ids,
	.probe		= musb_usb_probe,
	.remove		= musb_usb_remove,
#ifdef CONFIG_USB_MUSB_HOST
	.ops		= &musb_usb_ops,
#elif CONFIG_IS_ENABLED(DM_USB_GADGET)
	.ops		= &mtk_musb_gadget_ops,
#endif
	.plat_auto	= sizeof(struct usb_plat),
	.priv_auto	= sizeof(struct mtk_musb_glue),
	.flags		= DM_FLAG_OS_PREPARE,
};
