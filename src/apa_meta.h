#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define APA_ATTR_FILENAME ".apa_attr.bin"
#define APA_PWD_FILENAME  ".apa_pwd.bin"
#define APA_ATTR_MAX_SIZE 0x3FF000u /* 4 MiB - 4 KiB (8184 sectors) */
#define APA_PWD_SIZE      16u       /* rpwd[8] at 0x30 + fpwd[8] at 0x38 */
#define APA_HEADER_SIZE   1024u     /* 2 sectors */
#define APA_MAGIC         0x00415041u /* "APA\0" */
#define APA_PWD_OFFSET    0x30u

typedef struct
{
    uint32_t offset;
    uint32_t size;
} apa_attr_file_t;

typedef struct
{
    char magic[9]; /* "PS2ICON3D" */
    uint8_t unused[3];
    uint32_t version;
    apa_attr_file_t systemCNF;
    apa_attr_file_t iconSys;
    apa_attr_file_t listIcon;
    apa_attr_file_t deleteIcon;
    apa_attr_file_t elf;
    apa_attr_file_t ioprp;
} apa_attr_header_t;

/*
 * Read the PS2ICON3D attribute area from hdd0:<part_name>.
 * Partition MUST NOT be mounted as pfs0: when called.
 * Returns 1 if found and read (*out_buf malloc'd, caller frees),
 *         0 if no PS2ICON3D header present,
 *        <0 on error.
 */
int apa_read_attr(const char *part_name, uint8_t **out_buf, size_t *out_size);

/*
 * Write attribute area buffer to hdd0:<part_name> (512-byte padded).
 * Partition MUST NOT be mounted as pfs0: when called.
 * Returns 1 if written, 0 if skipped (!overwrite and PS2ICON3D exists), <0 on error.
 */
int apa_write_attr(const char *part_name, const uint8_t *buf, size_t size, bool overwrite);

/*
 * Read raw 16-byte password fields (rpwd[8] + fpwd[8]) from APA header at part_start_lba.
 * Returns 0 on success, <0 on error.
 */
int apa_read_pwd(uint32_t part_start_lba, uint8_t out_pwd[APA_PWD_SIZE]);

/*
 * Write raw 16-byte password fields (rpwd[8] + fpwd[8]) to APA header at part_start_lba
 * and recompute the APA header checksum.
 * Returns 1 if written, 0 if skipped (!overwrite and existing pwd non-zero), <0 on error.
 */
int apa_write_pwd(uint32_t part_start_lba, const uint8_t pwd[APA_PWD_SIZE], bool overwrite);
