// SPDX-License-Identifier: GPL-2.0+
/*
 * Copyright (C) 2024 Marek Behún <kabel@kernel.org>
 */

#include <common.h>
#include <asm/gpio.h>
#include <asm/unaligned.h>
#include <dm.h>
#include <linux/delay.h>
#include <misc.h>
#include <spi.h>

DECLARE_GLOBAL_DATA_PTR;

struct st7789_priv {
	struct spi_slave *spi;
	struct gpio_desc backlight;
	struct gpio_desc dc;
	struct gpio_desc reset;
	struct gpio_desc te;
};

static int st7789_send_cmd(struct udevice *dev, u8 cmd, const void *data, size_t len)
{
	struct st7789_priv *priv = dev_get_priv(dev);
	int err;

	err = spi_claim_bus(priv->spi);
	if (err)
		return err;

	err = dm_gpio_set_value(&priv->dc, 0);
	if (err < 0)
		goto release;

	err = spi_xfer(priv->spi, 8, &cmd, NULL, SPI_XFER_BEGIN | SPI_XFER_END);
	if (err < 0)
		goto release;

	if (len) {
		err = dm_gpio_set_value(&priv->dc, 1);
		if (err < 0)
			goto release;

		err = spi_xfer(priv->spi, 8 * len, data, NULL, SPI_XFER_BEGIN | SPI_XFER_END);
		if (err < 0)
			goto release;
	}

	err = 0;

release:
	spi_release_bus(priv->spi);

	return err;
}

static int st7789_send_cmd_noarg(struct udevice *dev, u8 cmd)
{
	return st7789_send_cmd(dev, cmd, NULL, 0);
}

static int st7789_send_cmd_u8(struct udevice *dev, u8 cmd, u8 val)
{
	return st7789_send_cmd(dev, cmd, &val, 1);
}

static struct udevice *st_dev;

static int st7789_init_sequence(struct udevice *dev)
{
	static const struct {
		u8 cmd;
		u8 len;
		const u8 data[14];
		u8 delay;
	} init_seq[] = {
#define _ISEQCMD(_c, _l, ...) \
	{ .cmd = (_c), .len = (_l), .data = { __VA_ARGS__ } }
#define _ISEQCMD_DELAY(_c, _d, _l, ...) \
	{ .cmd = (_c), .len = (_l), .data = { __VA_ARGS__ }, .delay = (_d) }
#define _ISEQCMD_NODATA(_c) { .cmd = (_c) }
		_ISEQCMD(0x36, 1, 0x00),
		_ISEQCMD(0x3A, 1, 0x05),
		_ISEQCMD_NODATA(0x34), /* TE disable */
		_ISEQCMD(0xB2, 5, 0x1F, 0x1F, 0x00, 0x33, 0x33),
		_ISEQCMD(0xB7, 1, 0x44),
		_ISEQCMD(0xBB, 1, 0x1D),
		_ISEQCMD(0xC0, 1, 0x2C),
		_ISEQCMD(0xC2, 1, 0x01),
		_ISEQCMD(0xC3, 1, 0x10),
		_ISEQCMD(0xC6, 1, 0x13), /* set FPS to 53 Hz ??? */
		_ISEQCMD_DELAY(0xD0, 5, 1, 0xA7),
		_ISEQCMD(0xD0, 2, 0xA4, 0xA1),
		_ISEQCMD(0xB0, 2, 0x00, 0xD0), /* ram control mode ??? */
		_ISEQCMD(0xD6, 1, 0xA1),
		_ISEQCMD(0xE0, 14, 0xF0, 0x01, 0x06, 0x06, 0x09, 0x14, 0x34, 0x44, 0x4A, 0x3A, 0x14, 0x14, 0x29, 0x2E),
		_ISEQCMD(0xE1, 14, 0xF0, 0x0D, 0x10, 0x0D, 0x0B, 0x15, 0x33, 0x43, 0x4A, 0x2B, 0x17, 0x16, 0x2A, 0x2F),
		_ISEQCMD(0xE4, 3, 0x1D, 0x00, 0x00),
		_ISEQCMD_NODATA(0x21),
		_ISEQCMD_NODATA(0x29),
#undef _ISEQCMD
	};
	int err;

	mdelay(10);

	err = st7789_send_cmd_noarg(dev, 0x11);
	if (err)
		return err;

	mdelay(150);

	for (unsigned int i = 0; i < ARRAY_SIZE(init_seq); ++i) {
		err = st7789_send_cmd(dev, init_seq[i].cmd, init_seq[i].data,
				      init_seq[i].len);
		if (err)
			return err;

		if (init_seq[i].delay)
			mdelay(init_seq[i].delay);
	}

	mdelay(100);

	return 0;
}

static int st7789_set_window(struct udevice *dev, u16 x0, u16 y0, u16 x1, u16 y1)
{
	u8 buf[4];
	int err;

	put_unaligned_be16(x0, &buf[0]);
	put_unaligned_be16(x1, &buf[2]);
	err = st7789_send_cmd(dev, 0x2a, buf, 4);
	if (err)
		return err;

	put_unaligned_be16(y0, &buf[0]);
	put_unaligned_be16(y1, &buf[2]);

	return st7789_send_cmd(dev, 0x2b, buf, 4);
}

static int st7789_draw(struct udevice *dev, const u16 *buf, size_t len)
{
	return st7789_send_cmd(dev, 0x2c, buf, len);
}

static int st7789_draw_window(struct udevice *dev, const u16 *buf, u16 x0, u16 y0, u16 w, u16 h)
{
	int err;

	if (!w)
		w = 240;
	if (!h)
		h = 240;

	err = st7789_set_window(dev, x0, y0, x0 + w - 1, y0 + h - 1);
	if (err)
		return err;

	return st7789_draw(dev, buf, w * h * 2);
}

static u16 color(u8 r, u8 g, u8 b)
{
	return __builtin_bswap16(b | (g << 5) | (r << 11));
}

static u16 gray1024(u16 x)
{
	u8 rb, g;

	rb = (31 * x + 512) >> 10;
	g = (63 * x + 512) >> 10;

	return color(rb, g, rb);
}

static void st7789_draw_turris_logo(struct udevice *dev)
{
	static const struct drawinfo {
		unsigned reset : 1;
		unsigned dir : 1;
		unsigned grow : 1;
		unsigned shrink : 1;
		u8 row_start, row_end, start_pos, start_len;
	} logo[] = {
		{ 1, 0, 0, 0, 20, 56, 73, 106 },
		{ 0, 0, 0, 0, 56, 111, 0, 42 },
		{ 1, 1, 0, 0, 128, 164, 22, 106 },
		{ 0, 1, 0, 0, 164, 220, 106, 42 },
		{ 1, 0, 1, 0, 29, 65, 194, 1 },
		{ 0, 0, 0, 0, 65, 120, 0, 42 },
		{ 1, 1, 0, 0, 120, 175, 143, 0 },
		{ 0, 1, 0, 1, 175, 211, 0, 42 },
	};
	const struct drawinfo *l;
	int i, row, pos, len;
	u16 line[240], acc;

	st7789_send_cmd_u8(dev, 0x36, 0xa0);

	/* fill black */
	memset(line, 0x00, sizeof(line));
	for (row = 0; row < 240; ++row)
		st7789_draw_window(dev, line, 0 + 80, row, 240, 1);

	/* prepare white line */
	memset(line, 0xff, sizeof(line));

	/* draw the logo by parts */
	for (i = 0, l = logo; i < ARRAY_SIZE(logo); ++i, ++l) {
		if (l->reset)
			acc = 0;

		if (l->start_pos)
			pos = l->start_pos;

		if (l->start_len)
			len = l->start_len;

		for (row = l->row_start; row < l->row_end; ++row) {
			u16 c1, c2;

			c1 = gray1024(acc);
			c2 = gray1024(1024 - acc);

			line[0] = l->dir ? c2 : c1;
			line[len] = (l->dir || l->grow) && !l->shrink ? c1 : c2;

			st7789_draw_window(dev, line, pos + 80, row, len + 1, 1);

			line[0] = line[len] = 0xffff;

			/* tan(30°) ~= 591/1024 */
			acc += 591;
			if (acc >= 1024) {
				pos += l->dir ? 1 : -1;
				len += l->grow ? 2 : l->shrink ? -2 : 0;
				acc -= 1024;
			}
		}
	}

	st7789_send_cmd_u8(dev, 0x36, 0x00);
}

static void st7789_gray_background(struct udevice *dev)
{
	uint16_t buf[240];

	for (int i = 0; i < 240; i += 2) {
		buf[i] = 0x4529;
		buf[i + 1] = 0x6621;
	}

	for (int i = 0; i < 240; ++i)
		st7789_draw_window(dev, buf, 80, i, 240, 1);
}

static void st7789_draw_rescue_image(struct udevice *dev)
{
#include "st7789_rescue_image.c"
	st7789_send_cmd_u8(dev, 0x36, 0xa0);
	st7789_gray_background(dev);
	st7789_draw_window(dev, (const u16 *)&rescue_image[0], 101 + 80, 80, 40, 40);
	st7789_draw_window(dev, (const u16 *)&rescue_text[0], 72 + 80, 145, 96, 13);
	st7789_send_cmd_u8(dev, 0x36, 0x00);
}

static void st7789_draw_loading_turrisos_image(struct udevice *dev)
{
#include "st7789_loading_turrisos_image.c"
	st7789_send_cmd_u8(dev, 0x36, 0xa0);
	st7789_gray_background(dev);
	st7789_draw_window(dev, (const u16 *)&loading_turrisos_logo[0], 97 + 80, 80, 39, 40);
	st7789_draw_window(dev, (const u16 *)&loading_turrisos_text[0], 92 + 80, 142, 56, 16);
	st7789_send_cmd_u8(dev, 0x36, 0x00);
}

static u16 *st7789_fill_buffer(u16 *dst, u16 color)
{
	for (unsigned int i = 0; i < 240 * 120; ++i)
		dst[i] = color;

	return dst;
}

#include <malloc.h>
#include <command.h>
#include <console.h>

static void st7789_wait_te(struct udevice *dev)
{
	struct st7789_priv *priv = dev_get_priv(dev);

	while (!dm_gpio_get_value(&priv->te))
		;

	while (dm_gpio_get_value(&priv->te))
		;
}

static void do_dsp_test(struct udevice *dev, uint fps, uint mhz, uint time,
			bool rgb, bool notear)
{
	ulong start, end, now, total, one_frame, total_frames = 0;
	const size_t one_buf_size = 240 * 120 * sizeof(u16);
	bool interrupted = false;
	u16 *buf, *bufs[3];
	uint i = 0, nbufs;
	struct spi_slave *slave = dev_get_parent_priv(dev);
	uint orig_max_hz;

	buf = malloc(3 * one_buf_size);
	if (!buf) {
		printf("could not alloc buffer\n");
		return;
	}

	if (rgb) {
		nbufs = 3;
		bufs[0] = st7789_fill_buffer(&buf[0 * one_buf_size], color(7, 0, 0));
		bufs[1] = st7789_fill_buffer(&buf[1 * one_buf_size], color(0, 15, 0));
		bufs[2] = st7789_fill_buffer(&buf[2 * one_buf_size], color(0, 0, 7));
	} else {
		nbufs = 2;
		bufs[0] = st7789_fill_buffer(&buf[0 * one_buf_size], 0xaaaa);
		bufs[1] = st7789_fill_buffer(&buf[1 * one_buf_size], 0x5555);
	}

	one_frame = DIV_ROUND_CLOSEST(1000000, fps);

	printf("testing display with:\n");
	printf("  %u FPS\n", fps);
	printf("  SPI at %u MHz\n", mhz);
	printf("  for %u seconds\n", time);
	if (rgb)
		printf("  sending alternating dark red, dark green and dark blue\n");
	else
		printf("  sending buffers of 0xAAAA and 0x5555 to maximize SPI radiation\n");

	orig_max_hz = slave->max_hz;
	slave->max_hz = mhz * 1000000;

	if (notear)
		st7789_send_cmd_u8(dev, 0x35, 0x00);

	start = now = timer_get_us();
	end = start + time * 1000000;

	do {
		ulong prev, diff;

		prev = now;

		if (notear)
			st7789_wait_te(dev);
		st7789_draw_window(dev, (const u16 *)bufs[i], 0, 0, 240, 120);
		st7789_draw_window(dev, (const u16 *)bufs[i], 0, 120, 240, 120);
		++i;
		if (i == nbufs)
			i = 0;

		now = timer_get_us();
		diff = now - prev;
		++total_frames;

		if (one_frame > diff) {
			udelay(one_frame - diff);
			now = timer_get_us();
		}

		interrupted = ctrlc();
	} while (now < end && !interrupted);

	end = now;
	total = end - start;

	if (notear)
		st7789_send_cmd_noarg(dev, 0x34);

	slave->max_hz = orig_max_hz;

	if (interrupted)
		printf("interrupted\n");

	printf("total frames sent: %lu, average FPS: %lu.%02lu\n", total_frames,
	       total_frames * 1000000 / total, (total_frames * 100 * 1000000 / total) % 100);


	free(buf);
}

static int do_dsp_on_off_cmd(struct udevice *dev, int argc, char * const argv[],
			     u8 on, u8 off)
{
	u8 cmd;

	if (argc < 3)
		return CMD_RET_USAGE;

	if (!strcmp(argv[2], "on") || !strcmp(argv[2], "1"))
		cmd = on;
	else if (!strcmp(argv[2], "off") || !strcmp(argv[2], "0"))
		cmd = off;
	else
		return CMD_RET_USAGE;

	if (st7789_send_cmd_noarg(dev, cmd) < 0)
		return CMD_RET_FAILURE;

	return CMD_RET_SUCCESS;
}

static int do_dsp(struct cmd_tbl *cmdtp, int flag, int argc, char * const argv[])
{
	struct udevice *dev = st_dev;
	int err;

	if (argc < 2)
		return CMD_RET_USAGE;

	if (!strcmp(argv[1], "TE")) {
		struct st7789_priv *priv = dev_get_priv(dev);
		ulong prev, now, end, diffs[10];
		uint i = 0, vals[10];
		int pval;

		st7789_send_cmd_u8(dev, 0x35, 0x00);

		pval = dm_gpio_get_value(&priv->te);
		if (pval < 0)
			return CMD_RET_FAILURE;

		prev = timer_get_us();
		end = prev + 1000000;

		while (i < 10) {
			int val = dm_gpio_get_value(&priv->te);
			now = timer_get_us();
			if (pval != val) {
				vals[i] = pval;
				diffs[i] = now - prev;
				prev = now;
				pval = val;
				i++;
			}
			if (now >= end)
				break;
		}

		st7789_send_cmd_noarg(dev, 0x34);

		for (uint j = 0; j < i; ++j)
			printf("%lu: %d\n", diffs[j], vals[j]);
	} else if (!strcmp(argv[1], "init")) {
		err = st7789_init_sequence(dev);
		if (err)
			printf("st7789 init sequence failed\n");
	} else if (!strcmp(argv[1], "on")) {
		st7789_send_cmd_noarg(dev, 0x29);
	} else if (!strcmp(argv[1], "off")) {
		st7789_send_cmd_noarg(dev, 0x28);
	} else if (!strcmp(argv[1], "idle")) {
		return do_dsp_on_off_cmd(dev, argc, argv, 0x39, 0x38);
	} else if (!strcmp(argv[1], "invert")) {
		return do_dsp_on_off_cmd(dev, argc, argv, 0x20, 0x21);
	} else if (argv[1][0] == 'l') {
		st7789_draw_turris_logo(dev);
	} else if (argv[1][0] == 'r') {
		st7789_draw_rescue_image(dev);
	} else if (argv[1][0] == 'b') {
		st7789_draw_loading_turrisos_image(dev);
	} else if (!strcmp(argv[1], "t") || !strcmp(argv[1], "test") || !strcmp(argv[1], "test_rgb")) {
		ulong fps = 25, mhz = 50, time = 600;
		bool rgb, notear = true;

		rgb = !strcmp(argv[1], "test_rgb");

		if (argc >= 3 && !strcmp(argv[2], "--tear")) {
			notear = false;
			argv++;
			argc--;
		}

		if (argc >= 3 && (strict_strtoul(argv[2], 10, &fps) < 0 || !fps || fps > 100))
			return CMD_RET_USAGE;
		if (argc >= 4 && (strict_strtoul(argv[3], 10, &mhz) < 0 || !mhz || mhz > 50))
			return CMD_RET_USAGE;
		if (argc >= 5 && (strict_strtoul(argv[4], 10, &time) < 0 || !time || time > 100000))
			return CMD_RET_USAGE;

		do_dsp_test(dev, fps, mhz, time, rgb, notear);
	} else if (argv[1][0] == 'p') {
		const void *pos, *end;
		ulong start, size;
		u8 w, h;

		if (strict_strtoul(argv[2], 16, &start) < 0)
			return CMD_RET_USAGE;

		if (strict_strtoul(argv[3], 16, &size) < 0)
			return CMD_RET_USAGE;

		w = dectoul(argv[4], NULL);
		h = dectoul(argv[5], NULL);
		if (w > 240 || h > 240 || !w || !h)
			return CMD_RET_USAGE;

		st7789_set_window(dev, 0, 0, w, h);

		for (pos = (void *)(size_t)start, end = pos + size; pos < end; pos += w * h * 2) {
			if (ctrlc())
				return CMD_RET_FAILURE;
			st7789_draw_window(dev, pos, 0, 0, w, h / 2);
			st7789_draw_window(dev, pos + w * h, 0, h / 2, w, h / 2);
		}
	} else if (argv[1][0] == 'a') {
		ulong psl, pel;
		u8 data[4];

		if (argc < 4 ||
		    strict_strtoul(argv[2], 10, &psl) < 0 || psl >= 320 ||
		    strict_strtoul(argv[3], 10, &pel) < 0 || pel >= 320 ||
		    psl > pel)
			return CMD_RET_USAGE;

		data[0] = psl >> 8;
		data[1] = psl;
		data[2] = pel >> 8;
		data[3] = pel;
		st7789_send_cmd(dev, 0x30, data, 4);
	} else if (argv[1][0] == 'c') {
		u8 cmd = hextoul(argv[2], NULL);
		u8 args[16];
		int len = argc - 3;

		if (len > 16)
			return CMD_RET_USAGE;

		for (int i = 0; i < len; ++i)
			args[i] = hextoul(argv[3 + i], NULL);

		st7789_send_cmd(dev, cmd, args, len);
	} else {
		return CMD_RET_USAGE;
	}

	return CMD_RET_SUCCESS;
}
U_BOOT_CMD(dsp, 6, 0, do_dsp, "Turris Omnia NG display commands",
	"init                   - reinitialize\n"
	"dsp <on|off>               - turn display on/off\n"
	"dsp <test|test_rgb> [--tear] [fps] [mhz] [time]\n"
	"                           - test with given FPS, SPI frequency in MHz,\n"
	"                             for a given time in seconds; default values\n"
	"                             are fps=25, mhz=50, time=600;\n\n"
	"                             test     - sends 0xAAAA and 0x5555 to maximize\n"
	"                                        SPI radiation\n"
	"                             test_rgb - sends alternating dark red, dark\n"
	"                                        green and dark blue\n\n"
	"                             --tear option disables Tearing Effect prevention\n\n"
	"dsp idle <on|1|off|0>      - enable/disable display idle mode\n"
	"dsp invert <on|1|off|0>    - enable/disable display inversion\n"
	"dsp logo                   - draw Turris logo\n"
	"dsp rescue-mode            - draw rescue mode image\n"
	"dsp boot-turrisos          - draw loading TurrisOS image\n"
	"dsp cmd <st7789_cmd> [arg] - send ST7789 command"
);

static int st7789_ofdata_to_platdata(struct udevice *dev)
{
	struct st7789_priv *priv = dev_get_priv(dev);
	const char *name;
	int err;

	priv->spi = dev_get_parent_priv(dev);

	name = "backlight-gpios";
	err = gpio_request_by_name(dev, name, 0, &priv->backlight, GPIOD_IS_OUT);
	if (err)
		goto err;

	name = "reset-gpios";
	err = gpio_request_by_name(dev, name, 0, &priv->reset,
				   GPIOD_IS_OUT | GPIOD_IS_OUT_ACTIVE);
	if (err)
		goto err_free_reset;

	name = "dc-gpios";
	err = gpio_request_by_name(dev, name, 0, &priv->dc, GPIOD_IS_OUT);
	if (err)
		goto err_free_backlight;

	name = "te-gpios";
	err = gpio_request_by_name(dev, name, 0, &priv->te, GPIOD_IS_IN);
	if (err)
		goto err_free_dc;

	return 0;

err_free_dc:
	dm_gpio_free(dev, &priv->dc);
err_free_backlight:
	dm_gpio_free(dev, &priv->backlight);
err_free_reset:
	dm_gpio_free(dev, &priv->reset);
err:
	printf("Cannot request display %s: %d\n", name, err);

	return err;
}

static int st7789_probe(struct udevice *dev)
{
	struct st7789_priv *priv = dev_get_priv(dev);
	int err;

	dm_gpio_set_value(&priv->backlight, 1);

	st_dev = dev;

	return 0;
}

static const struct udevice_id st7789_ids[] = {
	{ .compatible = "st7789" },
	{ }
};

U_BOOT_DRIVER(st7789) = {
	.name = "st7789",
	.id = UCLASS_MISC,
	.of_match = st7789_ids,
	.of_to_plat = st7789_ofdata_to_platdata,
	.probe = st7789_probe,
	.priv_auto = sizeof(struct st7789_priv),
};
