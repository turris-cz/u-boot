#include <common.h>
#include <cpu_func.h>
#include <env.h>
#include <fdt_support.h>
#include <net.h>
#include <dm/device.h>
#include <dm/uclass.h>

#include "../common/ipq_board.h"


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
static int read_single_fuse(uint32_t fuse_addr, uint32_t *fuse_value)
{
	int ret;
	struct fuse_payload fuse;
	scm_param param;

	fuse.fuse_addr = fuse_addr;

	ret = -ENOTSUPP;
	IPQ_SCM_READ_FUSE(param, (unsigned long)&fuse,
				sizeof(struct fuse_payload));

	/* invalidate cache to update latest value in buff */
	flush_dcache_range((unsigned long)&fuse,
				(unsigned long)&fuse +
				sizeof(struct fuse_payload));
	ret = ipq_scm_call(&param);
	invalidate_dcache_range((unsigned long)&fuse,
				(unsigned long)&fuse +
				sizeof(struct fuse_payload));

	if (ret) {
		printf("Failed to read fuse: %d\n", ret);
		return ret;
	}

	*fuse_value = fuse.val;

	return 0;
}

static bool otp_has_mac_addresses;
static uint8_t otp_wifi_mac_address[6];

int turris_omnia_ng_otp_init_mac_addresses(int first_idx)
{
	u8 mac[6] = {0xd8, 0x58, 0xd7, 0x00, 0x00, 0x00};
	uint32_t mac_high_addr = 0x000a0560;
	uint32_t mac_low_addr = 0x000a0564;
	uint32_t mac_low;
	uint32_t mac_high;

	if (read_single_fuse(mac_high_addr, &mac_high) ||
	    read_single_fuse(mac_low_addr, &mac_low)) {
		printf("Cannot read MAC addresses from OTP!\n");
		return -EIO;
	}

	// The MAC adress is fragmented in memory
	mac[3] = mac_high >> 8;
	mac[4] = mac_low >> 13;
	mac[5] = mac_low >> 5;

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
	const char *serial_env;
	char serial[17];
	uint32_t serial_addr_low = 0x000a0568;
	uint32_t serial_addr_high = 0x000a056c;
	uint32_t serial_low;
	uint32_t serial_high;

	serial_env = env_get("serial#");
	if (serial_env && strlen(serial_env) == 16)
		return 0;

	if (read_single_fuse(serial_addr_low, &serial_low) ||
	    read_single_fuse(serial_addr_high, &serial_high)) {
		printf("Cannot read serial number from OTP!\n");
		return -EIO;
	}

	// Mask out FEC bits
	serial_high &= 0xFFFFFF;

	if (!serial_low && !serial_high) {
		printf("Serial number not present in OTP!\n");
		return -ENODATA;
	}

	sprintf(serial, "%08X%08X", serial_high, serial_low);
	env_set("serial#", serial);

	return 0;
}
