/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * Private to the serial thread's source files: its baud rates, timeouts and buffer sizes.
 */

#pragma once

#define OPENMVCAM_BAUD_RATE 921600
#define OPENMVCAM_BAUD_RATE_2 12000000

#define ARDUINO_TTR_BAUD_RATE 1200

#define WRITE_LOOPS 1 // disabled
#define WRITE_DELAY 0 // disabled
#define FLUSH_TIMEOUT 100
#define FLUSH_MAX_TIMEOUT 3000
#define WRITE_TIMEOUT 3000
#define BOOTLOADER_WRITE_TIMEOUT 6
#define BOOTLOADER_READ_TIMEOUT 10
#define BOOTLOADER_READ_STALL_TIMEOUT 2
#define LEARN_MTU_WRITE_TIMEOUT 30
#define LEATN_MTU_READ_TIMEOUT 50

#define LEARN_MTU_MAX 4096
#define LEARN_MTU_MIN 64

#define READ_BUFFER_SIZE (64 * 1024 * 1024)
