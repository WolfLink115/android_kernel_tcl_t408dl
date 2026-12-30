// SPDX-License-Identifier: GPL-2.0
/*
 * TCL T408DL main LCD transport. See display-driver-recovery/FINDINGS.md
 * section 10. The two LCMs share one command bus and one frame worker.
 */
#include <linux/completion.h>
#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/interrupt.h>
#include <linux/kthread.h>
#include <linux/module.h>
#include <linux/of_gpio.h>
#include <linux/of_irq.h>
#include <linux/pinctrl/consumer.h>
#include <linux/slab.h>
#include <linux/spi/spi.h>
#include <uapi/linux/sched/types.h>

#include "disp_session.h"
#include "lcd_spi.h"

#define LCD_SPI_HZ	60000000
#define FRAME_PIXELS	(LCD_SPI_WIDTH * LCD_SPI_HEIGHT)
#define FRAME_BYTES	(FRAME_PIXELS * sizeof(u16))
#define TE_TIMEOUT	30	/* jiffies */

struct lcd_spi {
	struct spi_device *spi;
	int wrx;
	int te_irq;
	struct completion te_done;
	unsigned int kickoff_delay;
	struct task_struct *thread;
	wait_queue_head_t waitq;
	bool ready;
	u16 *pending;
	u16 *wire;
	u8 *command;
};

/*
 * Publication and removal require both locks, in this order. Readers
 * need only the lock for their path. Neither lock depends on a live
 * device, so that probe/remove cannot split a panel command sequence.
 */
static DEFINE_MUTEX(spi_tx_mutex);
static DEFINE_MUTEX(buf_mutex);
static struct lcd_spi *panel;

void lcd_spi_lock(void)
{
	mutex_lock(&spi_tx_mutex);
}

void lcd_spi_unlock(void)
{
	mutex_unlock(&spi_tx_mutex);
}

static int lcd_spi_transfer(struct lcd_spi *lcd, bool data, const void *buf,
			    size_t len, u8 bits)
{
	struct spi_transfer xfer = {
		.tx_buf = buf,
		.len = len,
		.speed_hz = lcd->spi->max_speed_hz,
		.bits_per_word = bits,
	};
	int ret;

	lockdep_assert_held(&spi_tx_mutex);
	gpio_set_value_cansleep(lcd->wrx, data);
	ret = spi_sync_transfer(lcd->spi, &xfer, 1);
	if (ret)
		dev_err_ratelimited(&lcd->spi->dev, "SPI transfer failed: %d\n",
				    ret);
	return ret;
}

static int lcd_spi_byte(bool data, u8 value)
{
	lockdep_assert_held(&spi_tx_mutex);
	if (!panel)
		return -ENODEV;
	*panel->command = value;
	return lcd_spi_transfer(panel, data, panel->command, 1, 8);
}

void mt_lcd_spi_write_com(unsigned int cmd)
{
	lcd_spi_byte(false, cmd);
}

void mt_lcd_spi_write_data(unsigned int data)
{
	lcd_spi_byte(true, data);
}

static int mt_lcd_spi_write_reg(u8 cmd, unsigned int start, unsigned int n)
{
	unsigned int end = start + n - 1;
	u8 *buf;
	int ret;

	ret = lcd_spi_byte(false, cmd);
	if (ret)
		return ret;
	buf = panel->command;
	buf[0] = start >> 8;
	buf[1] = start;
	buf[2] = end >> 8;
	buf[3] = end;
	return lcd_spi_transfer(panel, true, buf, 4, 8);
}

void spi_lcm_update(unsigned int x, unsigned int y,
		    unsigned int width, unsigned int height)
{
	if (!width || !height || x >= LCD_SPI_WIDTH || y >= LCD_SPI_HEIGHT ||
	    width > LCD_SPI_WIDTH - x || height > LCD_SPI_HEIGHT - y)
		return;
	if (mt_lcd_spi_write_reg(0x2a, x, width) ||
	    mt_lcd_spi_write_reg(0x2b, y, height))
		return;
	mt_lcd_spi_write_com(0x2c);
}

/* Pitch is in pixels. Only visible pixels enter the packed frame. */
int spi_display_kickoff(const void *src, unsigned int pitch, size_t bytes,
			unsigned int fmt)
{
	const u8 *row = src;
	unsigned int cpp, x, y;
	u16 *out;

	BUILD_BUG_ON(DISP_FORMAT_RGB565 != 0x102);
	if (fmt == DISP_FORMAT_RGB565)
		cpp = 2;
	else if (fmt == DISP_FORMAT_RGBX8888 || fmt == DISP_FORMAT_BGRA8888)
		cpp = 4;
	else
		return -EINVAL;
	if (!src || !IS_ALIGNED((unsigned long)src, cpp) ||
	    pitch < LCD_SPI_WIDTH || pitch > SIZE_MAX / LCD_SPI_HEIGHT / cpp ||
	    bytes != pitch * (size_t)LCD_SPI_HEIGHT * cpp)
		return -EINVAL;

	mutex_lock(&buf_mutex);
	if (!panel) {
		mutex_unlock(&buf_mutex);
		return -ENODEV;
	}
	out = panel->pending;
	for (y = 0; y < LCD_SPI_HEIGHT; y++, row += pitch * cpp) {
		const u32 *pixels = (const u32 *)row;

		if (cpp == 2) {
			memcpy(out, row, LCD_SPI_WIDTH * 2);
			out += LCD_SPI_WIDTH;
			continue;
		}
		/* The recorded conversion takes red from the low byte. */
		for (x = 0; x < LCD_SPI_WIDTH; x++) {
			u32 p = pixels[x];

			*out++ = ((p & 0xf8) << 8) | ((p >> 5) & 0x7e0) |
				 ((p >> 19) & 0x1f);
		}
	}
	WRITE_ONCE(panel->ready, true);
	wake_up_interruptible(&panel->waitq);
	mutex_unlock(&buf_mutex);
	return 0;
}

static irqreturn_t spi_panel_te_handler(int irq, void *arg)
{
	struct lcd_spi *lcd = arg;

	complete(&lcd->te_done);
	return IRQ_HANDLED;
}

static void spi_send_data(struct lcd_spi *lcd)
{
	unsigned int i;

	for (i = 0; i < FRAME_PIXELS; ++i)
		lcd->wire[i] = swab16(lcd->wire[i]);
	lcd_spi_lock();
	if (panel == lcd)
		lcd_spi_transfer(lcd, true, lcd->wire, FRAME_BYTES, 16);
	lcd_spi_unlock();
}

static int spi_display_thread(void *arg)
{
	struct lcd_spi *lcd = arg;
	struct sched_param param = { .sched_priority = 94 };
	bool te_enabled = false;

	if (sched_setscheduler(current, SCHED_FIFO, &param))
		dev_warn(&lcd->spi->dev, "could not set FIFO priority\n");
	for (;;) {
		wait_event_interruptible(lcd->waitq,
			READ_ONCE(lcd->ready) || kthread_should_stop());
		if (kthread_should_stop())
			break;
		if (!te_enabled) {
			enable_irq(lcd->te_irq);
			te_enabled = true;
			udelay(READ_ONCE(lcd->kickoff_delay));
		}
		reinit_completion(&lcd->te_done);
		if (!wait_for_completion_timeout(&lcd->te_done, TE_TIMEOUT))
			dev_warn_ratelimited(&lcd->spi->dev, "TE timeout\n");
		if (kthread_should_stop())
			break;
		/* Coalesce pans up to TE. Never byte-swap the pending copy. */
		mutex_lock(&buf_mutex);
		memcpy(lcd->wire, lcd->pending, FRAME_BYTES);
		WRITE_ONCE(lcd->ready, false);
		mutex_unlock(&buf_mutex);
		spi_send_data(lcd);
	}
	return 0;
}

static ssize_t kickoff_delay_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct lcd_spi *lcd = dev_get_drvdata(dev);

	/* Retain the vendor label. The actual delay uses microseconds. */
	return scnprintf(buf, PAGE_SIZE, "kick off delay (%d) ms\n",
			 READ_ONCE(lcd->kickoff_delay));
}

static ssize_t kickoff_delay_store(struct device *dev,
				   struct device_attribute *attr,
				   const char *buf, size_t count)
{
	struct lcd_spi *lcd = dev_get_drvdata(dev);
	unsigned int delay;
	int ret = kstrtouint(buf, 10, &delay);

	if (ret)
		return ret;
	if (delay > 2000)
		return -ERANGE;
	WRITE_ONCE(lcd->kickoff_delay, delay);
	return count;
}

static DEVICE_ATTR(kickoff_delay, 0664, kickoff_delay_show, kickoff_delay_store);

static int mt_lcd_spi_gpio_init(struct lcd_spi *lcd)
{
	struct device *dev = &lcd->spi->dev;
	struct device_node *te;
	int ret;

	lcd->wrx = of_get_named_gpio(dev->of_node, "lcm-wrx-gpio", 0);
	if (lcd->wrx < 0)
		return lcd->wrx;
	ret = devm_gpio_request_one(dev, lcd->wrx, GPIOF_OUT_INIT_HIGH,
				    "lcm-wrx-gpio");
	if (ret)
		return ret;
	/* The space after the comma is part of the vendor binding. */
	te = of_find_compatible_node(NULL, NULL, "mediatek, DSI_TE-eint");
	if (!te)
		return -ENODEV;
	lcd->te_irq = of_irq_get(te, 0);
	of_node_put(te);
	if (lcd->te_irq <= 0)
		return lcd->te_irq ?: -EINVAL;
	ret = devm_request_irq(dev, lcd->te_irq, spi_panel_te_handler,
			       IRQF_TRIGGER_RISING, "lcd_spi", lcd);
	if (!ret)
		disable_irq(lcd->te_irq);
	return ret;
}

static int lcm_spi_panel_probe(struct spi_device *spi)
{
	struct device *dev = &spi->dev;
	struct device_node *np = dev->of_node;
	struct pinctrl *pins;
	struct lcd_spi *lcd;
	u32 width, height, bpp;
	int ret;

	if (!np)
		return -ENOTSUPP;
	if (of_property_read_u32(np, "lcm-width", &width) ||
	    of_property_read_u32(np, "lcm-height", &height) ||
	    of_property_read_u32(np, "lcm-bpp", &bpp) ||
	    width != LCD_SPI_WIDTH || height != LCD_SPI_HEIGHT || bpp != 16)
		return -EINVAL;
	pins = devm_pinctrl_get_select(dev, "state_spi_all");
	if (IS_ERR(pins))
		return PTR_ERR(pins);

	lcd = devm_kzalloc(dev, sizeof(*lcd), GFP_KERNEL);
	if (!lcd)
		return -ENOMEM;
	lcd->spi = spi;
	lcd->kickoff_delay = 100;
	init_waitqueue_head(&lcd->waitq);
	init_completion(&lcd->te_done);
	lcd->pending = devm_kmalloc(dev, FRAME_BYTES + 63, GFP_KERNEL);
	lcd->wire = devm_kmalloc(dev, FRAME_BYTES + 63, GFP_KERNEL);
	lcd->command = devm_kmalloc(dev, 4, GFP_KERNEL);
	if (!lcd->pending || !lcd->wire || !lcd->command)
		return -ENOMEM;
	lcd->pending = PTR_ALIGN(lcd->pending, 64);
	lcd->wire = PTR_ALIGN(lcd->wire, 64);

	/* The board may specify a lower ceiling than the transport. */
	spi->max_speed_hz = min_t(u32, spi->max_speed_hz, LCD_SPI_HZ);
	spi->bits_per_word = 8;
	spi->mode = SPI_MODE_0;
	ret = spi_setup(spi);
	if (ret)
		return ret;
	ret = mt_lcd_spi_gpio_init(lcd);
	if (ret)
		return ret;
	spi_set_drvdata(spi, lcd);
	ret = device_create_file(dev, &dev_attr_kickoff_delay);
	if (ret)
		return ret;

	lcd_spi_lock();
	if (panel) {
		ret = -EBUSY;
		goto err_unlock;
	}
	lcd->thread = kthread_run(spi_display_thread, lcd, "spi_display_thread");
	if (IS_ERR(lcd->thread)) {
		ret = PTR_ERR(lcd->thread);
		goto err_unlock;
	}
	mutex_lock(&buf_mutex);
	panel = lcd;
	mutex_unlock(&buf_mutex);
	lcd_spi_unlock();
	return 0;

err_unlock:
	lcd_spi_unlock();
	device_remove_file(dev, &dev_attr_kickoff_delay);
	return ret;
}

static int lcm_spi_panel_remove(struct spi_device *spi)
{
	struct lcd_spi *lcd = spi_get_drvdata(spi);

	device_remove_file(&spi->dev, &dev_attr_kickoff_delay);
	lcd_spi_lock();
	mutex_lock(&buf_mutex);
	panel = NULL;
	mutex_unlock(&buf_mutex);
	lcd_spi_unlock();
	kthread_stop(lcd->thread);
	return 0;
}

static const struct spi_device_id lcd_spi_ids[] = {
	{ "lcd_spi", 0 },
	{ }
};
MODULE_DEVICE_TABLE(spi, lcd_spi_ids);

static const struct of_device_id lcd_spi_of_match[] = {
	{ .compatible = "mediatek,lcd-spi-display" },
	{ }
};
MODULE_DEVICE_TABLE(of, lcd_spi_of_match);

static struct spi_driver lcd_spi_driver = {
	.driver = {
		.name = "lcd_spi",
		.of_match_table = lcd_spi_of_match,
	},
	.id_table = lcd_spi_ids,
	.probe = lcm_spi_panel_probe,
	.remove = lcm_spi_panel_remove,
};

static int __init lcm_spi_display_init(void)
{
	return spi_register_driver(&lcd_spi_driver);
}
subsys_initcall(lcm_spi_display_init);

MODULE_LICENSE("GPL");
