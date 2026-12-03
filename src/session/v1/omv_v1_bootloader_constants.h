/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The old (v1) serial bootloader: its opcodes, reply lengths, versions, and the delays around
 * each command.
 */

#pragma once

#define __BOOTLDR_START                     static_cast<int>(0xABCD0001)
#define __BOOTLDR_RESET                     static_cast<int>(0xABCD0002)
#define __BOOTLDR_ERASE                     static_cast<int>(0xABCD0004)
#define __BOOTLDR_WRITE                     static_cast<int>(0xABCD0008)
#define __BOOTLDR_QUERY                     static_cast<int>(0xABCD0010)
#define __BOOTLDR_QSPIF_ERASE               static_cast<int>(0xABCD1004)
#define __BOOTLDR_QSPIF_WRITE               static_cast<int>(0xABCD1008)
#define __BOOTLDR_QSPIF_LAYOUT              static_cast<int>(0xABCD1010)
#define __BOOTLDR_QSPIF_MEMTEST             static_cast<int>(0xABCD1020)

#define BOOTLDR_START_RESPONSE_LEN          4
#define BOOTLDR_QUERY_RESPONSE_LEN          12
#define BOOTLDR_QSPIF_LAYOUT_RESPONSE_LEN   12
#define BOOTLDR_QSPIF_MEMTEST_RESPONSE_LEN  4
#define V1_BOOTLDR                          static_cast<int>(0xABCD0001)
#define V2_BOOTLDR                          static_cast<int>(0xABCD0002)
#define V3_BOOTLDR                          static_cast<int>(0xABCD0003)

#define BOOTLDR_START_START_DELAY           0
#define BOOTLDR_START_END_DELAY             0
#define BOOTLDR_RESET_START_DELAY           5
#define BOOTLDR_RESET_END_DELAY             5
#define BOOTLDR_ERASE_START_DELAY           0
#define BOOTLDR_ERASE_END_DELAY             0
#define BOOTLDR_WRITE_START_DELAY           0
#define BOOTLDR_WRITE_END_DELAY             0
#define BOOTLDR_QUERY_START_DELAY           0
#define BOOTLDR_QUERY_END_DELAY             0
#define BOOTLDR_QSPIF_ERASE_START_DELAY     0
#define BOOTLDR_QSPIF_ERASE_END_DELAY       0
#define BOOTLDR_QSPIF_WRITE_START_DELAY     0
#define BOOTLDR_QSPIF_WRITE_END_DELAY       0
#define BOOTLDR_QSPIF_LAYOUT_START_DELAY    0
#define BOOTLDR_QSPIF_LAYOUT_END_DELAY      0
#define BOOTLDR_QSPIF_MEMTEST_START_DELAY   0
#define BOOTLDR_QSPIF_MEMTEST_END_DELAY     0

#define FAST_FLASH_PACKET_BATCH_COUNT   32
#define SAFE_FLASH_PACKET_BATCH_COUNT   1

#define FLASH_SECTOR_START              4
#define FLASH_SECTOR_END                11
#define FLASH_SECTOR_ALL_START          1
#define FLASH_SECTOR_ALL_END            11

#define SAFE_FLASH_ERASE_DELAY          2000
#define SAFE_FLASH_WRITE_DELAY          1
