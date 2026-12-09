// SPDX-License-Identifier: GPL-2.0-only
/*
 * MediaTek MT6765 power domains
 *
 * Only the display (MM) domain is described so far. The data is that of the
 * MediaTek BSP scpsys driver.
 */

#include <dm.h>
#include <dt-bindings/power/mt6765-power.h>
#include <linux/bitops.h>

#include "mtk-power-domain.h"

#define MT6765_SPM_PWR_STATUS			0x180
#define MT6765_SPM_PWR_STATUS_2ND		0x184

#define MT6765_INFRA_TOPAXI_PROTECTEN_SET	0x2a0
#define MT6765_INFRA_TOPAXI_PROTECTEN_CLR	0x2a4
#define MT6765_INFRA_TOPAXI_PROTECTEN_STA1	0x228
#define MT6765_INFRA_TOPAXI_PROTECTEN_1_SET	0x2a8
#define MT6765_INFRA_TOPAXI_PROTECTEN_1_CLR	0x2ac
#define MT6765_INFRA_TOPAXI_PROTECTEN_1_STA1	0x258

#define MT6765_TOP_AXI_PROT_EN_INFRA_MM		(BIT(19) | BIT(20))
#define MT6765_TOP_AXI_PROT_EN_INFRA_MM_2ND	(BIT(16) | BIT(17))
#define MT6765_TOP_AXI_PROT_EN_DISP		(BIT(10) | BIT(11))
#define MT6765_TOP_AXI_PROT_EN_DISP_2ND		(BIT(1) | BIT(2))

/* as in the BSP, the acknowledge of a release is not waited for */
#define MT6765_BUS_PROT_TOPAXI(_mask)				\
	BUS_PROT_WR_IGN(INFRA, _mask,				\
			MT6765_INFRA_TOPAXI_PROTECTEN_SET,	\
			MT6765_INFRA_TOPAXI_PROTECTEN_CLR,	\
			MT6765_INFRA_TOPAXI_PROTECTEN_STA1)

#define MT6765_BUS_PROT_TOPAXI_1(_mask)				\
	BUS_PROT_WR_IGN(INFRA, _mask,				\
			MT6765_INFRA_TOPAXI_PROTECTEN_1_SET,	\
			MT6765_INFRA_TOPAXI_PROTECTEN_1_CLR,	\
			MT6765_INFRA_TOPAXI_PROTECTEN_1_STA1)

static const struct mtk_scp_domain_data mt6765_scp_domain[] = {
	[MT6765_POWER_DOMAIN_MM] = {
		.sta_mask = PWR_STATUS_DISP,
		.ctl_offs = 0x30c,
		.pwr_sta_offs = MT6765_SPM_PWR_STATUS,
		.pwr_sta2nd_offs = MT6765_SPM_PWR_STATUS_2ND,
		.sram_pdn_bits = GENMASK(8, 8),
		.sram_pdn_ack_bits = GENMASK(12, 12),
		.bp_cfg = {
			MT6765_BUS_PROT_TOPAXI_1(MT6765_TOP_AXI_PROT_EN_INFRA_MM),
			MT6765_BUS_PROT_TOPAXI_1(MT6765_TOP_AXI_PROT_EN_INFRA_MM_2ND),
			MT6765_BUS_PROT_TOPAXI(MT6765_TOP_AXI_PROT_EN_DISP),
			MT6765_BUS_PROT_TOPAXI(MT6765_TOP_AXI_PROT_EN_DISP_2ND),
		},
	},
};

MTK_SCP_SOC_DATA(mt6765, mt6765_scp_domain);

static const struct udevice_id mt6765_power_domain_ids[] = {
	{
		.compatible = "mediatek,mt6765-power-controller",
		.data = (ulong)&mt6765_scp_soc_data,
	},
	{ /* sentinel */ }
};

U_BOOT_DRIVER(mt6765_power_domain) = {
	.name = "mt6765_power_domain",
	.id = UCLASS_POWER_DOMAIN,
	.ops = &mtk_power_domain_ops,
	.probe = mtk_power_controller_probe,
	.of_match = mt6765_power_domain_ids,
	.priv_auto = sizeof(struct mtk_scpsys),
};
