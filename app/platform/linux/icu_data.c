// SPDX-License-Identifier: GPL-2.0-only
// ICU data without a single table, laid out like "stubdata" of ICU itself. The real one takes 32 MB, while Qt asks ICU only for
// sorting by language rules, old text encodings and time zone names, and the app has none of these
#include <stdint.h>

__attribute__((visibility("default"), aligned(16))) const struct {
    uint16_t header_size;
    uint8_t magic[2];
    uint16_t info_size, reserved;
    uint8_t big_endian, charset, char_size, reserved_byte;
    uint8_t format[4], format_version[4], data_version[4];
    uint8_t padding[8];
    uint32_t tables, reserved_tables;
} ICU_DATA = {.header_size = 32, .magic = {0xda, 0x27}, .info_size = 20, .char_size = 2, .format = {'T', 'o', 'C', 'P'}, .format_version = {1}};
