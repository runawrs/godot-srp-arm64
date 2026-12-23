/**************************************************************************/
/*  pck_hardened.h                                                        */
/**************************************************************************/
/*  Hardened PCK v5 encryption helpers for this Godot fork.               */
/**************************************************************************/

#pragma once

#include "core/crypto/crypto_core.h"

#define PCK_HARDENED_FORMAT_VERSION 5
#define PCK_HARDENED_FLAG (1 << 3)
#define PCK_HARDENED_HEADER_SIZE 104
#define PCK_HARDENED_SALT_SIZE 32
#define PCK_HARDENED_FILE_SALT_SIZE 16
#define PCK_HARDENED_HEADER_PREFIX_SIZE 72
#define PCK_HARDENED_BLOB_MAGIC 0x32434547
#define PCK_HARDENED_BLOB_VERSION 2
#define PCK_HARDENED_BLOB_HEADER_SIZE 64

namespace PCKHardened {

enum Domain : uint8_t {
	DOMAIN_DIRECTORY = 1,
	DOMAIN_FILE = 2,
};

void derive_blob_keys(const uint8_t p_master_key[32], const uint8_t *p_pack_salt, const uint8_t *p_file_salt, uint8_t p_domain, uint8_t r_enc_key[32], uint8_t r_mac_key[32]);
void derive_header_key(const uint8_t p_master_key[32], const uint8_t p_salt[PCK_HARDENED_SALT_SIZE], uint8_t r_key[32]);
void compute_header_mac(const uint8_t p_header_key[32], const uint8_t *p_header_prefix, size_t p_prefix_len, uint8_t r_mac[32]);
bool verify_header_mac(const uint8_t p_master_key[32], const uint8_t p_header[PCK_HARDENED_HEADER_SIZE]);
bool is_zero_key(const uint8_t p_key[32]);

void write_u32(uint8_t *p_dst, uint32_t p_value);
void write_u64(uint8_t *p_dst, uint64_t p_value);
uint32_t read_u32(const uint8_t *p_src);
uint64_t read_u64(const uint8_t *p_src);

} // namespace PCKHardened
