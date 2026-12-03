/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * The old (v1) debug protocol: its opcodes, state flags, reply lengths, and the delays around
 * each command.
 */

#pragma once

#define __USBDBG_CMD                        0x30
#define __USBDBG_FW_VERSION                 0x80
#define __USBDBG_FRAME_SIZE                 0x81
#define __USBDBG_FRAME_DUMP                 0x82
#define __USBDBG_ARCH_STR                   0x83
#define __USBDBG_LEARN_MTU                  0x84
#define __USBDBG_SCRIPT_EXEC                0x05
#define __USBDBG_SCRIPT_STOP                0x06
#define __USBDBG_SCRIPT_SAVE                0x07
#define __USBDBG_SCRIPT_RUNNING             0x87
#define __USBDBG_TEMPLATE_SAVE              0x08
#define __USBDBG_DESCRIPTOR_SAVE            0x09
#define __USBDBG_ATTR_READ                  0x8A // old
#define __USBDBG_ATTR_READ_2                0xCA // new
#define __USBDBG_ATTR_WRITE                 0x0B
#define __USBDBG_SYS_RESET                  0x0C
#define __USBDBG_SYS_RESET_TO_BL            0x0E
#define __USBDBG_FB_ENABLE                  0x0D
#define __USBDBG_JPEG_ENABLE                0x0E // not used anymore...
#define __USBDBG_TX_BUF_LEN                 0x8E
#define __USBDBG_TX_BUF                     0x8F
#define __USBDBG_SENSOR_ID                  0x90
#define __USBDBG_TX_INPUT                   0x11
#define __USBDBG_TIME_INPUT                 0x12
#define __USBDBG_GET_STATE                  0x93
#define __USBDBG_PROFILE_SIZE               0x94
#define __USBDBG_PROFILE_DUMP               0x95
#define __USBDBG_SET_PROFILE_MODE           0x16
#define __USBDBG_SET_EVT_CNTR               0x17
#define __USBDBG_PROFILE_RESET              0x18

#define __USBDBG_GET_STATE_FLAGS_SCRIPT     (1 << 0)
#define __USBDBG_GET_STATE_FLAGS_TEXT       (1 << 1)
#define __USBDBG_GET_STATE_FLAGS_FRAME      (1 << 2)
#define __USBDBG_GET_STATE_FLAGS_PROFILE    (1 << 3)
#define __USBDBG_GET_STATE_FLAGS_HAS_PMU    (1 << 5)

#define FW_VERSION_RESPONSE_LEN             12
#define ARCH_STR_RESPONSE_LEN               64
#define FRAME_SIZE_RESPONSE_LEN             12
#define FRAME_DUMP_UNLOCK_RESPONSE_LEN      4
#define SCRIPT_RUNNING_RESPONSE_LEN         4
#define ATTR_READ_RESPONSE_LEN              1
#define ATTR_READ_2_PAYLOAD_LEN             4
#define ATTR_READ_2_REPONSE_LEN             4
#define ATTR_WRITE_PAYLOAD_LEN              8
#define FB_ENABLE_PAYLOAD_LEN               4
#define JPEG_ENABLE_PAYLOAD_LEN             4
#define TX_BUF_LEN_RESPONSE_LEN             4
#define SENSOR_ID_RESPONSE_LEN              4
#define TX_INPUT_PAYLOAD_LEN                4
#define TIME_INPUT_PAYLOAD_LEN              4
#define GET_STATE_PAYLOAD_LEN               64
#define GET_STATE_PAYLOAD_LEN_FS            63
#define GET_STATE_PAYLOAD_LEN_HS            511
#define PROFILE_SIZE_RESPONSE_LEN           12
#define SET_PROFILE_MODE_PAYLOAD_LEN        4
#define SET_EVENT_COUNTER_PAYLOAD_LEN       8
#define PROFILE_RESET_PAYLOAD_LEN           0

#define FW_VERSION_START_DELAY              0
#define FW_VERSION_END_DELAY                0
#define FRAME_SIZE_START_DELAY              0
#define FRAME_SIZE_END_DELAY                0
#define FRAME_DUMP_START_DELAY              0
#define FRAME_DUMP_END_DELAY                0
#define FRAME_DUMP_UNLOCK_START_DELAY       0
#define FRAME_DUMP_UNLOCK_END_DELAY         0
#define ARCH_STR_START_DELAY                0
#define ARCH_STR_END_DELAY                  0
#define LEARN_MTU_START_DELAY               0
#define LEARN_MTU_END_DELAY                 0
#define SCRIPT_EXEC_START_DELAY             50
#define SCRIPT_EXEC_END_DELAY               25
#define SCRIPT_EXEC_2_START_DELAY           25
#define SCRIPT_EXEC_2_END_DELAY             50
#define SCRIPT_STOP_START_DELAY             50
#define SCRIPT_STOP_END_DELAY               50
#define SCRIPT_SAVE_START_DELAY             50
#define SCRIPT_SAVE_END_DELAY               50
#define SCRIPT_RUNNING_START_DELAY          0
#define SCRIPT_RUNNING_END_DELAY            0
#define TEMPLATE_SAVE_START_DELAY           50
#define TEMPLATE_SAVE_END_DELAY             25
#define TEMPLATE_SAVE_2_START_DELAY         25
#define TEMPLATE_SAVE_2_END_DELAY           50
#define DESCRIPTOR_SAVE_START_DELAY         50
#define DESCRIPTOR_SAVE_END_DELAY           25
#define DESCRIPTOR_SAVE_2_START_DELAY       25
#define DESCRIPTOR_SAVE_2_END_DELAY         50
#define ATTR_READ_START_DELAY               0
#define ATTR_READ_END_DELAY                 0
#define ATTR_READ_0_START_DELAY             0
#define ATTR_READ_0_END_DELAY               50
#define ATTR_READ_1_START_DELAY             50
#define ATTR_READ_1_END_DELAY               0
#define ATTR_WRITE_START_DELAY              50
#define ATTR_WRITE_END_DELAY                50
#define ATTR_WRITE_0_START_DELAY            50
#define ATTR_WRITE_0_END_DELAY              25
#define ATTR_WRITE_1_START_DELAY            25
#define ATTR_WRITE_1_END_DELAY              50
#define SYS_RESET_START_DELAY               50
#define SYS_RESET_END_DELAY                 50
#define SYS_RESET_TO_BL_START_DELAY         50
#define SYS_RESET_TO_BL_END_DELAY           50
#define FB_ENABLE_START_DELAY               50
#define FB_ENABLE_END_DELAY                 50
#define FB_ENABLE_0_START_DELAY             50
#define FB_ENABLE_0_END_DELAY               25
#define FB_ENABLE_1_START_DELAY             25
#define FB_ENABLE_1_END_DELAY               50
#define JPEG_ENABLE_START_DELAY             50
#define JPEG_ENABLE_END_DELAY               50
#define JPEG_ENABLE_0_START_DELAY           50
#define JPEG_ENABLE_0_END_DELAY             25
#define JPEG_ENABLE_1_START_DELAY           25
#define JPEG_ENABLE_1_END_DELAY             50
#define TX_BUF_LEN_START_DELAY              0
#define TX_BUF_LEN_END_DELAY                0
#define TX_BUF_START_DELAY                  0
#define TX_BUF_END_DELAY                    0
#define SENSOR_ID_START_DELAY               0
#define SENSOR_ID_END_DELAY                 0
#define TX_INPUT_0_START_DELAY              2
#define TX_INPUT_0_END_DELAY                2
#define TX_INPUT_1_START_DELAY              2
#define TX_INPUT_1_END_DELAY                2
#define TIME_INPUT_0_START_DELAY            2
#define TIME_INPUT_0_END_DELAY              2
#define TIME_INPUT_1_START_DELAY            2
#define TIME_INPUT_1_END_DELAY              2
#define GET_STATE_START_DELAY               0
#define GET_STATE_END_DELAY                 0
#define PROFILE_SIZE_START_DELAY            0
#define PROFILE_SIZE_END_DELAY              0
#define PROFILE_DUMP_START_DELAY            0
#define PROFILE_DUMP_END_DELAY              0
#define SET_PROFILE_MODE_0_START_DELAY      50
#define SET_PROFILE_MODE_0_END_DELAY        25
#define SET_PROFILE_MODE_1_START_DELAY      25
#define SET_PROFILE_MODE_1_END_DELAY        50
#define SET_EVT_CNTR_0_START_DELAY          50
#define SET_EVT_CNTR_0_END_DELAY            25
#define SET_EVT_CNTR_1_START_DELAY          25
#define SET_EVT_CNTR_1_END_DELAY            50
#define PROFILE_RESET_START_DELAY           50
#define PROFILE_RESET_END_DELAY             50

#define ATTR_CONTRAST                   0
#define ATTR_BRIGHTNESS                 1
#define ATTR_SATURATION                 2
#define ATTR_GAINCEILING                3

#define TEMPLATE_SAVE_PATH_MAX_LEN      55
#define DESCRIPTOR_SAVE_PATH_MAX_LEN    55
