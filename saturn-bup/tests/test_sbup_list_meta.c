/*
 * tests/test_sbup_list_meta.c — coverage for sbup_list and sbup_write_ex.
 *
 * Each test gets a fresh tmpdir under /tmp via the same setup pattern as
 * test_sbup_roundtrip.c, so runs are independent and the user's real
 * ~/.lobby_bup is never touched.
 */

#define _DEFAULT_SOURCE  /* mkdtemp on glibc */

#include <saturn_test/test.h>
#include <saturn_bup.h>
#include <saturn_bup/host.h>
#include <saturn_bup/pal.h>

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>

/* ---------------------------------------------------------------------------
 * Per-test tmpdir. Same shape as the roundtrip suite.
 * ------------------------------------------------------------------------- */

static char g_tmpdir[256];

static const char* fresh_tmpdir(void) {
    snprintf(g_tmpdir, sizeof(g_tmpdir), "/tmp/sbup-list-XXXXXX");
    if (!mkdtemp(g_tmpdir)) g_tmpdir[0] = '\0';
    return g_tmpdir;
}

static void rm_rf_dir(const char* path) {
    DIR* d = opendir(path);
    if (!d) return;
    struct dirent* e;
    while ((e = readdir(d)) != NULL) {
        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0) continue;
        char p[1024];
        snprintf(p, sizeof(p), "%s/%s", path, e->d_name);
        unlink(p);
    }
    closedir(d);
    rmdir(path);
}

static void setup(void) {
    const char* dir = fresh_tmpdir();
    sbup_host_set_basedir(dir);
    sbup_register_host_pal();
}

static void teardown(void) {
    sbup_install_pal(NULL);
    if (g_tmpdir[0]) rm_rf_dir(g_tmpdir);
    sbup_host_set_basedir(NULL);
    g_tmpdir[0] = '\0';
}

SATURN_TEST_FIXTURE(setup, teardown);

/* ---------------------------------------------------------------------------
 * Helpers
 * ------------------------------------------------------------------------- */

/* Find an entry by trimmed name. Returns NULL if not present. */
static const sbup_entry_t* find_entry(const sbup_entry_t* entries, size_t n,
                                      const char* name) {
    for (size_t i = 0; i < n; i++) {
        if (strcmp(entries[i].name, name) == 0) return &entries[i];
    }
    return NULL;
}

/* ---------------------------------------------------------------------------
 * sbup_list
 * ------------------------------------------------------------------------- */

SATURN_TEST(list_returns_all_written_records_with_correct_size) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    const char a[]   = "alpha bytes";
    const char b[64] = {0};   /* 64 B of zeros */
    const char c[]   = "C";

    SATURN_ASSERT(sbup_write(&h, "ALPHA", a, sizeof(a)));
    SATURN_ASSERT(sbup_write(&h, "BETA",  b, sizeof(b)));
    SATURN_ASSERT(sbup_write(&h, "GAMMA", c, sizeof(c)));

    sbup_entry_t entries[8];
    size_t n = 0;
    memset(entries, 0xAA, sizeof(entries));
    SATURN_ASSERT(sbup_list(&h, entries, 8, &n));
    SATURN_ASSERT_EQ((long)n, 3L);

    /* Order is filesystem-dependent on host, so look up by name. */
    const sbup_entry_t* ea = find_entry(entries, n, "ALPHA");
    const sbup_entry_t* eb = find_entry(entries, n, "BETA");
    const sbup_entry_t* ec = find_entry(entries, n, "GAMMA");
    SATURN_ASSERT(ea != NULL);
    SATURN_ASSERT(eb != NULL);
    SATURN_ASSERT(ec != NULL);

    SATURN_ASSERT_EQ((long)ea->datasize, (long)sizeof(a));
    SATURN_ASSERT_EQ((long)eb->datasize, (long)sizeof(b));
    SATURN_ASSERT_EQ((long)ec->datasize, (long)sizeof(c));
}

SATURN_TEST(list_more_records_than_cap_fails_too_many_with_total) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));
    const char d[] = "x";
    SATURN_ASSERT(sbup_write(&h, "R1", d, sizeof(d)));
    SATURN_ASSERT(sbup_write(&h, "R2", d, sizeof(d)));
    SATURN_ASSERT(sbup_write(&h, "R3", d, sizeof(d)));

    sbup_entry_t entries[2];
    size_t n = 0;
    SATURN_ASSERT(!sbup_list(&h, entries, 2, &n));
    SATURN_ASSERT_EQ((long)h.last_error, (long)SBUP_TOO_MANY);
    SATURN_ASSERT_EQ((long)n, 3L);

    sbup_entry_t all[3];
    SATURN_ASSERT(sbup_list(&h, all, 3, &n));
    SATURN_ASSERT_EQ((long)n, 3L);
}

SATURN_TEST(list_round_trips_max_length_name_and_comment) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));
    const char d[] = "x";
    sbup_meta_t m = { "0123456789XYZ", 1, 0x1234u };
    SATURN_ASSERT(sbup_write_ex(&h, "ABCDEFGHIJK", d, sizeof(d), &m));

    sbup_entry_t e[2];
    size_t n = 0;
    SATURN_ASSERT(sbup_list(&h, e, 2, &n));
    SATURN_ASSERT_EQ((long)n, 1L);
    SATURN_ASSERT(strcmp(e[0].name, "ABCDEFGHIJK") == 0);
    SATURN_ASSERT(strcmp(e[0].comment, "0123456789") == 0);
    SATURN_ASSERT_EQ((long)e[0].language, 1L);
    SATURN_ASSERT_EQ((long)e[0].date, 0x1234L);
}

SATURN_TEST(list_empty_device_returns_zero_entries) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    sbup_entry_t entries[4];
    size_t n = 99;       /* poisoned sentinel — must be overwritten */
    SATURN_ASSERT(sbup_list(&h, entries, 4, &n));
    SATURN_ASSERT_EQ((long)n, 0L);
}

SATURN_TEST(list_with_null_entries_errors_invalid) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    size_t n = 0;
    SATURN_ASSERT(!sbup_list(&h, NULL, 1, &n));
    SATURN_ASSERT_STR_EQ(sbup_last_error(&h),
                         sbup_error_string(SBUP_INVALID));
}

SATURN_TEST(list_before_init_errors_not_ready) {
    sbup_handle_t h;
    memset(&h, 0, sizeof(h));   /* uninitialised */
    sbup_entry_t entries[2];
    size_t n = 0;
    SATURN_ASSERT(!sbup_list(&h, entries, 2, &n));
    SATURN_ASSERT_STR_EQ(sbup_last_error(&h),
                         sbup_error_string(SBUP_NOT_READY));
}

/* ---------------------------------------------------------------------------
 * sbup_write_ex with custom metadata
 * ------------------------------------------------------------------------- */

SATURN_TEST(write_ex_metadata_round_trips_through_list) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    const char payload[] = "with-meta";
    sbup_meta_t meta = {
        .comment  = "hello",
        .language = 3,        /* English */
        .date     = 0x12345678u
    };
    SATURN_ASSERT(sbup_write_ex(&h, "META1", payload, sizeof(payload), &meta));

    sbup_entry_t entries[4];
    size_t n = 0;
    SATURN_ASSERT(sbup_list(&h, entries, 4, &n));
    SATURN_ASSERT_EQ((long)n, 1L);

    const sbup_entry_t* e = find_entry(entries, n, "META1");
    SATURN_ASSERT(e != NULL);
    SATURN_ASSERT_STR_EQ(e->comment, "hello");
    SATURN_ASSERT_EQ((long)e->language, 3L);
    SATURN_ASSERT_EQ((long)e->date,     (long)0x12345678u);
    SATURN_ASSERT_EQ((long)e->datasize, (long)sizeof(payload));
}

SATURN_TEST(write_ex_with_null_meta_matches_legacy_sbup_write) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    const char p1[] = "v1";
    const char p2[] = "v2";
    SATURN_ASSERT(sbup_write_ex(&h, "DEFA", p1, sizeof(p1), NULL));
    SATURN_ASSERT(sbup_write   (&h, "DEFB", p2, sizeof(p2)));

    /* Both records readable, both visible in list, neither carries a
     * sidecar (the host backend's NULL-meta pathway erases sidecars
     * to maintain byte-compat with the pre-_ex behaviour). */
    char buf[16] = {0};
    size_t rn = 0;
    SATURN_ASSERT(sbup_read(&h, "DEFA", buf, sizeof(buf), &rn));
    SATURN_ASSERT_MEM_EQ(buf, p1, sizeof(p1));

    sbup_entry_t entries[4];
    size_t ln = 0;
    SATURN_ASSERT(sbup_list(&h, entries, 4, &ln));
    SATURN_ASSERT_EQ((long)ln, 2L);

    const sbup_entry_t* ea = find_entry(entries, ln, "DEFA");
    const sbup_entry_t* eb = find_entry(entries, ln, "DEFB");
    SATURN_ASSERT(ea != NULL);
    SATURN_ASSERT(eb != NULL);
    /* Without metadata, comment/language/date stay zeroed (host
     * backend has no RTC and writes no sidecar). datasize is correct. */
    SATURN_ASSERT_STR_EQ(ea->comment,  "");
    SATURN_ASSERT_EQ((long)ea->language, 0L);
    SATURN_ASSERT_EQ((long)ea->date,     0L);
    SATURN_ASSERT_EQ((long)ea->datasize, (long)sizeof(p1));
}

SATURN_TEST(write_ex_then_overwrite_with_null_meta_clears_sidecar) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    /* First write attaches metadata. */
    const char p[] = "x";
    sbup_meta_t meta = { .comment = "tagged", .language = 2, .date = 42 };
    SATURN_ASSERT(sbup_write_ex(&h, "OVER", p, sizeof(p), &meta));

    /* Overwrite via legacy sbup_write must scrub the sidecar so the
     * record reads back as a plain pre-_ex one. */
    SATURN_ASSERT(sbup_write(&h, "OVER", p, sizeof(p)));

    sbup_entry_t entries[2];
    size_t n = 0;
    SATURN_ASSERT(sbup_list(&h, entries, 2, &n));
    SATURN_ASSERT_EQ((long)n, 1L);
    SATURN_ASSERT_STR_EQ(entries[0].comment, "");
    SATURN_ASSERT_EQ((long)entries[0].language, 0L);
    SATURN_ASSERT_EQ((long)entries[0].date,     0L);
}

SATURN_TEST(write_ex_meta_with_null_comment_uses_default_string) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    const char p[] = "y";
    sbup_meta_t meta = { .comment = NULL, .language = 7, .date = 1 };
    SATURN_ASSERT(sbup_write_ex(&h, "DEFC", p, sizeof(p), &meta));

    sbup_entry_t entries[2];
    size_t n = 0;
    SATURN_ASSERT(sbup_list(&h, entries, 2, &n));
    SATURN_ASSERT_EQ((long)n, 1L);
    SATURN_ASSERT_STR_EQ(entries[0].comment,  "saturn-bup");
    SATURN_ASSERT_EQ((long)entries[0].language, 7L);
    SATURN_ASSERT_EQ((long)entries[0].date,     1L);
}

/* ---------------------------------------------------------------------------
 * Erase removes both the data file and any sidecar (no orphan metadata).
 * ------------------------------------------------------------------------- */

SATURN_TEST(erase_removes_metadata_sidecar_too) {
    sbup_handle_t h;
    SATURN_ASSERT(sbup_init(&h));

    const char p[] = "z";
    sbup_meta_t meta = { .comment = "bye", .language = 1, .date = 99 };
    SATURN_ASSERT(sbup_write_ex(&h, "GONE", p, sizeof(p), &meta));
    SATURN_ASSERT(sbup_erase(&h, "GONE"));

    /* Re-create the same name with a NULL-meta write: if the prior
     * sidecar leaked, the listing would surface stale comment/language/date. */
    SATURN_ASSERT(sbup_write(&h, "GONE", p, sizeof(p)));

    sbup_entry_t entries[2];
    size_t n = 0;
    SATURN_ASSERT(sbup_list(&h, entries, 2, &n));
    SATURN_ASSERT_EQ((long)n, 1L);
    SATURN_ASSERT_STR_EQ(entries[0].comment, "");
    SATURN_ASSERT_EQ((long)entries[0].language, 0L);
    SATURN_ASSERT_EQ((long)entries[0].date,     0L);
}
