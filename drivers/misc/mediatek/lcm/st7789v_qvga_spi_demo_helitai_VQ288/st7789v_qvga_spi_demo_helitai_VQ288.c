/*
 * Reconstructed ST7789V QVGA SPI LCM driver for TCL T408DL.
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
extern void spi_lcm_update(unsigned int x, unsigned int y,
			   unsigned int width, unsigned int height);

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
	static const unsigned char porch[] = { 4, 4, 0, 0x33, 0x33 };
	static const unsigned char gamma_pos[] = {
		0xd0, 0x00, 0x02, 0x07, 0x0b, 0x1a, 0x31,
		0x54, 0x40, 0x29, 0x12, 0x12, 0x12, 0x17
	};
	static const unsigned char gamma_neg[] = {
		0xd0, 0x00, 0x02, 0x07, 0x05, 0x25, 0x2d,
		0x44, 0x45, 0x1c, 0x18, 0x16, 0x1c, 0x1d
	};

	SET_RESET_PIN(1);
	MDELAY(10);
	SET_RESET_PIN(0);
	MDELAY(10);
	SET_RESET_PIN(1);
	MDELAY(120);

	lcd_spi_lock();
	printk(KERN_INFO "ST7789_Init\n");

	mt_lcd_spi_write_com(0x11);
	MDELAY(120);
	mt_lcd_spi_write_com(0x36);
	mt_lcd_spi_write_data(0x00);
	mt_lcd_spi_write_com(0x3a);
	mt_lcd_spi_write_data(0x05);
	mt_lcd_spi_write_com(0xb2);
	lcm_write_data_array(porch, sizeof(porch));
	mt_lcd_spi_write_com(0xb7);
	mt_lcd_spi_write_data(0x35);
	mt_lcd_spi_write_com(0xbb);
	mt_lcd_spi_write_data(0x35);
	mt_lcd_spi_write_com(0xc0);
	mt_lcd_spi_write_data(0x2c);
	mt_lcd_spi_write_com(0xc2);
	mt_lcd_spi_write_data(0x01);
	mt_lcd_spi_write_com(0xc3);
	mt_lcd_spi_write_data(0x0b);
	mt_lcd_spi_write_com(0xc4);
	mt_lcd_spi_write_data(0x20);
	mt_lcd_spi_write_com(0xc6);
	mt_lcd_spi_write_data(0x0f);
	mt_lcd_spi_write_com(0xd0);
	mt_lcd_spi_write_data(0xa4);
	mt_lcd_spi_write_data(0xa1);
	mt_lcd_spi_write_com(0xe0);
	lcm_write_data_array(gamma_pos, sizeof(gamma_pos));
	mt_lcd_spi_write_com(0xe1);
	lcm_write_data_array(gamma_neg, sizeof(gamma_neg));
	mt_lcd_spi_write_com(0x35);
	/*
	 * Preserve the shipping binary's anomalous zero command after TEON.
	 * Its intent is unknown; do not silently remove it from the port.
	 */
	mt_lcd_spi_write_com(0x00);
	mt_lcd_spi_write_com(0x29);
	mt_lcd_spi_write_com(0x2c);
	spi_lcm_update(0, 0, FRAME_WIDTH, FRAME_HEIGHT);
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

struct LCM_DRIVER st7789v_qvga_spi_demo_helitai_vq288_lcm_drv = {
	.name = "st7789v_qvga_spi",
	.set_util_funcs = lcm_set_util_funcs,
	.get_params = lcm_get_params,
	.init = lcm_init,
	.suspend = lcm_suspend,
	.resume = lcm_resume,
};
