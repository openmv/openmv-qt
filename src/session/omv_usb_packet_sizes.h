/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * USB endpoint and chunk sizes, for the transfers that have to be sized around them.
 */

#pragma once

// OSX will for sure send a zero length USB packet if you send a packet that's
// a multiple of the end-point size. By not ever doing that you ensure that
// the OpenMV Cam will not see a zero-length packet. Other operating systems
// like windows/linux do not do this.
#define TABOO_PACKET_SIZE 64

#define FS_EP_SIZE                      64
#define HS_EP_SIZE                      512
#define FS_CHUNK_SIZE                   ((FS_EP_SIZE) - 4) // space for header
#define HS_CHUNK_SIZE                   ((HS_EP_SIZE) - 4) // space for header
#define SAFE_FS_CHUNK_SIZE              (FS_CHUNK_SIZE - 4) // space for header
#define SAFE_HS_CHUNK_SIZE              (HS_CHUNK_SIZE - 4) // space for header
