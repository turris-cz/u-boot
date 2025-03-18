// SPDX-License-Identifier: GPL-2.0+
/*
 * Copyright (C) 2024 Marek Behún <kabel@kernel.org>
 */

#include <common.h>
#include <dm.h>
#include <linux/delay.h>
#include <misc.h>
#include <spi.h>

DECLARE_GLOBAL_DATA_PTR;

struct ws2812b_priv {
	struct spi_slave *spi;
	unsigned int num_leds;
	u8 buf[24 * 4 + 150];
};

static int ws2812b_send(struct ws2812b_priv *priv)
{
	int err;

	err = spi_claim_bus(priv->spi);
	if (err)
		return err;

	err = spi_xfer(priv->spi, 8 * (24 * priv->num_leds), &priv->buf[0],
		       NULL, SPI_XFER_BEGIN | SPI_XFER_END);
	if (err)
		goto release;

release:
	spi_release_bus(priv->spi);

	return err;
}

static void ws2812b_chan2buf(u8 *dst, u8 chan)
{
	for (int i = 7; i >= 0; --i)
		*dst++ = ((chan >> i) & 1) ? 0xf8 : 0xc0;
}

static void ws2812b_color2buf(u8 *dst, u8 r, u8 g, u8 b)
{
	ws2812b_chan2buf(&dst[0], g);
	ws2812b_chan2buf(&dst[8], r);
	ws2812b_chan2buf(&dst[16], b);
}

static int _ws2812b_set_color(struct ws2812b_priv *priv, int led, u8 r, u8 g, u8 b)
{
	if (led < 0) {
		for (int i = 0; i < priv->num_leds; ++i)
			ws2812b_color2buf(&priv->buf[24 * i], r, g, b);
	} else {
		if (led >= priv->num_leds)
			return -ENODEV;

		ws2812b_color2buf(&priv->buf[24 * led], r, g, b);
	}

	return 0;
}

static int ws2812b_set_color(struct udevice *dev, int led, u8 r, u8 g, u8 b)
{
	struct ws2812b_priv *priv = dev_get_priv(dev);
	int err;

	err = _ws2812b_set_color(priv, led, r, g, b);
	if (err)
		return err;

	return ws2812b_send(priv);
}

static void ws2812b_init_effect(struct udevice *dev, u8 full)
{
	struct ws2812b_priv *priv = dev_get_priv(dev);

	_ws2812b_set_color(priv, -1, 0, 0, 0);
	_ws2812b_set_color(priv, 3, 0, full, 0);
	ws2812b_send(priv);
	mdelay(100);
	_ws2812b_set_color(priv, 3, 0, 0, 0);
	_ws2812b_set_color(priv, 2, full, 0, 0);
	ws2812b_send(priv);
	mdelay(100);
	_ws2812b_set_color(priv, 2, 0, 0, 0);
	_ws2812b_set_color(priv, 1, 0, full, 0);
	ws2812b_send(priv);
	mdelay(100);
	_ws2812b_set_color(priv, 1, 0, 0, 0);
	_ws2812b_set_color(priv, 0, 0, 0, full);
	ws2812b_send(priv);
	mdelay(100);
	_ws2812b_set_color(priv, 0, 0, 0, 0);
	_ws2812b_set_color(priv, 1, 0, full, 0);
	ws2812b_send(priv);
	mdelay(100);
	_ws2812b_set_color(priv, 1, 0, 0, 0);
	_ws2812b_set_color(priv, 2, full, 0, 0);
	ws2812b_send(priv);
	mdelay(100);
	_ws2812b_set_color(priv, 2, 0, 0, 0);
	_ws2812b_set_color(priv, 3, 0, full, 0);
	ws2812b_send(priv);
	mdelay(100);
	_ws2812b_set_color(priv, -1, full, full, full);
	ws2812b_send(priv);
	mdelay(500);
	_ws2812b_set_color(priv, -1, 0, 0, 0);
	_ws2812b_set_color(priv, 3, 0, full, 0);
	ws2812b_send(priv);
}

#include <command.h>
#include <console.h>

static void do_led_test(struct udevice *dev)
{
	struct ws2812b_priv *priv = dev_get_priv(dev);
	int prev, cur;

	spi_claim_bus(priv->spi);

	memset(&priv->buf[24 * priv->num_leds], sizeof(priv->buf), 0);

	_ws2812b_set_color(priv, -1, 0xff, 0, 0);

	spi_xfer(priv->spi, 8 * sizeof(priv->buf), &priv->buf[0],
		 NULL, SPI_XFER_BEGIN);

	prev = priv->num_leds - 1;
	cur = 0;
	while (!ctrlc()) {
		_ws2812b_set_color(priv, prev, 0xff, 0, 0);
		_ws2812b_set_color(priv, cur, 0, 0xff, 0xff);
		prev = cur;
		if (++cur == priv->num_leds)
			cur = 0;

		spi_xfer(priv->spi, 8 * sizeof(priv->buf), &priv->buf[0], NULL, 0);
	}

	spi_xfer(priv->spi, 8 * sizeof(priv->buf), &priv->buf[0],
		 NULL, SPI_XFER_END);

	spi_release_bus(priv->spi);
}

static struct udevice *ws_dev;

static int do_led(struct cmd_tbl *cmdtp, int flag, int argc, char * const argv[])
{
	struct udevice *dev = ws_dev;

	if (argc < 2)
		return CMD_RET_USAGE;

	if (argv[1][0] == 'i') {
		u8 full = 0x20;

		if (argc >= 3) {
			ulong  val;

			if (strict_strtoul(argv[2], 10, &val) < 0 || val > 255)
				return CMD_RET_USAGE;

			full = val;
		}

		ws2812b_init_effect(dev, full);
	} else if (argv[1][0] == 's') {
		int led = -1, err;
		ulong color;
		u8 r, g, b;

		if (argc < 3)
			return CMD_RET_USAGE;

		if (argc >= 4) {
			ulong val;

			if (strict_strtoul(argv[2], 10, &val) < 0 || val >= 4)
				return CMD_RET_USAGE;

			led = val;
			argc--;
			argv++;
		}

		if (strict_strtoul(argv[2], 16, &color) < 0)
			return CMD_RET_USAGE;

		r = (color >> 16) & 0xff;
		g = (color >> 8) & 0xff;
		b = color & 0xff;

		err = ws2812b_set_color(dev, led, r, g, b);
		if (err) {
			printf("error: %d\n", err);
			return CMD_RET_FAILURE;
		}
	} else if (argv[1][0] == 't') {
		do_led_test(dev);
	} else {
		return CMD_RET_USAGE;
	}

	return CMD_RET_SUCCESS;
}
U_BOOT_CMD(led, 6, 0, do_led, "Turris Omnia NG LED strip commands",
	"init [full-brightness] - init effect\n"
	"led set [led] <color>  - set color\n"
	"led test               - test SPI bus"
);

static int ws2812b_ofdata_to_platdata(struct udevice *dev)
{
	struct ws2812b_priv *priv = dev_get_priv(dev);

	priv->spi = dev_get_parent_priv(dev);
	priv->num_leds = dev_read_u32_default(dev, "num-leds", 1);

	return 0;
}

static int ws2812b_probe(struct udevice *dev)
{
	ws_dev = dev;

	ws2812b_init_effect(dev, 0x20);

	return 0;
}

static const struct udevice_id ws2812b_ids[] = {
	{ .compatible = "ws2812b" },
	{ }
};

U_BOOT_DRIVER(ws2812b) = {
	.name = "ws2812b",
	.id = UCLASS_MISC,
	.of_match = ws2812b_ids,
	.of_to_plat = ws2812b_ofdata_to_platdata,
	.probe = ws2812b_probe,
	.priv_auto = sizeof(struct ws2812b_priv),
};
