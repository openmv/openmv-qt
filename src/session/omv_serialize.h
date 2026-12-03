/* SPDX-License-Identifier: MIT
 *
 * Copyright (c) 2023-2026 OpenMV, LLC.
 *
 * Little-endian packing and unpacking of the old (v1) protocol's integers.
 */

#pragma once

#include <QtCore/QByteArray>

namespace OpenMV {
namespace Internal {

void serializeByte(QByteArray &buffer, int value); // LittleEndian
void serializeWord(QByteArray &buffer, int value); // LittleEndian
void serializeLong(QByteArray &buffer, int value); // LittleEndian

int deserializeByte(QByteArray &buffer); // LittleEndian
int deserializeWord(QByteArray &buffer); // LittleEndian
int deserializeLong(QByteArray &buffer); // LittleEndian

} // namespace Internal
} // namespace OpenMV
