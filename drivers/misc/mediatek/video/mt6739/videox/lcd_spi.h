/* SPDX-License-Identifier: GPL-2.0 */
#ifndef MT6739_LCD_SPI_H
#define MT6739_LCD_SPI_H

#include <linux/types.h>

#define LCD_SPI_WIDTH	240
#define LCD_SPI_HEIGHT	320

/* Both panel drivers hold this lock over complete DCS sequences. */
void lcd_spi_lock(void);
void lcd_spi_unlock(void);
void mt_lcd_spi_write_com(unsigned int cmd);
void mt_lcd_spi_write_data(unsigned int data);
void spi_lcm_update(unsigned int x, unsigned int y,
		    unsigned int width, unsigned int height);

int spi_display_kickoff(const void *src, unsigned int pitch, size_t bytes,
			unsigned int fmt);

#endif
