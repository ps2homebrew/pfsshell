#include "apa_meta.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "iomanX_port.h"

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
