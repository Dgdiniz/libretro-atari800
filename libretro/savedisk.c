/* What a game writes on its disks.
 *
 * The disk files the player gave are never written. The first time a game
 * writes on one the disk is copied, and the drive goes on in the copy, a file
 * in the temporary folder while the core runs. What is kept is what the game
 * changed, "disks/<hash>-<size>.a8d" in the save directory, about a second
 * after its last write and as the game closes.
 *
 * That file is named after the bytes of the disk's own file, so it follows the
 * disk under any name and is never laid over another one. It says "A8D1", the
 * size of the disk's file, the size of the image now (formatting a disk can
 * change it) and the size of a block, four bytes each, low byte first; then,
 * in order, the number of each block that is not the disk's and its bytes. The
 * same changes are always the same file. */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <direct.h>
#define make_folder(path) _mkdir(path)
#else
#define make_folder(path) mkdir(path, 0755)
#endif

#include "libretro.h"

#include "savedisk.h"

extern retro_log_printf_t log_cb;

#define PATH_SIZE   1200
#define BLOCK       512
#define MAGIC       0x31443841UL /* "A8D1" */
/* 65,535 sectors of 256 bytes and a header is the largest disk there is. */
#define DISK_MAX    (17UL * 1024 * 1024)
/* In frames: what was written is kept after a second with no more of it, and
 * every five seconds while a game goes on writing. */
#define QUIET       60
#define WAIT        300

struct save_disk
{
    struct save_disk *next;
    uint64_t hash;          /* of the bytes of the disk's file */
    uint32_t size;
    unsigned twin;          /* 1, or its place among disks of the same bytes */
    bool looked;            /* for what an earlier session kept */
    bool damaged;           /* and it does not open */
    bool copied;            /* its copy is there */
    bool unkept;            /* written since it was last kept */
    char path[PATH_SIZE];   /* the disk's file */
    char copy[PATH_SIZE];
    char kept[PATH_SIZE];
};

static struct save_disk *disks;
static char kept_folder[PATH_SIZE];
static char work_folder[PATH_SIZE];
static bool begun;          /* the machine's first frame has come */
static bool written;
static unsigned quiet;
static unsigned waited;

void savedisk_set_directories(const char *save_directory, const char *work_directory)
{
    kept_folder[0] = work_folder[0] = '\0';
    if (!save_directory || !*save_directory)
        return;
    snprintf(kept_folder, sizeof(kept_folder), "%s/disks", save_directory);
    snprintf(work_folder, sizeof(work_folder), "%s", work_directory);
}

static bool put32(FILE *f, uint32_t v)
{
    uint8_t b[4];
    b[0] = (uint8_t)v;
    b[1] = (uint8_t)(v >> 8);
    b[2] = (uint8_t)(v >> 16);
    b[3] = (uint8_t)(v >> 24);
    return fwrite(b, 1, 4, f) == 4;
}

static bool get32(FILE *f, uint32_t *v)
{
    uint8_t b[4];
    if (fread(b, 1, 4, f) != 4)
        return false;
    *v = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    return true;
}

/* A file whole, or NULL: one that is not there, is empty, or is longer than
 * any disk. */
static uint8_t *read_file(const char *path, uint32_t *size)
{
    uint8_t *bytes = NULL;
    long length;
    FILE *f = fopen(path, "rb");

    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) == 0 && (length = ftell(f)) > 0 && (unsigned long)length <= DISK_MAX
        && fseek(f, 0, SEEK_SET) == 0 && (bytes = (uint8_t *)malloc((size_t)length)))
    {
        *size = (uint32_t)length;
        if (fread(bytes, 1, *size, f) != *size)
        {
            free(bytes);
            bytes = NULL;
        }
    }
    fclose(f);
    return bytes;
}

static bool write_file(const char *path, const uint8_t *bytes, uint32_t size)
{
    FILE *f = fopen(path, "wb");
    bool ok = f && fwrite(bytes, 1, size, f) == size;
    if (f && fclose(f) != 0)
        ok = false;
    return ok;
}

static uint32_t block_length(uint32_t index, uint32_t size)
{
    uint32_t left = size - index * BLOCK;
    return left < BLOCK ? left : BLOCK;
}

/* The disk with what was kept of it laid over, or NULL for a file that does
 * not read whole: its blocks in order, none past the end of the image, and
 * nothing cut short or left over. Where the image is longer than the disk the
 * blocks past its end have to be there. */
static uint8_t *changed_image(const struct save_disk *d, FILE *f, uint32_t *size)
{
    uint32_t magic, given, now, length, index, own, next = 0;
    uint8_t *disk = NULL, *image = NULL;
    int c;

    if (!get32(f, &magic) || !get32(f, &given) || !get32(f, &now) || !get32(f, &length)
        || magic != MAGIC || given != d->size || length != BLOCK || !now || now > DISK_MAX)
        return NULL;
    if (!(disk = read_file(d->path, &own)) || own != given || !(image = (uint8_t *)calloc(now, 1)))
        goto bad;
    memcpy(image, disk, given < now ? given : now);
    while ((c = getc(f)) != EOF)
    {
        ungetc(c, f);
        if (!get32(f, &index) || index < next || index > (now - 1) / BLOCK
            || (index > next && index * BLOCK > given)
            || fread(image + index * BLOCK, 1, block_length(index, now), f) != block_length(index, now))
            goto bad;
        next = index + 1;
    }
    if (now > given && next * BLOCK < now)
        goto bad;
    free(disk);
    *size = now;
    return image;
bad:
    free(disk);
    free(image);
    return NULL;
}

static void look_for_kept(struct save_disk *d)
{
    uint8_t *image;
    uint32_t size;
    FILE *f = fopen(d->kept, "rb");

    d->looked = true;
    if (!f)
        return;
    image = changed_image(d, f, &size);
    fclose(f);
    make_folder(work_folder);
    if (image && write_file(d->copy, image, size))
        d->copied = true;
    else
    {
        d->damaged = true;
        remove(d->copy);
        if (log_cb)
            log_cb(RETRO_LOG_ERROR, "%s is not what a game wrote on this disk: "
                   "it is left as it is, and the disk is write-protected.\n", d->kept);
    }
    free(image);
}

/* Beside the old file and then in its place, so that one cut short leaves the
 * old one. A copy that is the disk again, or still, is kept only over what was
 * kept before. */
static bool write_changes(const struct save_disk *d)
{
    char fresh[PATH_SIZE + 4];
    uint32_t given = 0, now = 0, index, blocks;
    uint8_t *disk  = read_file(d->path, &given);
    uint8_t *image = read_file(d->copy, &now);
    FILE *f        = NULL;
    bool ok        = disk && image && given == d->size;

    if (ok && now == given && !memcmp(disk, image, now) && !(f = fopen(d->kept, "rb")))
    {
        free(disk);
        free(image);
        return true;
    }
    if (f)
        fclose(f);
    snprintf(fresh, sizeof(fresh), "%s.new", d->kept);
    make_folder(kept_folder);
    if (ok && (f = fopen(fresh, "wb")))
    {
        ok = put32(f, MAGIC) && put32(f, given) && put32(f, now) && put32(f, BLOCK);
        blocks = (now + BLOCK - 1) / BLOCK;
        for (index = 0; ok && index < blocks; index++)
        {
            uint32_t at     = index * BLOCK;
            uint32_t length = block_length(index, now);
            if (at + length > given || memcmp(disk + at, image + at, length))
                ok = put32(f, index) && fwrite(image + at, 1, length, f) == length;
        }
        if (fclose(f) != 0)
            ok = false;
        if (ok)
        {
            remove(d->kept);
            ok = rename(fresh, d->kept) == 0;
        }
        if (!ok)
            remove(fresh);
    }
    else
        ok = false;
    free(disk);
    free(image);
    return ok;
}

static struct save_disk *known(const char *path)
{
    struct save_disk *d;

    for (d = disks; path && d; d = d->next)
        if (!strcmp(d->path, path))
            return d;
    return NULL;
}

/* The disk of this file, met now or before; NULL for a file that cannot be
 * read, or with no save directory. */
static struct save_disk *meet(const char *path)
{
    struct save_disk *d = known(path), **last;
    char name[64];
    uint8_t *bytes;
    uint32_t i;

    if (d || !kept_folder[0] || !path || strlen(path) >= PATH_SIZE)
        return d;
    if (!(d = (struct save_disk *)calloc(1, sizeof(*d))))
        return NULL;
    if (!(bytes = read_file(path, &d->size)))
    {
        free(d);
        return NULL;
    }
    d->hash = 0xcbf29ce484222325ULL;    /* FNV-1a */
    for (i = 0; i < d->size; i++)
        d->hash = (d->hash ^ bytes[i]) * 0x100000001b3ULL;
    free(bytes);
    d->twin = 1;
    for (last = &disks; *last; last = &(*last)->next)
        if ((*last)->hash == d->hash && (*last)->size == d->size)
            d->twin++;
    snprintf(name, sizeof(name), "%08lx%08lx-%lu", (unsigned long)(d->hash >> 32),
             (unsigned long)(d->hash & 0xffffffffUL), (unsigned long)d->size);
    if (d->twin > 1)
        snprintf(name + strlen(name), sizeof(name) - strlen(name), "-%u", d->twin);
    strcpy(d->path, path);
    if (snprintf(d->copy, sizeof(d->copy), "%s/%s.img", work_folder, name) >= (int)sizeof(d->copy)
        || snprintf(d->kept, sizeof(d->kept), "%s/%s.a8d", kept_folder, name) >= (int)sizeof(d->kept))
    {
        free(d);
        return NULL;
    }
    *last = d;
    /* One a session that never closed left there. */
    remove(d->copy);
    if (begun)
        look_for_kept(d);
    return d;
}

bool savedisk_covers(const char *disk)
{
    return meet(disk) != NULL;
}

bool savedisk_is_damaged(const char *disk)
{
    struct save_disk *d = known(disk);
    return d && d->damaged;
}

const char *savedisk_copy(const char *disk)
{
    struct save_disk *d = meet(disk);
    return d && d->copied ? d->copy : NULL;
}

const char *savedisk_make_copy(const char *disk)
{
    struct save_disk *d = meet(disk);
    uint8_t *bytes;
    uint32_t size;

    if (!d || d->damaged)
        return NULL;
    if (!d->copied && (bytes = read_file(d->path, &size)))
    {
        make_folder(work_folder);
        d->copied = write_file(d->copy, bytes, size);
        free(bytes);
    }
    return d->copied ? d->copy : NULL;
}

void savedisk_bring_back(void)
{
    struct save_disk *d;

    begun = true;
    for (d = disks; d; d = d->next)
        if (!d->looked)
            look_for_kept(d);
}

void savedisk_written(const char *disk)
{
    struct save_disk *d = known(disk);

    if (!d || !d->copied)
        return;
    d->unkept = true;
    written   = true;
    quiet     = 0;
}

bool savedisk_due(void)
{
    if (!written)
        return false;
    quiet++;
    waited++;
    return quiet >= QUIET || waited >= WAIT;
}

bool savedisk_store(void)
{
    struct save_disk *d;
    bool ok = true;

    written = false;
    quiet   = 0;
    waited  = 0;
    for (d = disks; d; d = d->next)
    {
        if (!d->unkept)
            continue;
        if (write_changes(d))
            d->unkept = false;
        else
            ok = false;
    }
    return ok;
}

void savedisk_reset(void)
{
    savedisk_store();
    while (disks)
    {
        struct save_disk *next = disks->next;
        remove(disks->copy);
        free(disks);
        disks = next;
    }
    begun = false;
}
