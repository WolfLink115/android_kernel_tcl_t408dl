// SPDX-License-Identifier: GPL-2.0
/* Manual lighting for the two LED groups on the TCL Gflip6_TF. */
#include <linux/bitops.h>
#include <linux/delay.h>
#include <linux/i2c.h>
#include <linux/leds.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/regulator/consumer.h>
#include <linux/slab.h>

#define AW2027_ID		0x00
#define AW2027_GCR		0x01
#define AW2027_IMAX		0x04
#define AW2027_LCTR		0x30
#define AW2027_LCFG(ch)		(0x31 + (ch))
#define AW2027_PWM(ch)		(0x34 + (ch))
#define AW2027_CHIP_ID		0x09
#define AW2027_ENABLED		BIT(0)
#define AW2027_STANDBY		BIT(1)
#define AW2027_RUN		(AW2027_STANDBY | AW2027_ENABLED)
#define AW2027_CHANNELS		3
#define AW2027_CHANNEL_MASK	GENMASK(2, 0)
#define AW2027_ATTEMPTS		5
#define AW2027_VDD_MIN_UV	2600000
#define AW2027_VDD_MAX_UV	3300000

struct aw2027;

struct aw2027_led {
	struct led_classdev cdev;
	struct aw2027 *chip;
	u32 mask;
	u32 imax;
	u32 current_fields;
};

struct aw2027 {
	struct i2c_client *client;
	struct regulator *vdd;
	struct mutex lock;
	struct aw2027_led leds[2];
	bool stopping;
};

static int aw2027_read(struct aw2027 *chip, u8 reg)
{
	int attempt, ret;

	for (attempt = 0; attempt < AW2027_ATTEMPTS; attempt++) {
		ret = i2c_smbus_read_byte_data(chip->client, reg);
		if (ret >= 0)
			break;
	}
	return ret;
}

static int aw2027_write(struct aw2027 *chip, u8 reg, u8 value)
{
	int attempt, ret;

	for (attempt = 0; attempt < AW2027_ATTEMPTS; attempt++) {
		ret = i2c_smbus_write_byte_data(chip->client, reg, value);
		if (!ret)
			break;
	}
	return ret;
}

/* The two LED groups share one current limit. Never exceed either active
 * group's DT limit, including when a second group is enabled.
 */
static int aw2027_limit(struct aw2027 *chip, u8 active)
{
	u8 imax = 3;
	int i;

	for (i = 0; i < ARRAY_SIZE(chip->leds); i++)
		if (active & chip->leds[i].mask)
			imax = min_t(u8, imax, chip->leds[i].imax);
	return aw2027_write(chip, AW2027_IMAX, imax);
}

static int aw2027_set_locked(struct aw2027_led *led, u8 value)
{
	struct aw2027 *chip = led->chip;
	int active, gcr, ret, ch;

	active = aw2027_read(chip, AW2027_LCTR);
	if (active < 0)
		return active;

	if (!value) {
		active &= ~led->mask;
		ret = aw2027_write(chip, AW2027_LCTR, active);
		if (ret)
			return ret;
		if (!(active & AW2027_CHANNEL_MASK))
			return aw2027_write(chip, AW2027_GCR, AW2027_STANDBY);
		return aw2027_limit(chip, active);
	}

	gcr = aw2027_read(chip, AW2027_GCR);
	if (gcr < 0)
		return gcr;
	if (!(gcr & AW2027_ENABLED)) {
		ret = aw2027_write(chip, AW2027_GCR, AW2027_RUN);
		if (ret)
			return ret;
		msleep(2);
	}

	active |= led->mask;
	ret = aw2027_limit(chip, active);
	if (ret)
		return ret;
	for (ch = 0; ch < AW2027_CHANNELS; ch++) {
		if (!(led->mask & BIT(ch)))
			continue;
		ret = aw2027_write(chip, AW2027_LCFG(ch),
				   (led->current_fields >> (4 * ch)) & 0xf);
		if (ret)
			return ret;
		ret = aw2027_write(chip, AW2027_PWM(ch), value);
		if (ret)
			return ret;
	}
	return aw2027_write(chip, AW2027_LCTR, active);
}

static int aw2027_set(struct led_classdev *cdev, enum led_brightness value)
{
	struct aw2027_led *led = container_of(cdev, struct aw2027_led, cdev);
	struct aw2027 *chip = led->chip;
	int ret;

	mutex_lock(&chip->lock);
	ret = chip->stopping ? -ESHUTDOWN :
	      aw2027_set_locked(led, min_t(u32, value, cdev->max_brightness));
	mutex_unlock(&chip->lock);
	if (ret && ret != -ESHUTDOWN)
		dev_err_ratelimited(&chip->client->dev, "brightness update failed: %d\n", ret);
	return ret;
}

static void aw2027_off(void *data)
{
	struct aw2027 *chip = data;
	int clear, standby;

	mutex_lock(&chip->lock);
	chip->stopping = true;
	clear = aw2027_write(chip, AW2027_LCTR, 0);
	standby = aw2027_write(chip, AW2027_GCR, AW2027_STANDBY);
	mutex_unlock(&chip->lock);
	if (clear || standby)
		dev_warn(&chip->client->dev, "lighting shutdown failed: %d/%d\n",
			 clear, standby);
}

static void aw2027_disable_supply(void *data)
{
	regulator_disable(data);
}

static int aw2027_enable_supply(struct aw2027 *chip)
{
	struct device *dev = &chip->client->dev;
	int ret;

	chip->vdd = devm_regulator_get_optional(dev, "vdd");
	if (IS_ERR(chip->vdd))
		return PTR_ERR(chip->vdd) == -ENODEV ? 0 : PTR_ERR(chip->vdd);

	if (regulator_count_voltages(chip->vdd) > 0) {
		ret = regulator_set_voltage(chip->vdd, AW2027_VDD_MIN_UV,
					    AW2027_VDD_MAX_UV);
		if (ret)
			return ret;
	}
	ret = regulator_enable(chip->vdd);
	if (ret)
		return ret;
	return devm_add_action_or_reset(dev, aw2027_disable_supply, chip->vdd);
}

static int aw2027_parse_led(struct aw2027 *chip, struct device_node *node)
{
	struct aw2027_led *led;
	const char *name;
	u32 mask, max;
	int index;

	if (of_property_read_string(node, "aw2027,name", &name) ||
	    of_property_read_u32(node, "aw2027,id", &mask))
		return -EINVAL;
	if (mask == 3 && !strcmp(name, "button-backlight"))
		index = 0;
	else if (mask == 4 && !strcmp(name, "subbacklight"))
		index = 1;
	else
		return -EINVAL;

	led = &chip->leds[index];
	if (led->mask || of_property_read_u32(node, "aw2027,imax", &led->imax) ||
	    of_property_read_u32(node, "aw2027,led-current", &led->current_fields) ||
	    of_property_read_u32(node, "aw2027,max-brightness", &max) ||
	    led->imax > 3 || led->current_fields > 0xfff || !max || max > 255)
		return -EINVAL;

	led->chip = chip;
	led->mask = mask;
	led->cdev.name = name;
	led->cdev.max_brightness = max;
	led->cdev.brightness_set_blocking = aw2027_set;
	return 0;
}

static int aw2027_probe(struct i2c_client *client, const struct i2c_device_id *id)
{
	struct device *dev = &client->dev;
	struct device_node *node;
	struct aw2027 *chip;
	int i, ret;

	if (client->addr != 0x64 || !dev->of_node ||
	    !i2c_check_functionality(client->adapter, I2C_FUNC_SMBUS_BYTE_DATA))
		return -ENODEV;

	chip = devm_kzalloc(dev, sizeof(*chip), GFP_KERNEL);
	if (!chip)
		return -ENOMEM;
	chip->client = client;
	mutex_init(&chip->lock);
	for_each_available_child_of_node(dev->of_node, node) {
		ret = aw2027_parse_led(chip, node);
		if (ret) {
			of_node_put(node);
			return ret;
		}
	}
	if (!chip->leds[0].mask || !chip->leds[1].mask)
		return -EINVAL;

	ret = aw2027_enable_supply(chip);
	if (ret)
		return ret;
	msleep(10);

	ret = aw2027_read(chip, AW2027_ID);
	if (ret < 0)
		return ret;
	if (ret != AW2027_CHIP_ID) {
		dev_err(dev, "unexpected chip ID 0x%02x\n", ret);
		return -ENODEV;
	}
	i2c_set_clientdata(client, chip);
	ret = devm_add_action_or_reset(dev, aw2027_off, chip);
	if (ret)
		return ret;

	ret = aw2027_write(chip, AW2027_LCTR, 0);
	if (ret)
		return ret;
	ret = aw2027_write(chip, AW2027_GCR, AW2027_STANDBY);
	if (ret)
		return ret;

	for (i = 0; i < ARRAY_SIZE(chip->leds); i++) {
		ret = devm_led_classdev_register(dev, &chip->leds[i].cdev);
		if (ret)
			return ret;
	}
	dev_info(dev, "AW2027 chip ID 0x09, two lighting groups registered off\n");
	return 0;
}

static void aw2027_shutdown(struct i2c_client *client)
{
	aw2027_off(i2c_get_clientdata(client));
}

static const struct of_device_id aw2027_of_match[] = {
	{ .compatible = "awinic,aw2027_led" },
	{ }
};
MODULE_DEVICE_TABLE(of, aw2027_of_match);

static const struct i2c_device_id aw2027_ids[] = {
	{ "aw2027_led", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, aw2027_ids);

static struct i2c_driver aw2027_driver = {
	.driver = {
		.name = "aw2027_led",
		.of_match_table = aw2027_of_match,
	},
	.probe = aw2027_probe,
	.shutdown = aw2027_shutdown,
	.id_table = aw2027_ids,
};
module_i2c_driver(aw2027_driver);

MODULE_DESCRIPTION("TCL Gflip6_TF AW2027 board lighting");
MODULE_LICENSE("GPL");
