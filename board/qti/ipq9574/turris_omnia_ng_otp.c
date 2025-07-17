#include <common.h>
#include <cpu_func.h>
#include <env.h>
#include <fdt_support.h>
#include <net.h>
#include <dm/device.h>
#include <dm/uclass.h>

#include "../common/ipq_board.h"

enum {
	OMNIA_NG_FUSE_MACADDR_HI = 0x000a0560,
	OMNIA_NG_FUSE_MACADDR_LO = 0x000a0564,
	OMNIA_NG_FUSE_SERIAL_LO = 0x000a0568,
	OMNIA_NG_FUSE_SERIAL_HI = 0x000a056c,
};

static void increment_mac(u8 *mac)
{
	int i;

	for (i = 5; i >= 3; i--) {
		mac[i] += 1;
		if (mac[i])
			break;
	}
}

static void set_mac_if_invalid(int i, u8 *mac)
{
	u8 oldmac[6];

	if (is_valid_ethaddr(mac) &&
	    !eth_env_get_enetaddr_by_index("eth", i, oldmac))
		eth_env_set_enetaddr_by_index("eth", i, mac);
}

// Read address has to be alligned to 4 Bytes
static int read_single_fuse(uint32_t addr, uint32_t *value)
{
	struct fuse_payload fuse = { .fuse_addr = addr };
	unsigned long payload_addr = (unsigned long)&fuse;
	scm_param param;
	int ret;

	IPQ_SCM_READ_FUSE(param, payload_addr, sizeof(struct fuse_payload));

	flush_dcache_range(payload_addr, payload_addr + sizeof(struct fuse_payload));

	ret = ipq_scm_call(&param);

	invalidate_dcache_range(payload_addr, payload_addr + sizeof(struct fuse_payload));

	if (ret) {
		printf("Failed to read fuse: %d\n", ret);
		return ret;
	}

	*value = fuse.val;

	return 0;
}

static bool otp_has_mac_addresses;
static uint8_t otp_wifi_mac_address[6];

int turris_omnia_ng_otp_init_mac_addresses(int first_idx)
{
	u8 mac[6] = { 0xd8, 0x58, 0xd7, 0x00, 0x00, 0x00 };
	uint32_t mac_lo, mac_hi;

	if (read_single_fuse(OMNIA_NG_FUSE_MACADDR_HI, &mac_hi) ||
	    read_single_fuse(OMNIA_NG_FUSE_MACADDR_LO, &mac_lo)) {
		printf("Cannot read MAC addresses from OTP!\n");
		return -EIO;
	}

	// The MAC adress is fragmented in memory
	mac[3] = mac_hi >> 8;
	mac[4] = mac_lo >> 13;
	mac[5] = mac_lo >> 5;

	if (!mac[3] && !mac[4] && !mac[5]) {
		printf("MAC addresses not present in OTP!\n");
		return -ENODATA;
	}

	// Set env variables ethaddr
	for (int i = 0; i < 6; i++) {
		set_mac_if_invalid((first_idx + i) % 6, mac);
		increment_mac(mac);
	}

	memcpy(otp_wifi_mac_address, mac, 6);
	otp_has_mac_addresses = true;

	return 0;
}

void turris_omnia_ng_fixup_wifi_mac_address(void *blob)
{
	if (otp_has_mac_addresses) {
		do_fixup_by_compat(blob, "qcom,ipq9574-wifi", "mac-address", otp_wifi_mac_address, 6, 1);
		do_fixup_by_compat(blob, "qcom,ipq9574-wifi", "local-mac-address", otp_wifi_mac_address, 6, 1);
	}
}

int turris_omnia_ng_otp_init_serial_env(void)
{
	uint32_t serial_lo, serial_hi;
	const char *serial_env;
	char serial[17];

	serial_env = env_get("serial#");
	if (serial_env && strlen(serial_env) == 16)
		return 0;

	if (read_single_fuse(OMNIA_NG_FUSE_SERIAL_LO, &serial_lo) ||
	    read_single_fuse(OMNIA_NG_FUSE_SERIAL_HI, &serial_hi)) {
		printf("Cannot read serial number from OTP!\n");
		return -EIO;
	}

	// Mask out FEC bits
	serial_hi &= 0xFFFFFF;

	if (!serial_lo && !serial_hi) {
		printf("Serial number not present in OTP!\n");
		return -ENODATA;
	}

	sprintf(serial, "%08X%08X", serial_hi, serial_lo);
	env_set("serial#", serial);

	return 0;
}
