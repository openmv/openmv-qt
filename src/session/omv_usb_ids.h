/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The USB vendor and product IDs of OpenMV Cams, their bootloaders, and the Arduino boards
 * that run OpenMV firmware.
 */

#pragma once

#define STM32_DFU_VID           0x0483
#define STM32_DFU_PID           0xDF11
#define OPENMVCAM_VID           0x1209
#define OPENMVCAM_PID           0xABD1

#define OPENMVCAM_VID_NEW       0x37C5
#define OPENMVCAM_RT1062_PID    0x1060
#define OPENMVCAM_AE3_PID       0x16E3

#define ARDUINOCAM_VID          0x2341
#define ARDUINOCAM_PH7_PID      0x005B
#define ARDUINOCAM_NRF_PID      0x005A
#define ARDUINOCAM_RPI_PID      0x005E
#define ARDUINOCAM_NCL_PID      0x005F
#define ARDUINOCAM_GH7_PID      0x0066
#define ARDUINOCAM_PID_MASK     0x00FF
#define PORTENTA_APP_O_PID      0x005B // old
#define PORTENTA_APP_N_PID      0x045B // new
#define PORTENTA_TTR_1_PID      0x025B
#define PORTENTA_TTR_2_PID      0x805B
#define PORTENTA_LDR_PID        0x035B
#define NRF_OLD_PID             0x805A
#define NRF_APP_PID             0x015A
#define NRF_LDR_PID             0x005A
#define RPI_OLD_PID             0x805E
#define RPI_APP_PID             0x015E
#define RPI_LDR_PID             0x005E
#define RPI2040_VID             0x28EA
#define RPI2040_PID             0x0003
#define NICLA_APP_O_PID         0x045F // old
#define NICLA_APP_N_PID         0x055F // new
#define NICLA_TTR_1_PID         0x025F
#define NICLA_TTR_2_PID         0x805F
#define NICLA_LDR_PID           0x035F
#define GIGA_LDR_PID            0x0366
#define GIGA_APP_PID            0x0466
#define GIGA_TTR_1_PID          0x0266
#define GIGA_TTR_2_PID          0x8066
