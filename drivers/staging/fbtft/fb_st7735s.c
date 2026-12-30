/*
 * FB driver for the ST7735S-family 128x128 sub-LCD controller
 * (MediaTek "st7735s" fbtft path, CONFIG_FB_TFT_ST7735S).
 *
 * RECONSTRUCTED driver. This file is not recovered vendor source; it is a
 * reconstruction of the shipping TCL T408DL kernel driver from binary
 * evidence recorded in
 *   research/kernel/display-driver-recovery/FINDINGS.md §12-§13
 * and its supporting artifacts (all-targets-pseudocode.c,
 * supplemental-pseudocode.c, recovered-data-tables.txt and the preserved
 * init_lcd_st7735s listing). Every register sequence, log string, delay,
 * GRAM-offset table and control-flow decision below is backed by those
 * records; shipping-kernel virtual addresses are kept in comments for
 * traceability only. Unrecovered details are marked explicitly and must
 * not be "improved" without new evidence.
 *
 * The driver is the 128x128 cover/sub display path, separate from the
 * 240x320 main SPI panels (st7789v/gc9307p LCM drivers). It supports the
 * three recovered exterior-LCD variants selected by two "id-gpios" pins:
 *   ST7735S:TDT:128x128  (TD_TNSQ1402_3T)
 *   ST7735S:TXD:128x128  (TXDT144SF_65)
 *   GC9104P:COE:128x128  (initialized by the gc9304p sequence)
 *
 * Copyright (C) 2026 Reconstruction from shipping-binary evidence.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 */

#include <linux/module.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/delay.h>
#include <linux/mutex.h>
#include <linux/gpio.h>
#include <linux/gpio/consumer.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/pinctrl/consumer.h>

#include "fbtft.h"

/*
 * Shipping spi_driver/platform_driver .name (0xC0FD5FC8, FINDINGS §13.7).
 * Note: unlike the in-tree siblings this name carries no "fb_" prefix;
 * the prefix-free name is what the shipping binary registers.
 */
#define DRVNAME "st7735s"

/*
 * Shipping control state (FINDINGS §13.1). The binary keeps these in a
 * vendor .bss/.data block; they are modeled here as file-scope statics.
 */
static int sublcd_id_gpios[2];		/* 0xC196755C +0x00/+0x04 */
static int sublcd_selector;		/* 0xC196755C +0x0C */
static const char *sublcd_name = "no sublcd"; /* 0xC13F4D38 initial value */
static char sublcd_name_buf[20];	/* 0xC19674D8: 20-byte name copy */
static char sublcd_name_sprintf[20];	/* 0xC13F7060: sprintf target; size not
					 * recovered, all variant names are
					 * 19 chars + NUL so 20 B suffice */
static DEFINE_MUTEX(sublcd_lock);	/* 0xC13F4E60 */

/*
 * Per-selector GRAM window tables (FINDINGS §13.4). Three entries each;
 * every selector yields a 128x128 visible window and only the GRAM offset
 * differs:
 *   selector 0: (0, 32)   - ST7735S variants (160-gate-line controllers)
 *   selector 1: (2, 33)   - recovered table data; the recovered selection
 *                           logic (§13.2) never produces selector 1, the
 *                           entry is preserved as recovered
 *   selector 2: (0, 0)    - GC9104P (full-frame)
 */
static const u32 win_tab_xs[3] = {   0,   2,   0 }; /* 0xC0EB0248 */
static const u32 win_tab_xe[3] = { 127, 129, 127 }; /* 0xC0EB0254 */
static const u32 win_tab_ys[3] = {  32,  33,   0 }; /* 0xC11311E4 */
static const u32 win_tab_ye[3] = { 159, 160, 127 }; /* 0xC0EB0260 */

static void init_lcd(struct fbtft_par *par);

/*
 * set_addr_win - shipping 0xC0ACD804 (FINDINGS §13.4).
 *
 * The fb-supplied window coordinates are only logged; CASET/RASET are
 * loaded from the per-selector tables above (the arguments never reach the
 * panel). Selectors > 2 skip the table load and reuse the last-loaded
 * window values ("stale registers", unsigned compare in the shipping
 * binary); that path is unreachable with the recovered selection logic,
 * which only produces 0 and 2, and is preserved as recovered.
 */
static void set_addr_win(struct fbtft_par *par, int xs, int ys,
			int xe, int ye)
{
	static u32 win_xs, win_xe, win_ys, win_ye;

	dev_dbg(par->info->device, "set_addr_win(xs=%d, ys=%d, xe=%d, ye=%d)\n",
		xs, ys, xe, ye);

	mutex_lock(&sublcd_lock);

	if ((unsigned)sublcd_selector <= 2) {
		win_xs = win_tab_xs[sublcd_selector];
		win_xe = win_tab_xe[sublcd_selector];
		win_ys = win_tab_ys[sublcd_selector];
		win_ye = win_tab_ye[sublcd_selector];
	}

	/* Stock passes four data bytes, including a high byte per coordinate. */
	write_reg(par, 0x2a, win_xs >> 8, win_xs & 0xff,
		  win_xe >> 8, win_xe & 0xff);
	write_reg(par, 0x2b, win_ys >> 8, win_ys & 0xff,
		  win_ye >> 8, win_ye & 0xff);
	write_reg(par, 0x2c);			/* RAMWR */

	mutex_unlock(&sublcd_lock);
}

/*
 * set_var - shipping 0xC0ACDD00 (FINDINGS §13.6).
 *
 * MADCTL (0x36) per rotation, BGR from par->bgr (shipping par+0x1C0).
 * Rotation values other than 0/90/180/270 write nothing (shipping
 * behavior, preserved).
 *
 * The shipping binary gates a "set_var()" trace on par[0x1B3] & 4: a byte
 * load of the top byte of par->debug (shipping par+0x1B0; layout anchored
 * by par->bgr at +0x1C0) testing bit 26, i.e. DEBUG_INIT_DISPLAY (1<<26).
 * The in-tree fbtft_par_dbg() helper compiles to exactly that check plus
 * dev_info(par->info->device, ...), matching the shipping _dev_info call.
 */
static int set_var(struct fbtft_par *par)
{
	fbtft_par_dbg(DEBUG_INIT_DISPLAY, par, "set_var()\n");

	switch (par->info->var.rotate) {
	case 0:
		write_reg(par, 0x36, 0xc0 | (par->bgr << 3));
		break;
	case 90:
		write_reg(par, 0x36, 0x60 | (par->bgr << 3));
		break;
	case 180:
		write_reg(par, 0x36, 0x00 | (par->bgr << 3));
		break;
	case 270:
		write_reg(par, 0x36, 0xa0 | (par->bgr << 3));
		break;
	}

	return 0;
}

/*
 * set_blank - shipping 0xC0ACDC18 (FINDINGS §13.5).
 *
 * Argument convention per this tree's fbtft-core (fbtft_fb_blank): the
 * blank states (POWERDOWN/NORMAL/...) pass true, FB_BLANK_UNBLANK passes
 * false. The blank path sends DISPOFF (0x28), 30 ms, SLPIN (0x10), 120 ms
 * and returns 0; the unblank path performs a full re-init (init_lcd +
 * set_var) and returns 1. The unusual 0/1 return values are shipping
 * behavior and preserved.
 *
 * Note: the FINDINGS §13.5 summary sketch shows the blank path returning
 * before the trailing mutex_unlock. Taken literally that leaves the lock
 * held after the init_display tail call set_blank(par, 1) and would
 * deadlock the first set_addr_win - contradicted by the verified working
 * fb1 output (research/DISPLAY_M2.md). The sketch's trailing
 * "mutex_unlock; return r" is only live code if its inline returns are
 * ret assignments; the reconstruction uses that self-consistent reading.
 * Flagged in PROGRESS.md as an unreconciled summary artifact.
 */
static int set_blank(struct fbtft_par *par, bool on)
{
	int ret;

	printk(KERN_INFO "fbtft: %s %s\n", "set_blank",
	       on ? "blank" : "unblank");

	mutex_lock(&sublcd_lock);

	if (on) {
		write_reg(par, 0x28);		/* DISPOFF */
		mdelay(30);
		write_reg(par, 0x10);		/* SLPIN */
		mdelay(120);
		ret = 0;
	} else {
		init_lcd(par);
		set_var(par);
		ret = 1;
	}

	mutex_unlock(&sublcd_lock);

	return ret;
}

/*
 * init_lcd_st7735s - shipping 0xC0ACE0EC (FINDINGS §13.3; preserved
 * disassembly: ../display-driver-recovery/init_lcd_st7735s-0xc0ace0ec/).
 * Sequence recovered verbatim; every write_register length below equals
 * 1 + data-byte count, matching the shipping call sites.
 *
 * Delays: the shipping code loops arm_delay_ops.const_udelay(0x26666608)
 * (~1 ms per FINDINGS §3/§13.3) x120 / x10 / x5; reconstructed here as
 * equivalent mdelay() busy-waits (120/10/5 ms).
 */
static void init_lcd_st7735s(struct fbtft_par *par)
{
	printk(KERN_INFO "[fbtft] %s\n", "init_lcd_st7735s");

	par->fbtftops.reset(par);

	write_reg(par, 0x11);			/* SLPOUT */
	mdelay(120);

	write_reg(par, 0xf0, 0x01);
	write_reg(par, 0xb1, 0x09, 0x1c, 0x1d);
	write_reg(par, 0xb2, 0x01, 0x2c, 0x2d);
	write_reg(par, 0xb3, 0x01, 0x2c, 0x2d, 0x01, 0x2c, 0x2d);
	write_reg(par, 0xb4, 0x00);
	write_reg(par, 0xb6, 0xb4, 0xf0);
	write_reg(par, 0xc0, 0xa4, 0x04, 0x84);
	write_reg(par, 0xc1, 0xc6);
	write_reg(par, 0xc2, 0x0a, 0x00);
	write_reg(par, 0xc3, 0x8a, 0x2a);
	write_reg(par, 0xc4, 0x8a, 0xee);
	write_reg(par, 0xc5, 0x17);
	write_reg(par, 0x36, 0x08);		/* MADCTL */

	write_reg(par, 0xe0,			/* gamma+ (16 values) */
		  0x0a, 0x19, 0x0c, 0x14, 0x2a, 0x28,
		  0x1f, 0x20, 0x1e, 0x1a, 0x22, 0x35,
		  0x00, 0x07, 0x02, 0x10);
	write_reg(par, 0xe1,			/* gamma- (16 values) */
		  0x0a, 0x1a, 0x0c, 0x13, 0x2d, 0x2c,
		  0x29, 0x2e, 0x2e, 0x2d, 0x37, 0x3c,
		  0x00, 0x07, 0x03, 0x10);

	write_reg(par, 0x3a, 0x05);		/* COLMOD: 16bpp RGB565 */

	/*
	 * The shipping binary sends command 0x34 here
	 * (c0ace424: "mov r2,#0x34"), immediately followed by 0x29 (DISPON).
	 * FINDINGS §13.3 labels the 0x34 write "DISPOFF", but 0x34 is not the
	 * standard DISPOFF (0x28). The byte value is authoritative and is
	 * preserved verbatim; the label discrepancy is left unreconciled.
	 */
	write_reg(par, 0x34);
	write_reg(par, 0x29);		/* DISPON */

	mdelay(10);

	write_reg(par, 0x2c);		/* RAMWR */

	mdelay(5);

	/* Shipping format slot 0xC10AAEBB with argument "init_lcd_st7735s";
	 * renders as "[fbtft] init_lcd_st7735s done" (FINDINGS §13.3). */
	printk(KERN_INFO "[fbtft] %s done\n", "init_lcd_st7735s");
}

/*
 * init_lcd dispatcher - shipping 0xC0ACDDC0 (FINDINGS §13.3): selector 2
 * runs the inline GC9304P sequence, any other selector runs
 * init_lcd_st7735s. The GC9304P sequence below is recovered verbatim from
 * the shipping decompile (supplemental-pseudocode.c).
 *
 * Naming discrepancy (FINDINGS §13.2/§13.3, preserved unreconciled): the
 * panel-selection log calls this panel "GC9104P" while the init-path log
 * string here is "init_lcd_gc9304p". Both strings are shipping evidence.
 */
static void init_lcd(struct fbtft_par *par)
{
	if (sublcd_selector == 2) {
		printk(KERN_INFO "[fbtft] %s\n", "init_lcd_gc9304p");

		par->fbtftops.reset(par);

		write_reg(par, 0xfe);
		write_reg(par, 0xfe);
		write_reg(par, 0xef);
		write_reg(par, 0xb3, 0x03);
		write_reg(par, 0x21);
		write_reg(par, 0x36, 0x08);
		write_reg(par, 0x3a, 0x05);
		write_reg(par, 0xb4, 0x21);
		write_reg(par, 0xb6, 0x01);
		write_reg(par, 0xa3, 0x11);
		write_reg(par, 0xb1, 0xc0);
		write_reg(par, 0xe6, 0x50, 0x43);
		write_reg(par, 0xe7, 0x56, 0x43);
		write_reg(par, 0xf0,			/* 14 data bytes */
			  0x0b, 0x4d, 0x1b, 0x5e, 0x8c, 0x2c, 0x2d,
			  0x00, 0x00, 0x10, 0x12, 0x15, 0x14, 0x0f);
		write_reg(par, 0xf1,			/* 14 data bytes */
			  0x01, 0x28, 0x2d, 0x3a, 0xb8, 0x0d, 0x0e,
			  0x00, 0x00, 0x08, 0x08, 0x18, 0x16, 0x0f);
		write_reg(par, 0xfe);
		write_reg(par, 0xff);
		write_reg(par, 0x11);

		mdelay(120);

		write_reg(par, 0x29);

		mdelay(10);

		write_reg(par, 0x2c);

		mdelay(5);
	} else {
		init_lcd_st7735s(par);
	}
}

/*
 * init_display - shipping 0xC0ACD96C (FINDINGS §13.2).
 *
 * Two "id-gpios" are read, requested ("init_gpio") and set as inputs; the
 * "state_spi_all" pinctrl state is selected; the raw GPIO levels then
 * select the panel:
 *
 *   id0=1 (any id1) -> selector 0, "ST7735S:TDT:128x128" (TD_TNSQ1402_3T)
 *   id0=0, id1=1    -> selector 0, "ST7735S:TXD:128x128" (TXDT144SF_65)
 *   id0=0, id1=0    -> selector 2, "GC9104P:COE:128x128" (gc9304p init)
 *   else            -> error log, selector unchanged
 *
 * The id log prints a third field "id2" that the shipping binary always
 * passes as constant 0 (only two id-gpios exist); preserved.
 *
 * The 114/117/120/89 constants in the logs are source line numbers baked
 * in by the shipping compiler; preserved verbatim. The %s label arguments
 * of the gpio_request/gpio_direction/pinctrl messages and the error
 * returns on those paths were not recovered from the binary; the exact
 * format strings are preserved and "init_display" is used as a documented
 * placeholder label (flagged in PROGRESS.md).
 *
 * Tail (shipping): init under the control mutex, then set_blank(par, 1).
 * With this tree's fbtft-core convention (true = blank state) that blanks
 * the panel (DISPOFF+SLPIN); the panel comes up on the first FB unblank,
 * which re-runs the full init (init_lcd + set_var). FINDINGS §13.2's
 * parenthetical "(unblank => full re-init + set_var)" attached to this
 * call is contradicted by §13.5's branch structure and the core dispatch;
 * flagged in PROGRESS.md, unresolved.
 */
static int init_display(struct fbtft_par *par)
{
	struct device *dev = par->info->device;
	struct device_node *np = dev->of_node;
	struct gpio_desc *desc;
	struct pinctrl *pinctrl;
	struct pinctrl_state *state;
	const char *name = NULL;
	int gpio, id0, id1, ret, i;

	for (i = 0; i < 2; i++) {
		gpio = of_get_named_gpio_flags(np, "id-gpios", i, NULL);
		if ((unsigned)gpio > 512) {
			printk(KERN_ERR "[fbtft]%s,%d\n", "init_gpio", 114);
			return -EINVAL;
		}
		sublcd_id_gpios[i] = gpio;

		if (gpio_request(gpio, "init_gpio")) {
			printk(KERN_ERR "%s %d gpio_request failed.\n",
			       "init_display", 117);
			return -EINVAL;
		}

		desc = gpio_to_desc(gpio);
		ret = desc ? gpiod_direction_input(desc) : -EINVAL;
		if (ret) {
			printk(KERN_ERR "%s %d, gpio_direction failed.[%d]\n",
			       "init_display", 120, ret);
			return ret;
		}
	}

	pinctrl = devm_pinctrl_get(dev);
	if (IS_ERR(pinctrl)) {
		printk(KERN_ERR "%s Cannot find state_spi_all %d!\n",
		       "init_display", (int)PTR_ERR(pinctrl));
		return PTR_ERR(pinctrl);
	}

	state = pinctrl_lookup_state(pinctrl, "state_spi_all");
	if (IS_ERR(state)) {
		printk(KERN_ERR "%s Cannot find state_spi_all %d!\n",
		       "init_display", (int)PTR_ERR(state));
		return PTR_ERR(state);
	}

	ret = pinctrl_select_state(pinctrl, state);
	if (ret) {
		printk(KERN_ERR "%s: state_spi_all select ret = %d\n",
		       "init_display", ret);
		return ret;
	}

	id0 = gpiod_get_raw_value(gpio_to_desc(sublcd_id_gpios[0]));
	id1 = gpiod_get_raw_value(gpio_to_desc(sublcd_id_gpios[1]));
	printk(KERN_INFO "fbtft %s: id0=%d, id1=%d, id2=%d\n",
	       "init_source", id0, id1, 0);

	sublcd_selector = 0;		/* shipping default */

	if (id0 == 1) {
		name = "ST7735S:TDT:128x128";
		printk(KERN_INFO
		       "[fbtft]The source of sub lcd is TD_TNSQ1402_3T\n");
	} else if (id0 == 0 && id1 == 1) {
		name = "ST7735S:TXD:128x128";
		printk(KERN_INFO
		       "[fbtft]The source of sub lcd is TXDT144SF_65\n");
	} else if (id0 == 0 && id1 == 0) {
		sublcd_selector = 2;
		name = "GC9104P:COE:128x128";
		printk(KERN_INFO
		       "[fbtft]The source of sub lcd is GC9104P\n");
	} else {
		printk(KERN_INFO
		       "[fbtft]err, unknown lcd source.[%s,%d]\n",
		       "init_source", 89);
	}

	if (name) {
		/* Shipping: 20-byte copy to 0xC19674D8, store to *0xC13F4D38,
		 * then sprintf to 0xC13F7060 (consumer not recovered). All
		 * three names are exactly 19 chars + NUL. The unknown-source
		 * path (practically unreachable: id values outside {0,1})
		 * leaves the name state untouched. */
		memcpy(sublcd_name_buf, name, 20);
		sublcd_name = name;
		sprintf(sublcd_name_sprintf, "%s", name);
	}

	mutex_lock(&sublcd_lock);
	init_lcd(par);
	mutex_unlock(&sublcd_lock);

	set_blank(par, 1);

	return 0;
}

static int sublcd_write_vmem(struct fbtft_par *par, size_t offset, size_t len)
{
	int ret = fbtft_write_vmem16_bus8(par, offset, len);

	if (par->spi)
		dev_info_ratelimited(&par->spi->dev,
			"cover pixels: offset=%zu len=%zu txbuf=%zu spi=%uHz mode=%#x bits=%u ret=%d\n",
			offset, len, par->txbuf.len, par->spi->max_speed_hz,
			par->spi->mode, par->spi->bits_per_word, ret);
	return ret;
}

/*
 * Driver template - shipping .data block 0xC13F4D30+ (FINDINGS §13.7):
 * 128x128, regwidth 8, buswidth 8 (0xC13F4D3C/40/44 = 0x80/0x80/0x08).
 * The stock ops template has exactly four non-NULL slots: set_addr_win (+0x10),
 * init_display (+0x20), blank (+0x24) and set_var (§12.3 puts set_var at
 * ops+0x3C; §13.7's "+0x38" is a transcription slip - flagged in
 * PROGRESS.md). write_register/reset are left NULL: fbtft-core fills
 * fbtft_write_reg8_bus8 / fbtft_reset at alloc time (shipping par+0x70 /
 * par+0x78 behavior). No init_sequence: the imperative init above replaces
 * the s16 replay path, so fbtft-core keeps this driver's init_display op.
 * bpp is left to the fbtft-core default (16), matching the M2-verified
 * RGB565 fb1 geometry (128x128, stride 256). KISO-05 adds a
 * diagnostic wrapper around the same default write_vmem implementation.
 */
static struct fbtft_display display = {
	.regwidth = 8,
	.buswidth = 8,
	.width = 128,
	.height = 128,
	.fbtftops = {
		.write_vmem = sublcd_write_vmem,
		.set_addr_win = set_addr_win,
		.init_display = init_display,
		.blank = set_blank,
		.set_var = set_var,
	},
};

FBTFT_REGISTER_DRIVER(DRVNAME, "mediatek,st7735s", &display);

MODULE_ALIAS("spi:" DRVNAME);
MODULE_ALIAS("platform:" DRVNAME);

MODULE_DESCRIPTION("FB driver for the ST7735S 128x128 sub-LCD "
		   "(TDT/TXD/GC9104P variants)");
MODULE_LICENSE("GPL");
