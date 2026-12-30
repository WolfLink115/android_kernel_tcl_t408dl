// SPDX-License-Identifier: GPL-2.0
/* SI-EN SN7326 keypad on the TCL T408DL. */
#include <linux/delay.h>
#include <linux/gpio.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/module.h>
#include <linux/of_gpio.h>
#include <linux/pinctrl/consumer.h>
#include <linux/pm_wakeirq.h>

#include "sn7326-decode.h"

#define SN7326_REG_CONFIG	0x08
#define SN7326_REG_STATUS	0x10
#define SN7326_CONFIG		0x1c
#define SN7326_DRAIN_LIMIT	128
#define SN7326_KEYMAP		"sn7326,keymap-value"

struct sn7326 {
	struct i2c_client *client;
	struct input_dev *input;
	unsigned int keycodes[SN7326_KEY_COUNT];
};

static irqreturn_t sn7326_irq(int irq, void *data)
{
	struct sn7326 *keypad = data;
	struct i2c_client *client = keypad->client;
	unsigned int scan, code;
	int status, i;

	for (i = 0; i < SN7326_DRAIN_LIMIT; i++) {
		status = i2c_smbus_read_byte_data(client, SN7326_REG_STATUS);
		if (status < 0) {
			dev_err_ratelimited(&client->dev, "key status read failed: %d\n",
					    status);
			return IRQ_HANDLED;
		}

		scan = sn7326_event_scan(status);
		code = keypad->keycodes[scan];
		if (code != KEY_RESERVED) {
			input_event(keypad->input, EV_MSC, MSC_SCAN, scan);
			input_report_key(keypad->input, code,
					 sn7326_event_pressed(status));
			input_sync(keypad->input);
		}
		if (!sn7326_event_more(status))
			return IRQ_HANDLED;
	}

	dev_warn_ratelimited(&client->dev, "key status drain limit reached\n");
	return IRQ_HANDLED;
}

static int sn7326_read_keymap(struct device *dev, struct sn7326 *keypad)
{
	u32 cells[SN7326_KEY_COUNT];
	int count, i, ret;

	count = of_property_count_u32_elems(dev->of_node, SN7326_KEYMAP);
	if (count <= 0 || count > ARRAY_SIZE(cells))
		return -EINVAL;

	ret = of_property_read_u32_array(dev->of_node, SN7326_KEYMAP, cells,
					 count);
	if (ret)
		return ret;

	for (i = 0; i < count; i++) {
		unsigned int scan = sn7326_map_scan(cells[i]);
		unsigned int code = sn7326_map_code(cells[i]);

		if (cells[i] & ~0x77fff || code == KEY_RESERVED ||
		    code > KEY_MAX || keypad->keycodes[scan] != KEY_RESERVED)
			return -EINVAL;

		keypad->keycodes[scan] = code;
		input_set_capability(keypad->input, EV_KEY, code);
	}

	return 0;
}

static int sn7326_init_chip(struct i2c_client *client)
{
	int ret;

	/* Stock distinguishes the SN7326 from SN7325 with these accesses. */
	ret = i2c_smbus_write_byte_data(client, 0x04, 0xc0);
	if (ret < 0)
		return ret;
	ret = i2c_smbus_write_byte_data(client, 0x02, 0xc0);
	if (ret < 0)
		return ret;
	ret = i2c_smbus_read_byte_data(client, 0x00);
	if (ret < 0)
		return ret;
	if (ret <= 0xc0)
		return -ENODEV;

	ret = i2c_smbus_read_byte_data(client, SN7326_REG_STATUS);
	if (ret < 0)
		return ret;

	return i2c_smbus_write_byte_data(client, SN7326_REG_CONFIG,
					 SN7326_CONFIG);
}

static int sn7326_probe(struct i2c_client *client,
			const struct i2c_device_id *id)
{
	struct device *dev = &client->dev;
	struct sn7326 *keypad;
	struct input_dev *input;
	struct pinctrl *pins;
	int reset, ret;

	if (!dev->of_node || client->irq <= 0)
		return -ENODEV;
	if (!i2c_check_functionality(client->adapter, I2C_FUNC_SMBUS_BYTE_DATA))
		return -EOPNOTSUPP;

	keypad = devm_kzalloc(dev, sizeof(*keypad), GFP_KERNEL);
	if (!keypad)
		return -ENOMEM;
	input = devm_input_allocate_device(dev);
	if (!input)
		return -ENOMEM;

	keypad->client = client;
	keypad->input = input;
	input->name = client->name;
	input->id.bustype = BUS_I2C;
	input->id.product = 2;
	input->id.version = 0x10;
	input->keycode = keypad->keycodes;
	input->keycodesize = sizeof(keypad->keycodes[0]);
	input->keycodemax = ARRAY_SIZE(keypad->keycodes);
	input_set_capability(input, EV_MSC, MSC_SCAN);

	ret = sn7326_read_keymap(dev, keypad);
	if (ret)
		return ret;

	pins = devm_pinctrl_get_select(dev, "state_i2c_all");
	if (IS_ERR(pins))
		return PTR_ERR(pins);

	reset = of_get_named_gpio(dev->of_node, "sn,rest-gpio", 0);
	if (reset < 0)
		return reset;
	ret = devm_gpio_request_one(dev, reset, GPIOF_OUT_INIT_HIGH,
				    "sn7326-reset");
	if (ret)
		return ret;

	msleep(10);
	gpio_set_value_cansleep(reset, 0);
	msleep(40);
	gpio_set_value_cansleep(reset, 1);
	msleep(10);

	ret = sn7326_init_chip(client);
	if (ret) {
		dev_err(dev, "SN7326 detection or setup failed: %d\n", ret);
		return ret;
	}

	ret = input_register_device(input);
	if (ret)
		return ret;

	ret = devm_request_threaded_irq(dev, client->irq, NULL, sn7326_irq,
					IRQF_TRIGGER_LOW | IRQF_ONESHOT,
					client->name, keypad);
	if (ret)
		return ret;

	ret = device_init_wakeup(dev, true);
	if (ret)
		return ret;
	ret = dev_pm_set_wake_irq(dev, client->irq);
	if (ret) {
		device_init_wakeup(dev, false);
		return ret;
	}

	dev_info(dev, "identified SN7326 (0x7326), IRQ %d\n", client->irq);
	return 0;
}

static int sn7326_remove(struct i2c_client *client)
{
	dev_pm_clear_wake_irq(&client->dev);
	device_init_wakeup(&client->dev, false);
	return 0;
}

static const struct of_device_id sn7326_of_match[] = {
	{ .compatible = "sn7326,matrix-keypad" },
	{ }
};
MODULE_DEVICE_TABLE(of, sn7326_of_match);

static const struct i2c_device_id sn7326_ids[] = {
	{ "sn7326", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, sn7326_ids);

static struct i2c_driver sn7326_driver = {
	.driver = {
		.name = "sn7326",
		.of_match_table = sn7326_of_match,
	},
	.probe = sn7326_probe,
	.remove = sn7326_remove,
	.id_table = sn7326_ids,
};
module_i2c_driver(sn7326_driver);

MODULE_DESCRIPTION("SI-EN SN7326 keypad for TCL T408DL");
MODULE_LICENSE("GPL");
