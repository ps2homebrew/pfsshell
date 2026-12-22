#include "apa_meta.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iomanX_port.h"

const char *const apa_attr_slot_names[APA_ATTR_SLOT_COUNT] = {
    APA_SYSCNF_FILENAME,
    APA_ICONSYS_FILENAME,
    APA_LISTICO_FILENAME,
    APA_DELICO_FILENAME,
    APA_ELF_FILENAME,
    APA_IOPRP_FILENAME,
};

void apa_attr_parts_free(apa_attr_parts_t *parts)
{
    if (!parts)
        return;
    for (size_t i = 0; i < APA_ATTR_SLOT_COUNT; ++i) {
        free(parts->data[i]);
        parts->data[i] = NULL;
        parts->size[i] = 0;
    }
    parts->version = 0;
}

int apa_attr_slot_from_filename(const char *rel_path)
{
    for (size_t i = 0; i < APA_ATTR_SLOT_COUNT; ++i) {
        if (strcmp(rel_path, apa_attr_slot_names[i]) == 0)
            return (int)i;
    }
    return -1;
}

bool apa_is_meta_filename(const char *rel_path)
{
    if (apa_attr_slot_from_filename(rel_path) >= 0)
        return true;
    return strcmp(rel_path, APA_PWD_FILENAME) == 0 ||
           strcmp(rel_path, APA_ATTR_FILENAME) == 0;
}

static uint32_t read_u32_le(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void write_u32_le(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)((v >> 24) & 0xFFu);
}

static uint32_t apa_header_checksum(const uint8_t hdr[APA_HEADER_SIZE])
{
    uint32_t sum = 0;
    for (size_t i = 4; i < APA_HEADER_SIZE; i += 4)
        sum += read_u32_le(hdr + i);
    return sum;
}

int apa_read_attr(const char *part_name, uint8_t **out_buf, size_t *out_size)
{
    char dev[256];
    uint8_t first[512];
    int fd, r;

    *out_buf = NULL;
    *out_size = 0;

    snprintf(dev, sizeof(dev), "hdd0:%s", part_name);
    fd = iomanX_open(dev, FIO_O_RDONLY);
    if (fd < 0)
        return fd;

    if (iomanX_lseek(fd, 0, FIO_SEEK_SET) < 0) {
        iomanX_close(fd);
        return -EIO;
    }

    r = iomanX_read(fd, first, sizeof(first));
    if (r < (int)sizeof(first)) {
        iomanX_close(fd);
        return (r < 0) ? r : -EIO;
    }

    if (memcmp(first, "PS2ICON3D", 9) != 0) {
        iomanX_close(fd);
        return 0;
    }

    const apa_attr_header_t *hdr = (const apa_attr_header_t *)first;
    const apa_attr_file_t entries[6] = {
        hdr->systemCNF,
        hdr->iconSys,
        hdr->listIcon,
        hdr->deleteIcon,
        hdr->elf,
        hdr->ioprp,
    };

    size_t max_end = 512;
    for (size_t i = 0; i < 6; ++i) {
        if (entries[i].size > 0) {
            uint64_t end = (uint64_t)entries[i].offset + (uint64_t)entries[i].size;
            if (end <= APA_ATTR_MAX_SIZE && end > max_end)
                max_end = (size_t)end;
        }
    }

    size_t total = (max_end + 511u) & ~511u;
    if (total > APA_ATTR_MAX_SIZE)
        total = APA_ATTR_MAX_SIZE;

    uint8_t *buf = (uint8_t *)malloc(total);
    if (!buf) {
        iomanX_close(fd);
        return -ENOMEM;
    }

    memcpy(buf, first, sizeof(first));
    size_t done = sizeof(first);
    while (done < total) {
        size_t chunk = total - done;
        if (chunk > 65536u)
            chunk = 65536u;
        r = iomanX_read(fd, buf + done, chunk);
        if (r <= 0) {
            free(buf);
            iomanX_close(fd);
            return (r < 0) ? r : -EIO;
        }
        done += (size_t)r;
    }

    iomanX_close(fd);
    *out_buf = buf;
    *out_size = total;
    return 1;
}

int apa_write_attr(const char *part_name, const uint8_t *buf, size_t size, bool overwrite)
{
    char dev[256];
    int fd, r;

    if (size == 0 || size > APA_ATTR_MAX_SIZE)
        return -EINVAL;

    snprintf(dev, sizeof(dev), "hdd0:%s", part_name);
    fd = iomanX_open(dev, FIO_O_RDWR);
    if (fd < 0)
        return fd;

    if (!overwrite) {
        uint8_t existing[512];
        if (iomanX_lseek(fd, 0, FIO_SEEK_SET) >= 0 &&
            iomanX_read(fd, existing, sizeof(existing)) == (int)sizeof(existing) &&
            memcmp(existing, "PS2ICON3D", 9) == 0) {
            iomanX_close(fd);
            return 0;
        }
    }

    size_t padded = (size + 511u) & ~511u;
    if (padded > APA_ATTR_MAX_SIZE) {
        iomanX_close(fd);
        return -EINVAL;
    }

    uint8_t *tmp = (uint8_t *)calloc(1, padded);
    if (!tmp) {
        iomanX_close(fd);
        return -ENOMEM;
    }
    memcpy(tmp, buf, size);

    if (iomanX_lseek(fd, 0, FIO_SEEK_SET) < 0) {
        free(tmp);
        iomanX_close(fd);
        return -EIO;
    }

    size_t done = 0;
    while (done < padded) {
        size_t chunk = padded - done;
        if (chunk > 65536u)
            chunk = 65536u;
        r = iomanX_write(fd, tmp + done, chunk);
        if (r <= 0) {
            free(tmp);
            iomanX_close(fd);
            return (r < 0) ? r : -EIO;
        }
        done += (size_t)r;
    }

    free(tmp);
    iomanX_close(fd);
    return 1;
}

int apa_read_pwd(uint32_t part_start_lba, uint8_t out_pwd[APA_PWD_SIZE])
{
    hddAtaTransfer_t xfer;
    uint8_t hdr[APA_HEADER_SIZE];
    int r;

    xfer.lba = part_start_lba;
    xfer.size = 2;

    r = iomanX_devctl("hdd0:", HDIOC_READSECTOR, &xfer, sizeof(xfer), hdr, sizeof(hdr));
    if (r < 0)
        return r;

    if (read_u32_le(hdr + 4) != APA_MAGIC)
        return -EINVAL;

    memcpy(out_pwd, hdr + APA_PWD_OFFSET, APA_PWD_SIZE);
    return 0;
}

int apa_write_pwd(uint32_t part_start_lba, const uint8_t pwd[APA_PWD_SIZE], bool overwrite)
{
    hddAtaTransfer_t rxfer;
    uint8_t hdr[APA_HEADER_SIZE];
    int r;

    rxfer.lba = part_start_lba;
    rxfer.size = 2;

    r = iomanX_devctl("hdd0:", HDIOC_READSECTOR, &rxfer, sizeof(rxfer), hdr, sizeof(hdr));
    if (r < 0)
        return r;

    if (read_u32_le(hdr + 4) != APA_MAGIC)
        return -EINVAL;

    if (!overwrite) {
        for (size_t i = 0; i < APA_PWD_SIZE; ++i) {
            if (hdr[APA_PWD_OFFSET + i] != 0)
                return 0;
        }
    }

    memcpy(hdr + APA_PWD_OFFSET, pwd, APA_PWD_SIZE);
    write_u32_le(hdr, apa_header_checksum(hdr));

    size_t xfer_size = sizeof(hddAtaTransfer_t) + APA_HEADER_SIZE;
    hddAtaTransfer_t *wxfer = (hddAtaTransfer_t *)malloc(xfer_size);
    if (!wxfer)
        return -ENOMEM;

    wxfer->lba = part_start_lba;
    wxfer->size = 2;
    memcpy(wxfer->data, hdr, APA_HEADER_SIZE);

    r = iomanX_devctl("hdd0:", HDIOC_WRITESECTOR, wxfer, (unsigned int)xfer_size, NULL, 0);
    free(wxfer);
    if (r < 0)
        return r;

    return 1;
}

int apa_read_attr_parts(const char *part_name, apa_attr_parts_t *out)
{
    char dev[256];
    uint8_t first[512];
    int fd, r;

    memset(out, 0, sizeof(*out));

    snprintf(dev, sizeof(dev), "hdd0:%s", part_name);
    fd = iomanX_open(dev, FIO_O_RDONLY);
    if (fd < 0)
        return fd;

    if (iomanX_lseek(fd, 0, FIO_SEEK_SET) < 0) {
        iomanX_close(fd);
        return -EIO;
    }

    r = iomanX_read(fd, first, sizeof(first));
    if (r < (int)sizeof(first)) {
        iomanX_close(fd);
        return (r < 0) ? r : -EIO;
    }

    if (memcmp(first, "PS2ICON3D", 9) != 0) {
        iomanX_close(fd);
        return 0;
    }

    out->version = read_u32_le(first + 12);

    uint32_t list_off = read_u32_le(first + 16 + 2 * 8);
    uint32_t list_sz = read_u32_le(first + 16 + 2 * 8 + 4);

    for (size_t i = 0; i < APA_ATTR_SLOT_COUNT; ++i) {
        uint32_t off = read_u32_le(first + 16 + i * 8);
        uint32_t sz = read_u32_le(first + 16 + i * 8 + 4);
        if (sz == 0 || (uint64_t)off + (uint64_t)sz > APA_ATTR_MAX_SIZE)
            continue;
        if (i == 3 && off == list_off && sz == list_sz)
            continue; /* deleteIcon shares listIcon */

        uint32_t base = off & ~511u;
        uint32_t delta = off & 511u;
        size_t read_len = ((size_t)delta + (size_t)sz + 511u) & ~511u;
        if ((uint64_t)base + read_len > APA_ATTR_MAX_SIZE)
            continue;

        uint8_t *tmp = (uint8_t *)malloc(read_len);
        if (!tmp) {
            apa_attr_parts_free(out);
            iomanX_close(fd);
            return -ENOMEM;
        }

        if (iomanX_lseek(fd, (int)base, FIO_SEEK_SET) < 0) {
            free(tmp);
            apa_attr_parts_free(out);
            iomanX_close(fd);
            return -EIO;
        }

        size_t done = 0;
        while (done < read_len) {
            size_t chunk = read_len - done;
            if (chunk > 65536u)
                chunk = 65536u;
            r = iomanX_read(fd, tmp + done, chunk);
            if (r <= 0) {
                free(tmp);
                apa_attr_parts_free(out);
                iomanX_close(fd);
                return (r < 0) ? r : -EIO;
            }
            done += (size_t)r;
        }

        uint8_t *slot_buf = (uint8_t *)malloc(sz);
        if (!slot_buf) {
            free(tmp);
            apa_attr_parts_free(out);
            iomanX_close(fd);
            return -ENOMEM;
        }
        memcpy(slot_buf, tmp + delta, sz);
        free(tmp);

        out->data[i] = slot_buf;
        out->size[i] = sz;
    }

    iomanX_close(fd);
    return 1;
}

int apa_write_attr_parts(const char *part_name, const apa_attr_parts_t *parts, bool overwrite)
{
    uint32_t offs[APA_ATTR_SLOT_COUNT] = {0};
    uint32_t sizes[APA_ATTR_SLOT_COUNT] = {0};
    bool copy_slot[APA_ATTR_SLOT_COUNT] = {false};
    size_t cur = 0x200u;

    for (size_t i = 0; i < 3; ++i) {
        if (parts->data[i] && parts->size[i] > 0) {
            offs[i] = (uint32_t)cur;
            sizes[i] = (uint32_t)parts->size[i];
            copy_slot[i] = true;
            cur += (parts->size[i] + 511u) & ~511u;
        }
    }

    /* Slot 3: deleteIcon (deduplicate against listIcon or default to listIcon) */
    if (parts->data[3] && parts->size[3] > 0) {
        if (parts->data[2] && parts->size[3] == parts->size[2] &&
            memcmp(parts->data[3], parts->data[2], parts->size[3]) == 0) {
            offs[3] = offs[2];
            sizes[3] = sizes[2];
        } else {
            offs[3] = (uint32_t)cur;
            sizes[3] = (uint32_t)parts->size[3];
            copy_slot[3] = true;
            cur += (parts->size[3] + 511u) & ~511u;
        }
    } else if (parts->data[2] && parts->size[2] > 0) {
        offs[3] = offs[2];
        sizes[3] = sizes[2];
    }

    /* Slot 4: elf (optional PATINFO) */
    if (parts->data[4] && parts->size[4] > 0) {
        size_t aligned4 = (parts->size[4] + 511u) & ~511u;
        if (cur < 0x110000u && 0x110000u + aligned4 <= APA_ATTR_MAX_SIZE)
            cur = 0x110000u;
        offs[4] = (uint32_t)cur;
        sizes[4] = (uint32_t)parts->size[4];
        copy_slot[4] = true;
        cur += aligned4;
    }

    /* Slot 5: ioprp (optional PATINFO) */
    if (parts->data[5] && parts->size[5] > 0) {
        offs[5] = (uint32_t)cur;
        sizes[5] = (uint32_t)parts->size[5];
        copy_slot[5] = true;
        cur += (parts->size[5] + 511u) & ~511u;
    }

    if (cur > APA_ATTR_MAX_SIZE)
        return -ENOSPC;

    uint8_t *blob = (uint8_t *)calloc(1, cur);
    if (!blob)
        return -ENOMEM;

    memcpy(blob, "PS2ICON3D", 9);
    write_u32_le(blob + 12, parts->version);
    for (size_t i = 0; i < APA_ATTR_SLOT_COUNT; ++i) {
        write_u32_le(blob + 16 + i * 8, offs[i]);
        write_u32_le(blob + 16 + i * 8 + 4, sizes[i]);
        if (copy_slot[i])
            memcpy(blob + offs[i], parts->data[i], sizes[i]);
    }

    int r = apa_write_attr(part_name, blob, cur, overwrite);
    free(blob);
    return r;
}
