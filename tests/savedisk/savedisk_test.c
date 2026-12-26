/* Tests for libretro/savedisk.c: what is kept of what a game writes on a disk,
 * when, how it is laid back, and what is done with a file that is not whole. */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#include "libretro.h"
#include "savedisk.h"

#define DISK 92176          /* 720 sectors of 128 bytes and the header */

static int failures;
static int log_errors;

#define CHECK(x) do { if (!(x)) { failures++; \
    fprintf(stderr, "%s:%d: failed: %s\n", __FILE__, __LINE__, #x); } } while (0)

static void RETRO_CALLCONV log_line(enum retro_log_level level, const char *fmt, ...)
{
    (void)fmt;
    if (level == RETRO_LOG_ERROR)
        log_errors++;
}
retro_log_printf_t log_cb = log_line;

static char tmpdir[300];

static const char *at(const char *name)
{
    static char buf[8][700];
    static int which;
    which = (which + 1) & 7;
    snprintf(buf[which], sizeof(buf[which]), "%s/%s", tmpdir, name);
    return buf[which];
}

static void put(const char *path, const void *data, size_t len)
{
    FILE *f = fopen(path, "wb");
    CHECK(f && fwrite(data, 1, len, f) == len);
    if (f)
        fclose(f);
}

static uint8_t *get(const char *path, size_t *len)
{
    FILE *f = fopen(path, "rb");
    uint8_t *p;

    *len = 0;
    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    *len = (size_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    p = malloc(*len + 1);
    CHECK(fread(p, 1, *len, f) == *len);
    fclose(f);
    return p;
}

static bool is(const char *path, const void *data, size_t len)
{
    size_t got;
    uint8_t *p = path ? get(path, &got) : NULL;
    bool same  = p && got == len && !memcmp(p, data, len);
    free(p);
    return same;
}

static bool there(const char *path) { struct stat st; return stat(path, &st) == 0; }

static uint8_t disk[DISK];

/* What is kept of a disk: by its bytes. */
static const char *kept_name(const char *saves, const uint8_t *data, size_t len, const char *twin)
{
    static char name[4][900];
    static int which;
    uint64_t hash = 0xcbf29ce484222325ULL;
    size_t i;
    which = (which + 1) & 3;
    for (i = 0; i < len; i++)
        hash = (hash ^ data[i]) * 0x100000001b3ULL;
    snprintf(name[which], sizeof(name[which]), "%s/%s/disks/%08lx%08lx-%lu%s.a8d", tmpdir, saves,
             (unsigned long)(hash >> 32), (unsigned long)(hash & 0xffffffffUL), (unsigned long)len, twin);
    return name[which];
}

static void session(const char *saves)
{
    char work[700];
    savedisk_reset();
    mkdir(at(saves), 0755);
    snprintf(work, sizeof(work), "%s/TEMP", at(saves));
    savedisk_set_directories(at(saves), work);
}

/* Writes at a place of the disk's copy, as a drive does. */
static void game_writes(const char *name, long where, const void *data, size_t len)
{
    const char *copy = savedisk_make_copy(name);
    FILE *f          = copy ? fopen(copy, "rb+") : NULL;
    CHECK(f && fseek(f, where, SEEK_SET) == 0 && fwrite(data, 1, len, f) == len);
    if (f)
        fclose(f);
    savedisk_written(name);
}

static void test_which_disks(void)
{
    savedisk_set_directories(NULL, "x");
    put(at("game.atr"), disk, DISK);
    CHECK(!savedisk_covers(at("game.atr")) && !savedisk_copy(at("game.atr")));
    CHECK(!savedisk_make_copy(at("game.atr")) && !savedisk_is_damaged(at("game.atr")));
    session("which");
    CHECK(savedisk_covers(at("game.atr")) && !savedisk_copy(at("game.atr")));
    CHECK(!savedisk_covers(at("missing.atr")) && !savedisk_covers(NULL));
    put(at("empty.atr"), disk, 0);
    CHECK(!savedisk_covers(at("empty.atr")));
}

static void test_kept_and_laid_back(void)
{
    uint8_t now[DISK], *first, *again;
    size_t len, len_again;

    session("one");
    savedisk_bring_back();
    CHECK(!savedisk_copy(at("game.atr")) && savedisk_store());
    CHECK(!there(kept_name("one", disk, DISK, "")));
    /* The same bytes written again change nothing, and leave nothing. */
    game_writes(at("game.atr"), 1000, disk + 1000, 128);
    CHECK(savedisk_store() && !there(kept_name("one", disk, DISK, "")));

    memcpy(now, disk, DISK);
    memset(now + 50000, 0x5a, 128);     /* in one block */
    memset(now + DISK - 5, 0x77, 5);    /* and in the last, a short one */
    game_writes(at("game.atr"), 50000, now + 50000, 128);
    game_writes(at("game.atr"), DISK - 5, now + DISK - 5, 5);
    CHECK(is(savedisk_copy(at("game.atr")), now, DISK));
    CHECK(savedisk_store());
    first = get(kept_name("one", disk, DISK, ""), &len);
    CHECK(first && len == 16 + 4 + 512 + 4 + DISK % 512);
    CHECK(is(at("game.atr"), disk, DISK));

    /* The next session has it on its first frame, under another name too. */
    put(at("renamed.atr"), disk, DISK);
    session("one");
    CHECK(savedisk_covers(at("renamed.atr")) && !savedisk_copy(at("renamed.atr")));
    savedisk_bring_back();
    CHECK(is(savedisk_copy(at("renamed.atr")), now, DISK));
    savedisk_written(at("renamed.atr"));
    CHECK(savedisk_store());
    again = get(kept_name("one", disk, DISK, ""), &len_again);
    CHECK(again && len == len_again && !memcmp(first, again, len));

    /* A disk met after the first frame has its own at once; another disk has
     * nothing of it. */
    session("one");
    savedisk_bring_back();
    CHECK(is(savedisk_copy(at("game.atr")), now, DISK));
    now[7] ^= 1;
    put(at("other.atr"), now, DISK);
    CHECK(savedisk_covers(at("other.atr")) && !savedisk_copy(at("other.atr")));

    /* What was put back as the disk was is kept as that. */
    game_writes(at("game.atr"), 0, disk, DISK);
    CHECK(savedisk_store());
    session("one");
    savedisk_bring_back();
    CHECK(is(savedisk_copy(at("game.atr")), disk, DISK));
    free(first);
    free(again);
}

/* Formatting a disk can leave it longer or shorter than the player's file. */
static void test_formatted(void)
{
    static uint8_t longer[DISK * 2];
    uint8_t shorter[5000];
    size_t i;

    for (i = 0; i < sizeof(longer); i++)
        longer[i] = (uint8_t)(i / 700);
    memset(shorter, 3, sizeof(shorter));
    session("format");
    savedisk_bring_back();
    put(savedisk_make_copy(at("game.atr")), longer, sizeof(longer));
    savedisk_written(at("game.atr"));
    session("format");
    savedisk_bring_back();
    CHECK(is(savedisk_copy(at("game.atr")), longer, sizeof(longer)));
    put(savedisk_make_copy(at("game.atr")), shorter, sizeof(shorter));
    savedisk_written(at("game.atr"));
    session("format");
    savedisk_bring_back();
    CHECK(is(savedisk_copy(at("game.atr")), shorter, sizeof(shorter)));
}

static void check_damaged(const char *name, const void *data, size_t len)
{
    put(name, data, len);
    session("bad");
    log_errors = 0;
    CHECK(savedisk_covers(at("game.atr")) && !savedisk_is_damaged(at("game.atr")));
    savedisk_bring_back();
    CHECK(savedisk_is_damaged(at("game.atr")) && log_errors == 1);
    CHECK(!savedisk_copy(at("game.atr")) && !savedisk_make_copy(at("game.atr")));
    savedisk_written(at("game.atr"));
    CHECK(savedisk_store());
    savedisk_reset();
    CHECK(is(name, data, len));
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void test_damaged(void)
{
    char name[900];
    uint8_t *good, *bad;
    size_t len;
    uint32_t i;

    session("bad");
    strcpy(name, kept_name("bad", disk, DISK, ""));
    savedisk_bring_back();
    game_writes(at("game.atr"), 2000, "saved", 5);
    game_writes(at("game.atr"), 60000, "saved", 5);
    savedisk_reset();
    good = get(name, &len);
    CHECK(good && len == 16 + 2 * 516);
    bad = malloc(len + 600 + DISK);

    for (i = 1; i < len; i += 37)               /* cut short, anywhere */
        if (i != 16 && i != 16 + 516)
            check_damaged(name, good, i);
    check_damaged(name, good, 0);
    memcpy(bad, good, len); bad[len] = 0;
    check_damaged(name, bad, len + 1);          /* and a byte too many */
    memcpy(bad, good, len); bad[0] ^= 1;
    check_damaged(name, bad, len);              /* another program's */
    memcpy(bad, good, len); put32(bad + 4, DISK + 1);
    check_damaged(name, bad, len);              /* another disk's */
    memcpy(bad, good, len); put32(bad + 8, 0);
    check_damaged(name, bad, len);              /* no size */
    put32(bad + 8, 18UL * 1024 * 1024);
    check_damaged(name, bad, len);              /* no such disk */
    memcpy(bad, good, len); put32(bad + 12, 256);
    check_damaged(name, bad, len);              /* blocks of another size */
    memcpy(bad, good, len); put32(bad + 16 + 516, 1);
    check_damaged(name, bad, len);              /* out of order */
    put32(bad + 16 + 516, (DISK - 1) / 512 + 1);
    check_damaged(name, bad, len);              /* past the end */
    memcpy(bad, good, len); put32(bad + 8, DISK + 5000);
    check_damaged(name, bad, len);              /* longer, its end missing */
    memcpy(bad, good, 16); put32(bad + 8, DISK + 5000);
    for (len = 16, i = DISK / 512; i <= (DISK + 5000 - 1) / 512; i++)
    {
        uint32_t left = DISK + 5000 - i * 512;
        if (i == DISK / 512 + 3)                /* or a piece of it */
            continue;
        put32(bad + len, i);
        memset(bad + len + 4, 1, 512);
        len += 4 + (left < 512 ? left : 512);
    }
    check_damaged(name, bad, len);

    /* Whole again, it is read. */
    len = 16 + 2 * 516;
    put(name, good, len);
    session("bad");
    log_errors = 0;
    CHECK(savedisk_covers(at("game.atr")));
    savedisk_bring_back();
    CHECK(savedisk_copy(at("game.atr")) && !savedisk_is_damaged(at("game.atr")) && !log_errors);
    free(good);
    free(bad);
}

static void test_twins(void)
{
    static const uint8_t blank[4096];
    uint8_t a[4096] = { 0 }, b[4096] = { 0 };

    session("twins");
    put(at("data a.atr"), blank, sizeof(blank));
    put(at("data b.atr"), blank, sizeof(blank));
    CHECK(savedisk_covers(at("data a.atr")) && savedisk_covers(at("data b.atr")));
    savedisk_bring_back();
    a[100] = 1;
    b[100] = 2;
    game_writes(at("data b.atr"), 100, b + 100, 1);
    game_writes(at("data a.atr"), 100, a + 100, 1);
    CHECK(savedisk_store());
    CHECK(there(kept_name("twins", blank, sizeof(blank), "")));
    CHECK(there(kept_name("twins", blank, sizeof(blank), "-2")));
    session("twins");
    CHECK(savedisk_covers(at("data a.atr")) && savedisk_covers(at("data b.atr")));
    savedisk_bring_back();
    CHECK(is(savedisk_copy(at("data a.atr")), a, sizeof(a)));
    CHECK(is(savedisk_copy(at("data b.atr")), b, sizeof(b)));
}

static int frames_until_due(void)
{
    int frames = 1;
    while (!savedisk_due() && frames < 10000)
        frames++;
    return frames;
}

static void test_when(void)
{
    char copy[900];
    int i;

    session("when");
    savedisk_bring_back();
    for (i = 0; i < 1000; i++)
        CHECK(!savedisk_due());
    savedisk_written(at("game.atr"));       /* never met, and no copy of it */
    savedisk_written(NULL);
    CHECK(!savedisk_due());
    game_writes(at("game.atr"), 0, "x", 1);
    CHECK(frames_until_due() == 60);
    CHECK(savedisk_store());
    for (i = 0; i < 1000; i++)
        CHECK(!savedisk_due());
    /* A game that never stops writing is kept too. */
    for (i = 1; i < 10000; i++)
    {
        game_writes(at("game.atr"), 0, "y", 1);
        if (savedisk_due())
            break;
    }
    CHECK(i == 300);
    /* What cannot be kept says so, and is tried again. */
    strcpy(copy, savedisk_copy(at("game.atr")));
    remove(copy);
    CHECK(!savedisk_store());
    put(copy, disk, DISK - 512);
    CHECK(savedisk_store() && there(kept_name("when", disk, DISK, "")));
}

int main(int argc, char **argv)
{
    int i;

    snprintf(tmpdir, sizeof(tmpdir), "%s", argc > 1 ? argv[1] : ".");
    for (i = 0; i < DISK; i++)
        disk[i] = (uint8_t)(i * 7 + i / 512);
    test_which_disks();
    test_kept_and_laid_back();
    test_formatted();
    test_damaged();
    test_twins();
    test_when();
    savedisk_reset();
    if (failures)
    {
        fprintf(stderr, "savedisk_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("savedisk_test: all checks passed\n");
    return 0;
}
