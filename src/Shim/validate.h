// SPDX-License-Identifier: BSD-2-Clause
#pragma once
typedef unsigned char u8;
typedef unsigned int u32;
typedef unsigned long long u64;
struct region { u64 address, size; };
#define FD_ADDR 0xa7100000ULL
#define FD_LEN 0x300000ULL
#define HANDOFF 0xa7650000ULL
#define SPLASH 0xfc800000ULL
#define SPLASH_LEN 0x2b00000ULL
#define MEDIA 0x880100000ULL
#define MEDIA_LEN 0x2e000000ULL
int validate_tree(const u8 *fdt, u64 available, u64 fdt_address, u64 self, u64 bytes);
