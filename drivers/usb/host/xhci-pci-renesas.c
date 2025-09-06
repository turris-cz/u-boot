// SPDX-License-Identifier: GPL-2.0
/*
 * Copyright (C) 2025 Marek Behún <kabel@kernel.org>
 * Adapted from Linux' drivers/usb/host/xhci-pci-renesas.c
 */

#include <common.h>
#include <dm/device.h>
#include <errno.h>
#include <linux/delay.h>
#include <pci.h>

#define RENESAS_FW_STATUS				0xF4
#define RENESAS_FW_STATUS_MSB				0xF5
#define RENESAS_DATA0					0xF8
#define RENESAS_DATA1					0xFC

#define RENESAS_FW_STATUS_DOWNLOAD_ENABLE		BIT(0)
#define RENESAS_FW_STATUS_LOCK				BIT(1)
#define RENESAS_FW_STATUS_RESULT			GENMASK(6, 4)
  #define RENESAS_FW_STATUS_INVALID			0
  #define RENESAS_FW_STATUS_SUCCESS			BIT(4)
  #define RENESAS_FW_STATUS_ERROR			BIT(5)
#define RENESAS_FW_STATUS_SET_DATA0			BIT(8)
#define RENESAS_FW_STATUS_SET_DATA1			BIT(9)

#define RENESAS_RETRY	10000
#define RENESAS_DELAY	10

static int renesas_fw_check_running(struct udevice *dev, bool *running)
{
	int err;
	u8 sts;

	err = dm_pci_read_config8(dev, RENESAS_FW_STATUS, &sts);
	if (err)
		return err;

	/* check FW Download Lock */
	if (sts & RENESAS_FW_STATUS_LOCK) {
		if (sts & RENESAS_FW_STATUS_SUCCESS) {
			*running = true;
			return 0;
		}

		/* FW Download Lock is set and FW is not ready, give up */
		return -EIO;
	}

	/* check whether FW Download Enable is stale */
	if (sts & RENESAS_FW_STATUS_DOWNLOAD_ENABLE)
		return -EIO;

	switch (sts & RENESAS_FW_STATUS_RESULT) {
	case 0:
		*running = false;
		return 0;
	case RENESAS_FW_STATUS_SUCCESS:
		*running = true;
		return 0;
	case RENESAS_FW_STATUS_ERROR:
		/* hardware is in an error state */
		return -EIO;
	default:
		/* hardware is in an invalid state */
		return -EIO;
	}
}

static int renesas_fw_status_wait(struct udevice *dev, u8 mask, u8 val)
{
	int try, err;
	u8 sts;

	for (try = 0; try < RENESAS_RETRY; ++try) {
		err = dm_pci_read_config8(dev, RENESAS_FW_STATUS_MSB, &sts);
		if (err)
			return err;

		if ((sts & mask) == val)
			break;

		udelay(RENESAS_DELAY);
	}

	if (try == RENESAS_RETRY)
		return -ETIMEDOUT;

	return 0;
}

static int renesas_fw_download_word(struct udevice *dev, size_t pos, u32 word)
{
	unsigned int page;
	u8 page_bit;
	int err;

	page = pos & 1;
	page_bit = BIT(page);

	err = renesas_fw_status_wait(dev, page_bit, 0);
	if (err)
		return err;

	err = dm_pci_write_config32(dev, page ? RENESAS_DATA1 : RENESAS_DATA0,
				    word);
	if (err)
		return err;

	udelay(100);

	return dm_pci_write_config8(dev, RENESAS_FW_STATUS_MSB, page_bit);
}

#include "xhci-pci-renesas-fw.h"

static int renesas_fw_download(struct udevice *dev)
{
	bool running;
	int err;

	err = dm_pci_write_config8(dev, RENESAS_FW_STATUS,
				   RENESAS_FW_STATUS_DOWNLOAD_ENABLE);
	if (err)
		return err;

	for (size_t i = 0; i < ARRAY_SIZE(renesas_usb_fw); ++i) {
		err = renesas_fw_download_word(dev, i, renesas_usb_fw[i]);
		if (err)
			return err;
	}

	err = renesas_fw_status_wait(dev, BIT(0) | BIT(1), 0);
	if (err)
		return err;

	err = dm_pci_write_config8(dev, RENESAS_FW_STATUS, 0);
	if (err)
		return err;

	err = renesas_fw_status_wait(dev, RENESAS_FW_STATUS_SUCCESS,
				     RENESAS_FW_STATUS_SUCCESS);
	if (err == -ETIMEDOUT) {
		/* Timed out / Error - let's see if we can fix this */
		err = renesas_fw_check_running(dev, &running);
		if (err)
			return err;

		return running ? 0 : -ETIMEDOUT;
	}

	return err;
}

static bool is_pci_renesas_xhci(struct udevice *dev)
{
	struct pci_child_plat *pplat = dev_get_parent_plat(dev);

	if (!pplat)
		return false;

	return pplat->vendor == PCI_VENDOR_ID_RENESAS &&
		(pplat->device != 0x0014 || pplat->device == 0x0015);
}

int xhci_pci_renesas_check_request_fw(struct udevice *dev)
{
	bool running;
	int err;

	if (!is_pci_renesas_xhci(dev))
		return 0;

	err = renesas_fw_check_running(dev, &running);
	if (err)
		return err;

	if (running)
		return 0;

	err = renesas_fw_download(dev);
	if (err) {
		printf("Failed downloading firmware into Renesas USB3 controller: %d!\n", err);
		return err;
	}

	return 0;
}
