/*
 * Reconstructed GC9307P QVGA SPI command-mode LCM driver for TCL T408DL.
 *
 * The command sequence, parameters and callback behavior below are taken from
 * the shipping-kernel evidence recorded in
 * research/kernel/display-driver-recovery/FINDINGS.md sections 9 and 11.
 * The SPI transport is intentionally referenced, not implemented here.
 */

#include <linux/kernel.h>
#include <linux/string.h>

#include "lcm_drv.h"

/*
 * External SPI transport dependencies. Their source files are absent from this
 * kernel tree. These declarations describe the verified call sites only; they
 * do not provide or reconstruct the transport implementation.
 */
extern void lcd_spi_lock(void);
extern void lcd_spi_unlock(void);
extern void mt_lcd_spi_write_com(unsigned int cmd);
extern void mt_lcd_spi_write_data(unsigned int data);

#define FRAME_WIDTH	240
#define FRAME_HEIGHT	320

static struct LCM_UTIL_FUNCS lcm_util;

#define SET_RESET_PIN(value)	lcm_util.set_reset_pin(value)
#define MDELAY(milliseconds)	lcm_util.mdelay(milliseconds)

static void lcm_set_util_funcs(const struct LCM_UTIL_FUNCS *util)
{
	memcpy(&lcm_util, util, sizeof(lcm_util));
}

static void lcm_get_params(struct LCM_PARAMS *params)
{
	memset(params, 0, sizeof(*params));

	/*
	 * Preserve the shipping binary's LCM_TYPE_DSI metadata. The recovered
	 * transport is SPI; this source does not attempt to reconcile that
	 * unresolved display-pipeline discrepancy.
	 */
	params->type = LCM_TYPE_DSI;
	params->width = FRAME_WIDTH;
	params->height = FRAME_HEIGHT;

	params->dsi.mode = SYNC_PULSE_VDO_MODE;
	params->dsi.LANE_NUM = LCM_ONE_LANE;
	params->dsi.PS = LCM_PACKED_PS_16BIT_RGB565;
	params->dsi.packet_size = 0x100;
	params->dsi.vertical_sync_active = 4;
	params->dsi.vertical_backporch = 0x24;
	params->dsi.vertical_frontporch = 0x28;
	params->dsi.vertical_active_line = FRAME_HEIGHT;
	params->dsi.horizontal_sync_active = 0x0a;
	params->dsi.horizontal_backporch = 0x19;
	params->dsi.horizontal_frontporch = 0x19;
	params->dsi.horizontal_active_pixel = FRAME_WIDTH;
	params->dsi.PLL_CLOCK = 0x3c;
	params->physical_width = 0x2b;
	params->physical_height = 0x39;
}

static void lcm_write_data_array(const unsigned char *data, unsigned int count)
{
	unsigned int i;

	for (i = 0; i < count; i++)
		mt_lcd_spi_write_data(data[i]);
}

static void lcm_init(void)
{
	static const unsigned char sync_porch[] = { 0x13, 0x00 };
	static const unsigned char gamma0[] = {
		0x80, 0x02, 0x07, 0x07, 0x06, 0x34
	};
	static const unsigned char gamma1[] = {
		0x4d, 0x77, 0x76, 0x29, 0x2b, 0x9f
	};
	static const unsigned char gamma2[] = {
		0x40, 0x00, 0x06, 0x07, 0x07, 0x24
	};
	static const unsigned char gamma3[] = {
		0x36, 0xd6, 0xb6, 0x03, 0x04, 0xbf
	};

	SET_RESET_PIN(1);
	MDELAY(10);
	SET_RESET_PIN(0);
	MDELAY(10);
	SET_RESET_PIN(1);
	MDELAY(120);

	lcd_spi_lock();
	printk(KERN_INFO "gc9307p_init\n");

	mt_lcd_spi_write_com(0xfe);
	mt_lcd_spi_write_com(0xfe);
	mt_lcd_spi_write_com(0xef);
	mt_lcd_spi_write_com(0x36);
	mt_lcd_spi_write_data(0x48);
	mt_lcd_spi_write_com(0x3a);
	mt_lcd_spi_write_data(0x05);
	mt_lcd_spi_write_com(0x21);
	mt_lcd_spi_write_com(0x86);
	mt_lcd_spi_write_data(0x98);
	mt_lcd_spi_write_com(0x89);
	mt_lcd_spi_write_data(0x03);
	mt_lcd_spi_write_com(0x8b);
	mt_lcd_spi_write_data(0x84);
	mt_lcd_spi_write_com(0x8d);
	mt_lcd_spi_write_data(0x33);
	mt_lcd_spi_write_com(0x8e);
	mt_lcd_spi_write_data(0x0f);
	mt_lcd_spi_write_com(0xe8);
	lcm_write_data_array(sync_porch, sizeof(sync_porch));
	mt_lcd_spi_write_com(0xff);
	mt_lcd_spi_write_data(0x62);
	mt_lcd_spi_write_com(0x98);
	mt_lcd_spi_write_data(0x3e);
	mt_lcd_spi_write_com(0x9c);
	mt_lcd_spi_write_data(0x4b);
	mt_lcd_spi_write_com(0x99);
	mt_lcd_spi_write_data(0x3e);
	mt_lcd_spi_write_com(0x9d);
	mt_lcd_spi_write_data(0x4b);
	mt_lcd_spi_write_com(0xc3);
	mt_lcd_spi_write_data(0x2d);
	mt_lcd_spi_write_com(0xc4);
	mt_lcd_spi_write_data(0x2d);
	mt_lcd_spi_write_com(0xc9);
	mt_lcd_spi_write_data(0x0f);
	mt_lcd_spi_write_com(0xf0);
	lcm_write_data_array(gamma0, sizeof(gamma0));
	mt_lcd_spi_write_com(0xf1);
	lcm_write_data_array(gamma1, sizeof(gamma1));
	mt_lcd_spi_write_com(0xf2);
	lcm_write_data_array(gamma2, sizeof(gamma2));
	mt_lcd_spi_write_com(0xf3);
	lcm_write_data_array(gamma3, sizeof(gamma3));
	mt_lcd_spi_write_com(0x35);
	mt_lcd_spi_write_data(0x00);
	mt_lcd_spi_write_com(0x44);
	mt_lcd_spi_write_data(0x00);
	mt_lcd_spi_write_data(0x0a);
	mt_lcd_spi_write_com(0x11);
	MDELAY(120);
	mt_lcd_spi_write_com(0x29);
	mt_lcd_spi_write_com(0x2c);
	/* The recovered GC9307P path does not call spi_lcm_update here. */
	lcd_spi_unlock();
}

static void lcm_suspend(void)
{
	lcd_spi_lock();
	mt_lcd_spi_write_com(0x28);
	MDELAY(50);
	mt_lcd_spi_write_com(0x10);
	lcd_spi_unlock();
}

static void lcm_resume(void)
{
	lcm_init();
}

struct LCM_DRIVER gc9307p_qvga_spi_cmd_lcm_drv = {
	.name = "gc9307p_qvga_spi",
	.set_util_funcs = lcm_set_util_funcs,
	.get_params = lcm_get_params,
	.init = lcm_init,
	.suspend = lcm_suspend,
	.resume = lcm_resume,
};
