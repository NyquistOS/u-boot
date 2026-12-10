// SPDX-License-Identifier: GPL-2.0
/*
 * MUSB OTG driver - support for Mentor's DMA controller
 *
 * Copyright 2005 Mentor Graphics Corporation
 * Copyright (C) 2005-2007 by Texas Instruments
 *
 * Ported from Linux. U-Boot runs without interrupts, so the platform glue
 * polls the controller with musbhs_dma_controller_irq() along with the
 * endpoint interrupts.
 */

#include <linux/bitops.h>
#include <linux/bug.h>
#include <linux/kernel.h>
#include <linux/printk.h>
#include <linux/usb/musb.h>
#include <asm/cache.h>
#include <asm/io.h>
#include "linux-compat.h"
#include "musb_core.h"

#define MUSB_HSDMA_CHANNEL_OFFSET(_bchannel, _offset)		\
		(MUSB_HSDMA_BASE + ((_bchannel) << 4) + (_offset))

#define musb_read_hsdma_addr(mbase, bchannel)	\
	musb_readl(mbase,	\
		   MUSB_HSDMA_CHANNEL_OFFSET(bchannel, MUSB_HSDMA_ADDRESS))

#define musb_write_hsdma_addr(mbase, bchannel, addr) \
	musb_writel(mbase, \
		    MUSB_HSDMA_CHANNEL_OFFSET(bchannel, MUSB_HSDMA_ADDRESS), \
		    addr)

#define musb_write_hsdma_count(mbase, bchannel, len) \
	musb_writel(mbase, \
		    MUSB_HSDMA_CHANNEL_OFFSET(bchannel, MUSB_HSDMA_COUNT), \
		    len)

/* control register (16-bit): */
#define MUSB_HSDMA_ENABLE_SHIFT		0
#define MUSB_HSDMA_TRANSMIT_SHIFT	1
#define MUSB_HSDMA_MODE1_SHIFT		2
#define MUSB_HSDMA_IRQENABLE_SHIFT	3
#define MUSB_HSDMA_ENDPOINT_SHIFT	4
#define MUSB_HSDMA_BUSERROR_SHIFT	8
#define MUSB_HSDMA_BURSTMODE_SHIFT	9
#define MUSB_HSDMA_BURSTMODE_INCR16	3

#define MUSB_HSDMA_CHANNELS		8

struct musb_dma_controller;

struct musb_dma_channel {
	struct dma_channel		channel;
	struct musb_dma_controller	*controller;
	u32				start_addr;
	u32				len;
	u16				max_packet_sz;
	u8				idx;
	u8				epnum;
	u8				transmit;
};

struct musb_dma_controller {
	struct dma_controller		controller;
	struct musb_dma_channel		channel[MUSB_HSDMA_CHANNELS];
	void				*private_data;
	void __iomem			*base;
	u8				used_channels;
};

static void dma_channel_release(struct dma_channel *channel);

static int dma_controller_start(struct dma_controller *c)
{
	/* nothing to do: the channels are set up when they are programmed */
	return 0;
}

static int dma_controller_stop(struct dma_controller *c)
{
	struct musb_dma_controller *controller = container_of(c,
			struct musb_dma_controller, controller);
	u8 bit;

	if (controller->used_channels != 0) {
		pr_err("Stopping DMA controller while channel active\n");

		for (bit = 0; bit < MUSB_HSDMA_CHANNELS; bit++) {
			if (controller->used_channels & BIT(bit))
				dma_channel_release(&controller->channel[bit].channel);
		}
	}

	return 0;
}

static struct dma_channel *dma_channel_allocate(struct dma_controller *c,
						struct musb_hw_ep *hw_ep,
						u8 transmit)
{
	struct musb_dma_controller *controller = container_of(c,
			struct musb_dma_controller, controller);
	struct musb_dma_channel *musb_channel;
	struct dma_channel *channel;
	u8 bit;

	for (bit = 0; bit < MUSB_HSDMA_CHANNELS; bit++) {
		if (controller->used_channels & BIT(bit))
			continue;

		controller->used_channels |= BIT(bit);
		musb_channel = &controller->channel[bit];
		musb_channel->controller = controller;
		musb_channel->idx = bit;
		musb_channel->epnum = hw_ep->epnum;
		musb_channel->transmit = transmit;
		channel = &musb_channel->channel;
		channel->private_data = musb_channel;
		channel->status = MUSB_DMA_STATUS_FREE;
		channel->max_len = 0x100000;
		/* Tx => mode 1; Rx => mode 0 */
		channel->desired_mode = transmit;
		channel->actual_len = 0;

		return channel;
	}

	return NULL;
}

static void dma_channel_release(struct dma_channel *channel)
{
	struct musb_dma_channel *musb_channel = channel->private_data;

	channel->actual_len = 0;
	musb_channel->start_addr = 0;
	musb_channel->len = 0;

	musb_channel->controller->used_channels &= ~BIT(musb_channel->idx);

	channel->status = MUSB_DMA_STATUS_UNKNOWN;
}

static void configure_channel(struct dma_channel *channel,
			      u16 packet_sz, u8 mode,
			      dma_addr_t dma_addr, u32 len)
{
	struct musb_dma_channel *musb_channel = channel->private_data;
	struct musb_dma_controller *controller = musb_channel->controller;
	void __iomem *mbase = controller->base;
	u8 bchannel = musb_channel->idx;
	u16 csr = 0;

	if (mode)
		csr |= 1 << MUSB_HSDMA_MODE1_SHIFT;
	csr |= MUSB_HSDMA_BURSTMODE_INCR16 << MUSB_HSDMA_BURSTMODE_SHIFT;

	csr |= (musb_channel->epnum << MUSB_HSDMA_ENDPOINT_SHIFT)
		| (1 << MUSB_HSDMA_ENABLE_SHIFT)
		| (1 << MUSB_HSDMA_IRQENABLE_SHIFT)
		| (musb_channel->transmit
				? (1 << MUSB_HSDMA_TRANSMIT_SHIFT)
				: 0);

	/* address/count */
	musb_write_hsdma_addr(mbase, bchannel, dma_addr);
	musb_write_hsdma_count(mbase, bchannel, len);

	/* control (this should start things) */
	musb_writew(mbase,
		    MUSB_HSDMA_CHANNEL_OFFSET(bchannel, MUSB_HSDMA_CONTROL),
		    csr);
}

static int dma_channel_program(struct dma_channel *channel,
			       u16 packet_sz, u8 mode,
			       dma_addr_t dma_addr, u32 len)
{
	struct musb_dma_channel *musb_channel = channel->private_data;
	struct musb_dma_controller *controller = musb_channel->controller;
	struct musb *musb = controller->private_data;

	pr_debug("ep%d-%s pkt_sz %d, dma_addr %llx length %d, mode %d\n",
		 musb_channel->epnum, musb_channel->transmit ? "Tx" : "Rx",
		 packet_sz, (unsigned long long)dma_addr, len, mode);

	if (channel->status == MUSB_DMA_STATUS_UNKNOWN ||
	    channel->status == MUSB_DMA_STATUS_BUSY)
		return false;

	/* mode 1 moves whole packets, at least one */
	if (mode && len < packet_sz)
		return false;

	/*
	 * The address register is 32 bits wide, and the DMA engine in RTL1.8
	 * and above masks the last two bits of the address. Fail such
	 * transfers, so that the backup PIO mode can carry them out.
	 */
	if (upper_32_bits(dma_addr) ||
	    (musb->hwvers >= MUSB_HWVERS_1800 && (dma_addr % 4)))
		return false;

	channel->actual_len = 0;
	musb_channel->start_addr = dma_addr;
	musb_channel->len = len;
	musb_channel->max_packet_sz = packet_sz;
	channel->status = MUSB_DMA_STATUS_BUSY;

	configure_channel(channel, packet_sz, mode, dma_addr, len);

	return true;
}

static int dma_channel_abort(struct dma_channel *channel)
{
	struct musb_dma_channel *musb_channel = channel->private_data;
	void __iomem *mbase = musb_channel->controller->base;
	struct musb *musb = musb_channel->controller->private_data;
	void __iomem *epio = musb->endpoints[musb_channel->epnum].regs;
	u8 bchannel = musb_channel->idx;
	u16 csr;

	if (channel->status != MUSB_DMA_STATUS_BUSY)
		return 0;

	musb_ep_select(mbase, musb_channel->epnum);
	if (musb_channel->transmit) {
		/*
		 * The programming guide says that we must clear
		 * the DMAENAB bit before the DMAMODE bit...
		 */
		csr = musb_readw(epio, MUSB_TXCSR);
		csr &= ~(MUSB_TXCSR_AUTOSET | MUSB_TXCSR_DMAENAB);
		musb_writew(epio, MUSB_TXCSR, csr);
		csr &= ~MUSB_TXCSR_DMAMODE;
		musb_writew(epio, MUSB_TXCSR, csr);
	} else {
		csr = musb_readw(epio, MUSB_RXCSR);
		csr &= ~(MUSB_RXCSR_AUTOCLEAR |
			 MUSB_RXCSR_DMAENAB |
			 MUSB_RXCSR_DMAMODE);
		musb_writew(epio, MUSB_RXCSR, csr);
	}

	musb_writew(mbase,
		    MUSB_HSDMA_CHANNEL_OFFSET(bchannel, MUSB_HSDMA_CONTROL), 0);

	/* report how far the channel got, e.g. until a short packet */
	channel->actual_len = musb_read_hsdma_addr(mbase, bchannel) -
			      musb_channel->start_addr;

	musb_write_hsdma_addr(mbase, bchannel, 0);
	musb_write_hsdma_count(mbase, bchannel, 0);
	channel->status = MUSB_DMA_STATUS_FREE;

	return 0;
}

/*
 * Only take requests that are worth a DMA transfer, and whose buffers
 * the cache maintenance of dma_map_single() cannot corrupt: it works on
 * whole ARCH_DMA_MINALIGN-sized lines, and invalidating a line shared
 * with other data would lose that data.
 */
static int dma_channel_is_compatible(struct dma_channel *channel,
				     u16 maxpacket, void *buf, u32 length)
{
	if (length < 2 * maxpacket)
		return false;

	return IS_ALIGNED((ulong)buf, ARCH_DMA_MINALIGN) &&
	       IS_ALIGNED(length, ARCH_DMA_MINALIGN);
}

irqreturn_t musbhs_dma_controller_irq(struct dma_controller *c)
{
	struct musb_dma_controller *controller = container_of(c,
			struct musb_dma_controller, controller);
	struct musb *musb = controller->private_data;
	void __iomem *mbase = controller->base;
	struct musb_dma_channel *musb_channel;
	struct dma_channel *channel;
	u8 bchannel, int_hsdma;
	u32 addr;
	u16 csr;

	/*
	 * Cleared on read by the original Mentor design, write one to clear
	 * on others such as the MediaTek one: do both.
	 */
	int_hsdma = musb_readb(mbase, MUSB_HSDMA_INTR);
	if (!int_hsdma)
		return IRQ_NONE;
	musb_writeb(mbase, MUSB_HSDMA_INTR, int_hsdma);

	for (bchannel = 0; bchannel < MUSB_HSDMA_CHANNELS; bchannel++) {
		if (!(int_hsdma & BIT(bchannel)))
			continue;

		musb_channel = &controller->channel[bchannel];
		channel = &musb_channel->channel;

		/* aborted since */
		if (channel->status != MUSB_DMA_STATUS_BUSY)
			continue;

		csr = musb_readw(mbase,
				 MUSB_HSDMA_CHANNEL_OFFSET(bchannel,
							   MUSB_HSDMA_CONTROL));
		if (csr & (1 << MUSB_HSDMA_BUSERROR_SHIFT)) {
			channel->status = MUSB_DMA_STATUS_BUS_ABORT;
			continue;
		}

		addr = musb_read_hsdma_addr(mbase, bchannel);
		channel->actual_len = addr - musb_channel->start_addr;

		pr_debug("ch %p, 0x%x -> 0x%x (%zu / %d)\n",
			 channel, musb_channel->start_addr, addr,
			 channel->actual_len, musb_channel->len);

		channel->status = MUSB_DMA_STATUS_FREE;

		/* completed */
		if (musb_channel->transmit &&
		    (!channel->desired_mode ||
		     (channel->actual_len % musb_channel->max_packet_sz))) {
			u8 epnum = musb_channel->epnum;
			void __iomem *epio = musb->endpoints[epnum].regs;
			u16 txcsr;

			/*
			 * The programming guide says that we
			 * must clear DMAENAB before DMAMODE.
			 */
			musb_ep_select(mbase, epnum);
			txcsr = musb_readw(epio, MUSB_TXCSR);
			if (channel->desired_mode == 1) {
				txcsr &= ~(MUSB_TXCSR_DMAENAB
					   | MUSB_TXCSR_AUTOSET);
				musb_writew(epio, MUSB_TXCSR, txcsr);
				/* Send out the packet */
				txcsr &= ~MUSB_TXCSR_DMAMODE;
				txcsr |= MUSB_TXCSR_DMAENAB;
			}
			txcsr |=  MUSB_TXCSR_TXPKTRDY;
			musb_writew(epio, MUSB_TXCSR, txcsr);
		}
		musb_dma_completion(musb, musb_channel->epnum,
				    musb_channel->transmit);
	}

	return IRQ_HANDLED;
}

void dma_controller_destroy(struct dma_controller *c)
{
	struct musb_dma_controller *controller = container_of(c,
			struct musb_dma_controller, controller);

	kfree(controller);
}

struct dma_controller *dma_controller_create(struct musb *musb,
					     void __iomem *base)
{
	struct musb_dma_controller *controller;

	controller = kzalloc(sizeof(*controller), GFP_KERNEL);
	if (!controller)
		return NULL;

	controller->private_data = musb;
	controller->base = base;

	controller->controller.start = dma_controller_start;
	controller->controller.stop = dma_controller_stop;
	controller->controller.channel_alloc = dma_channel_allocate;
	controller->controller.channel_release = dma_channel_release;
	controller->controller.channel_program = dma_channel_program;
	controller->controller.channel_abort = dma_channel_abort;
	controller->controller.is_compatible = dma_channel_is_compatible;

	return &controller->controller;
}
