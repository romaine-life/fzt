// When the menu service was last asked for a newer menu, a time for each config folder (Go:
// .last-sync-check in it), kept in fzt's save (ix/save, declared in gen/fzt_save/). The save is
// opened for each read and write and closed at once, so menus open at the same time take it in
// turn; a menu that can't have it finds no check made, and its check isn't kept.
#include "internal.h"

#include <language.h>
#include <save.h>

#include "fzt_save/save.h"
#include "fzt_save/save.inc"

#define SAVE_APP "fzt"

int64_t fzt_sync_checked(str config_dir) {
    struct save_file f;
    bool held = false;
    struct error err;
    if (save_open(STR(SAVE_APP), fzt_kept_save_declaration, &f, &held, &err) != status_ok) return 0;
    struct fzt_kept_save saved = {0};
    enum save_got got = save_got_none;
    int64_t at = 0;
    if (save_read(&f, alloc_heap(), &fzt_kept_save_desc, &saved, &got, &err) == status_ok) {
        for (size_t i = 0; i < saved.sync_checks.len; i++) {
            if (str_eq(saved.sync_checks.items[i].config_dir, config_dir)) at = saved.sync_checks.items[i].checked_at;
        }
    }
    lang_clear(alloc_heap(), &fzt_kept_save_desc, &saved);
    save_close(&f);
    return at;
}

void fzt_sync_record(str config_dir, int64_t at) {
    struct save_file f;
    bool held = false;
    struct error err;
    if (save_open(STR(SAVE_APP), fzt_kept_save_declaration, &f, &held, &err) != status_ok) return;
    struct fzt_kept_save saved = {0};
    enum save_got got = save_got_none;
    // A save there but not whole is never written over.
    if (save_read(&f, alloc_heap(), &fzt_kept_save_desc, &saved, &got, &err) == status_ok) {
        size_t n = saved.sync_checks.len;
        struct fzt_kept_sync_check *checks = ALLOC(alloc_heap(), struct fzt_kept_sync_check, n + 1);
        size_t len = 0;
        for (size_t i = 0; i < n; i++) {
            if (!str_eq(saved.sync_checks.items[i].config_dir, config_dir)) checks[len++] = saved.sync_checks.items[i];
        }
        checks[len++] = (struct fzt_kept_sync_check){.config_dir = config_dir, .checked_at = at};
        struct fzt_kept_save next = {.sync_checks = {checks, len}};
        (void)save_write(&f, &fzt_kept_save_desc, &next, &err);
        ALLOC_DROP(alloc_heap(), checks, n + 1);
    }
    lang_clear(alloc_heap(), &fzt_kept_save_desc, &saved);
    save_close(&f);
}
