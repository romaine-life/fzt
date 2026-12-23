// A slow answer never holds the menu: a wait is left by Escape, and a check for a newer menu that is still asking
// doesn't keep a menu from closing.
#include "../src/internal.h"
#include "check.h"

#include <tui.h>

STATUS static enum status collect(void *self, str bytes, struct error *err) {
    (void)err;
    fzt_add(self, bytes);
    return status_ok;
}

static void escape(struct fzt_served_input *input) {
    struct tui_event e = {.kind = tui_event_key, .key = tui_key_new(tui_key_code(tui_key_esc), 0)};
    fzt_served_event(input, &e);
}

// Work that runs until it is let go, as an ask to a PC that doesn't answer does.
struct slow {
    struct platform_queue *go;
    struct platform_queue *over; // a byte once drop, or the check, is done with this
    bool ran;
};

static void slow_run(void *self) {
    struct slow *s = self;
    uint8_t byte;
    (void)platform_queue_recv(s->go, &byte);
    s->ran = true;
}

static void slow_drop(void *self) {
    // The test lets its own go once it has the byte.
    struct platform_queue *over = platform_queue_ref(((struct slow *)self)->over);
    uint8_t byte = 1;
    (void)platform_queue_send(over, &byte);
    platform_queue_unref(over);
}

STATUS static enum status slow_check(void *self, str config_dir, bool *stale, struct buf *said, struct error *err) {
    (void)said;
    (void)config_dir;
    slow_run(self);
    *stale = false;
    slow_drop(self);
    error_set(err, "it never answered");
    return status_failed;
}

static void slow_open(struct slow *s) {
    *s = (struct slow){.go = platform_queue_new(alloc_heap(), 1), .over = platform_queue_new(alloc_heap(), 1)};
}

static void slow_close(struct slow *s) {
    platform_queue_unref(s->go);
    platform_queue_unref(s->over);
}

static void slow_let_go(struct slow *s) {
    uint8_t byte = 1;
    (void)platform_queue_send(s->go, &byte);
}

// The screen's first frame lets the work end.
STATUS static enum status slow_seen(void *self, str bytes, struct error *err) {
    (void)bytes;
    (void)err;
    slow_let_go(self);
    return status_ok;
}

static void a_wait_is_left_by_escape(void) {
    struct slow s;
    uint8_t byte;
    bool left = true;
    const struct fzt_wait w = {.self = &s, .run = slow_run, .drop = slow_drop};
    struct fzt_served screen;
    struct fzt_served_input input;
    struct buf drawn = {0};
    fzt_add(&drawn, STR(""));

    // Escape, with no answer: it is left, and the work drops what it had once it ends.
    slow_open(&s);
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &drawn, .write = collect});
    escape(&input);
    fzt_terminal_wait_on(&screen, STR("asking home"), STR("v1"), &w, &left);
    CHECK(left && !s.ran);
    slow_let_go(&s);
    CHECK(platform_queue_recv(s.over, &byte) && s.ran);
    fzt_served_input_drop(&input);
    slow_close(&s);

    // An answer while the screen shows ends it, and what came is the caller's.
    slow_open(&s);
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &s, .write = slow_seen});
    fzt_terminal_wait_on(&screen, STR("asking home"), STR("v1"), &w, &left);
    CHECK(!left && s.ran);
    CHECK(!platform_queue_try_recv(s.over, &byte));
    fzt_served_input_drop(&input);
    slow_close(&s);
    fzt_text_drop(&drawn);
}

static void a_check_still_asking_holds_no_menu(void) {
    struct slow s;
    slow_open(&s);
    const struct fzt_frontend frontend = {.self = &s, .check_menu_stale = slow_check};
    struct buf drawn = {0};
    fzt_add(&drawn, STR(""));
    struct fzt_served screen;
    struct fzt_served_input input;
    fzt_served_open(&screen, &input, 40, 10, (struct fzt_served_output){.self = &drawn, .write = collect});
    escape(&input);
    fzt_served_input_drop(&input);
    struct fzt_items items = {0};
    struct error bad;
    CHECK(fzt_load_yaml(STR("- {name: radio, action: r}\n"), &items, &bad) == status_ok);
    struct fzt_config cfg = {.tiered = true, .frontend = &frontend};
    fzt_set(&cfg.config_dir, STR("no-such-folder"));
    struct fzt_terminal_pick p;
    struct error err;
    CHECK(fzt_terminal_run_on(&screen, &items, &cfg, STR("v1"), &p, &err) == status_ok);
    CHECK(str_eq(fzt_str(&p.kind), STR("cancel")));
    CHECK(!s.ran);
    slow_let_go(&s);
    uint8_t byte;
    CHECK(platform_queue_recv(s.over, &byte) && s.ran);
    fzt_terminal_pick_drop(&p);
    fzt_text_drop(&drawn);
    slow_close(&s);
}

int main(void) {
    platform_saves_dir_for_test();
    size_t live = alloc_live();
    a_wait_is_left_by_escape();
    a_check_still_asking_holds_no_menu();
    // The two threads left behind free their last a moment after they say so.
    struct platform_mutex lock;
    struct platform_cond never;
    platform_mutex_init(&lock);
    platform_cond_init(&never);
    platform_mutex_lock(&lock);
    for (int i = 0; i < 6000 && alloc_live() != live; i++) (void)platform_cond_wait_ms(&never, &lock, 10);
    platform_mutex_unlock(&lock);
    platform_cond_finish(&never);
    platform_mutex_finish(&lock);
    CHECK(alloc_live() == live);
    return check_end("wait_test");
}
