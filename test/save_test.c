// fzt's save (synced.c): ix/save's kit on it, and the time of the last check for a newer menu kept
// for each config folder across a restart, as .last-sync-check in it kept it.
#include "../src/internal.h"
#include "check.h"

#include <platform.h>

#include "fzt_save/save.h"
#include "save/kit.h"

static void the_kit(void) {
    struct fzt_kept_sync_check checks[] = {{STR("D:\\home\\.fzt-automate"), 1766100000}};
    struct fzt_kept_save one = {.sync_checks = {checks, 1}};
    const void *samples[] = {&one};
    struct save_kit kit = {&fzt_kept_save_desc, fzt_kept_save_declaration, samples, 1, nullptr, nullptr};
    struct error err;
    bool passed = save_kit_check(&kit, &err) == status_ok;
    if (!passed) fprintf(stderr, "the kit: %s\n", err.text);
    CHECK(passed);
}

static void each_folder_keeps_its_own_last_check(void) {
    CHECK(fzt_sync_checked(STR("one")) == 0);
    fzt_sync_record(STR("one"), 100);
    fzt_sync_record(STR("two"), 200);
    fzt_sync_record(STR("one"), 300);
    CHECK(fzt_sync_checked(STR("one")) == 300);
    CHECK(fzt_sync_checked(STR("two")) == 200);
    CHECK(fzt_sync_checked(STR("three")) == 0);
}

int main(void) {
    platform_saves_dir_for_test();
    the_kit();
    each_folder_keeps_its_own_last_check();
    return check_end("save_test");
}
