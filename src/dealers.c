/* SPDX-License-Identifier: GPL-3.0-only */
#include "dealers.h"
#include "config.h"

#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

/* Lists that Offline Mode wrote earlier, all of them with other prices. */
static const struct
{
    size_t size;
    uint64_t checksum;
} earlier[] = {
    {183925, 0xd34f7ac8d82c100dull}, /* GT7Patcher, every version */
};
#define LARGEST (4u << 20) /* a file beyond this is not looked at: no start waits for it */

/* Cut off, empty or full of zeros: no whole {...}. */
static int is_broken(const char *text, size_t size)
{
    unsigned depth = 0;
    int in_string = 0;
    for (size_t i = 0; i < size; i++)
    {
        char c = text[i];
        if (in_string)
        {
            if (c == '\\')
                i++;
            else if (c == '"')
                in_string = 0;
        }
        else if (c == '"')
            in_string = 1;
        else if (c == '{' || c == '[')
            depth++;
        else if (c == '}' || c == ']')
        {
            if (!depth)
                return 1;
            if (!--depth)
                return 0; /* what stands behind the end is up to GT7 */
        }
    }
    return 1;
}
const char *dealers_prepare(void)
{
    int file = open(DEALERS_FILE, O_RDONLY);
    if (file < 0)
        return errno == ENOENT ? NULL : "Dealers: the list cannot be opened";
    struct stat st;
    char *text = !fstat(file, &st) && S_ISREG(st.st_mode) && st.st_size <= LARGEST ? malloc((size_t)st.st_size + 1) : NULL;
    size_t size = 0;
    ssize_t n = 1;
    while (text && size < (size_t)st.st_size && (n = read(file, text + size, (size_t)st.st_size - size)) > 0)
        size += (size_t)n;
    close(file);
    if (!text || n <= 0)
    {
        free(text);
        return "Dealers: the list cannot be read";
    }
    int old = 0, broken = is_broken(text, size);
    for (size_t i = 0; i < sizeof(earlier) / sizeof(earlier[0]); i++)
        old |= size == earlier[i].size && site_checksum((const unsigned char *)text, size) == earlier[i].checksum;
    free(text);
    if (old)
        return unlink(DEALERS_FILE) ? "Dealers: the list with the old prices cannot be deleted" : "Dealers: list with the old prices deleted, GT7 writes the new one";
    if (broken)
        return rename(DEALERS_FILE, DEALERS_FILE ".invalid") ? "Dealers: the broken list cannot be moved" : "Dealers: broken list moved to .invalid, GT7 writes a new one";
    return NULL;
}
