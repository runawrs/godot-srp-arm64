/**************************************************************************/
/*  pck_hardened.cpp                                                      */
/**************************************************************************/
/*  Hardened PCK v5 encryption helpers for this Godot fork.               */
/**************************************************************************/

#include "pck_hardened.h"

#include <cstring>

namespace PCKHardened {

static constexpr char ENC_LABEL[] = "GODOT_PCK5_ENC";
static constexpr char MAC_LABEL[] = "GODOT_PCK5_MAC";
static constexpr char HDR_LABEL[] = "GODOT_PCK5_HDR";

void write_u32(uint8_t *p_dst, uint32_t p_value) {
	p_dst[0] = (uint8_t)(p_value & 0xFF);
	p_dst[1] = (uint8_t)((p_value >> 8) & 0xFF);
	p_dst[2] = (uint8_t)((p_value >> 16) & 0xFF);
	p_dst[3] = (uint8_t)((p_value >> 24) & 0xFF);
}

void write_u64(uint8_t *p_dst, uint64_t p_value) {
	for (int i = 0; i < 8; i++) {
		p_dst[i] = (uint8_t)((p_value >> (i * 8)) & 0xFF);
	}
}

uint32_t read_u32(const uint8_t *p_src) {
	return (uint32_t)p_src[0] | ((uint32_t)p_src[1] << 8) | ((uint32_t)p_src[2] << 16) | ((uint32_t)p_src[3] << 24);
}

uint64_t read_u64(const uint8_t *p_src) {
	uint64_t v = 0;
	for (int i = 0; i < 8; i++) {
		v |= ((uint64_t)p_src[i]) << (i * 8);
	}
	return v;
}

void derive_blob_keys(const uint8_t p_master_key[32], const uint8_t *p_pack_salt, const uint8_t *p_file_salt, uint8_t p_domain, uint8_t r_enc_key[32], uint8_t r_mac_key[32]) {
	uint8_t input[sizeof(ENC_LABEL) - 1 + PCK_HARDENED_SALT_SIZE + 1 + PCK_HARDENED_FILE_SALT_SIZE];
	const size_t base_len = sizeof(ENC_LABEL) - 1 + PCK_HARDENED_SALT_SIZE + 1;
	memcpy(input, ENC_LABEL, sizeof(ENC_LABEL) - 1);
	memcpy(input + sizeof(ENC_LABEL) - 1, p_pack_salt, PCK_HARDENED_SALT_SIZE);
	input[sizeof(ENC_LABEL) - 1 + PCK_HARDENED_SALT_SIZE] = p_domain;
	size_t input_len = base_len;
	if (p_file_salt != nullptr) {
		memcpy(input + base_len, p_file_salt, PCK_HARDENED_FILE_SALT_SIZE);
		input_len += PCK_HARDENED_FILE_SALT_SIZE;
	}

	memcpy(input, ENC_LABEL, sizeof(ENC_LABEL) - 1);
	CryptoCore::hmac_sha256(p_master_key, 32, input, input_len, r_enc_key);

	memcpy(input, MAC_LABEL, sizeof(MAC_LABEL) - 1);
	CryptoCore::hmac_sha256(p_master_key, 32, input, input_len, r_mac_key);
}

void derive_header_key(const uint8_t p_master_key[32], const uint8_t p_salt[PCK_HARDENED_SALT_SIZE], uint8_t r_key[32]) {
	uint8_t input[sizeof(HDR_LABEL) - 1 + PCK_HARDENED_SALT_SIZE];
	memcpy(input, HDR_LABEL, sizeof(HDR_LABEL) - 1);
	memcpy(input + sizeof(HDR_LABEL) - 1, p_salt, PCK_HARDENED_SALT_SIZE);
	CryptoCore::hmac_sha256(p_master_key, 32, input, sizeof(input), r_key);
}

void compute_header_mac(const uint8_t p_header_key[32], const uint8_t *p_header_prefix, size_t p_prefix_len, uint8_t r_mac[32]) {
	CryptoCore::hmac_sha256(p_header_key, 32, p_header_prefix, p_prefix_len, r_mac);
}

bool verify_header_mac(const uint8_t p_master_key[32], const uint8_t p_header[PCK_HARDENED_HEADER_SIZE]) {
	uint8_t header_key[32];
	derive_header_key(p_master_key, p_header + 40, header_key);
	uint8_t expected[32];
	compute_header_mac(header_key, p_header, PCK_HARDENED_HEADER_PREFIX_SIZE, expected);
	return CryptoCore::constant_time_compare(expected, p_header + PCK_HARDENED_HEADER_PREFIX_SIZE, 32);
}

bool is_zero_key(const uint8_t p_key[32]) {
	uint8_t acc = 0;
	for (int i = 0; i < 32; i++) {
		acc |= p_key[i];
	}
	return acc == 0;
}

} // namespace PCKHardened
