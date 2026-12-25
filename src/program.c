/* SPDX-License-Identifier: GPL-3.0-only */
#include "program.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define HEAD 0x4000u
#define READ_SIZE (16 * PROGRAM_BLOCK)

static uint32_t crc32(const unsigned char *data, size_t size, const uint32_t table[256])
{
    uint32_t crc = 0xffffffffu;
    while (size--)
        crc = crc >> 8 ^ table[(crc ^ *data++) & 255];
    return ~crc;
}
/* n bytes of the head at an offset that comes from the file. */
static uint64_t get(const unsigned char *head, uint64_t at, unsigned n)
{
    uint64_t value = 0;
    if (at <= HEAD - n)
        memcpy(&value, head + at, n);
    return value;
}
static int read_all(int fd, uint64_t at, void *data, size_t size)
{
    for (size_t done = 0; done < size;)
    {
        ssize_t n = pread(fd, (char *)data + done, size - done, (off_t)(at + done));
        if (n <= 0)
            return -1;
        done += (size_t)n;
    }
    return 0;
}
/* Where the file keeps part number index of the program. */
static int place_of(const unsigned char *head, uint64_t elf, unsigned index, uint64_t header, uint64_t *at)
{
    if (!elf)
    {
        *at = get(head, header + 8, 8);
        return 0;
    }
    int found = -1;
    for (uint64_t entry = 32; entry < elf; entry += 32)
    {
        uint64_t flags = get(head, entry, 8);
        if (!(flags & 0x800) || (flags >> 20 & 0xfff) != index)
            continue;
        *at = get(head, entry + 8, 8);
        found = flags & 0xa ? -1 : 0; /* encrypted or compressed */
    }
    return found;
}
int program_compare(const char *path, ProgramResult *out)
{
    static const unsigned char fake[4] = {0x54, 0x14, 0xf5, 0xee}, retail[4] = {0x4f, 0x15, 0x3d, 0x1d}, elf_magic[4] = {0x7f, 'E', 'L', 'F'};
    uint32_t table[256];
    unsigned part = 0, of_original = 0;
    int result = -1;
    memset(out, 0, sizeof(*out));
    int fd = open(path, O_RDONLY);
    unsigned char *head = malloc(HEAD + READ_SIZE), *data = head + HEAD;
    if (fd < 0 || !head || read_all(fd, 0, head, HEAD))
        goto done;
    for (uint32_t i = 0; i < 256; i++)
    {
        table[i] = i;
        for (int bit = 0; bit < 8; bit++)
            table[i] = table[i] >> 1 ^ (table[i] & 1 ? 0xedb88320u : 0);
    }
    uint64_t elf = !memcmp(head, fake, 4) || !memcmp(head, retail, 4) ? 32 + 32 * get(head, 0x18, 2) : 0;
    if (elf > HEAD - 64 || memcmp(head + elf, elf_magic, 4))
        goto done;
    uint64_t headers = elf + get(head, elf + 0x20, 8), count = get(head, elf + 0x38, 2), at = 0;
    if (headers > HEAD || count * 56 > HEAD - headers)
        goto done;
    for (unsigned i = 0; i < count; i++)
    {
        uint64_t header = headers + 56 * i, size = get(head, header + 32, 8);
        if (get(head, header, 4) != 1 || !get(head, header + 4, 4) || !size)
            continue;
        const ProgramPart *clean = &clean_program.parts[part];
        if (part++ >= clean_program.count || clean->address != get(head, header + 16, 8) || clean->size != size || place_of(head, elf, i, header, &at))
            goto done;
        for (uint64_t from = 0; from < size; from += READ_SIZE)
        {
            size_t length = size - from < READ_SIZE ? (size_t)(size - from) : READ_SIZE;
            if (read_all(fd, at + from, data, length))
                goto done;
            for (size_t b = 0; b < length; b += PROGRAM_BLOCK, out->blocks++)
            {
                if (crc32(data + b, length - b < PROGRAM_BLOCK ? length - b : PROGRAM_BLOCK, table) == clean->crc[(from + b) / PROGRAM_BLOCK])
                    continue;
                if (!out->differ++)
                    out->first = clean->address + from + b;
                for (unsigned i = 0; i < clean_program.originals; i++)
                    of_original += clean_program.original[i] == out->blocks;
            }
        }
    }
    result = part == clean_program.count ? 0 : -1;
    out->original = out->differ && out->differ == of_original && of_original == clean_program.originals;
done:
    free(head);
    if (fd >= 0)
        close(fd);
    return result;
}
