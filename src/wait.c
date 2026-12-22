// A wait the person can leave (fzt.h's fzt_terminal_wait): the work on a thread of its own, and, once it takes longer
// than a glance, a menu with no rows whose title says what is waited for.
#include "internal.h"

#include <retry.h>

// Work that ends within this has no screen: one that came and went would only flash.
enum : uint64_t { WAIT_QUIET_MS = 200 };

struct waiting {
    struct fzt_wait w;
    struct platform_mutex lock;
    struct retry_ready *ended; // told once done or left may be true
    bool done;
    bool left;
    size_t holders; // the caller and the work's thread
    bool has_live;
    struct fzt_live live; // the screen's, to close as the work ends
};

static void waiting_let_go(struct waiting *w) {
    platform_mutex_lock(&w->lock);
    bool last = --w->holders == 0;
    platform_mutex_unlock(&w->lock);
    if (!last) return;
    if (w->has_live) fzt_live_drop(&w->live);
    retry_ready_free(w->ended);
    platform_mutex_finish(&w->lock);
    ALLOC_DROP(alloc_heap(), w, 1);
}

static void waiting_run(void *arg) {
    struct waiting *w = arg;
    w->w.run(w->w.self);
    platform_mutex_lock(&w->lock);
    w->done = true;
    bool left = w->left;
    if (w->has_live) fzt_live_close(&w->live);
    platform_mutex_unlock(&w->lock);
    retry_ready_tell(w->ended);
    if (left && w->w.drop != nullptr) w->w.drop(w->w.self);
    waiting_let_go(w);
}

static bool waiting_done(void *self) {
    struct waiting *w = self;
    platform_mutex_lock(&w->lock);
    bool done = w->done;
    platform_mutex_unlock(&w->lock);
    return done;
}

static bool waiting_over(void *self) {
    struct waiting *w = self;
    platform_mutex_lock(&w->lock);
    bool over = w->done || w->left;
    platform_mutex_unlock(&w->lock);
    return over;
}

static void waiting_setup(void *self, struct fzt_live *live) {
    struct waiting *w = self;
    platform_mutex_lock(&w->lock);
    if (w->done) {
        fzt_live_close(live);
    } else {
        fzt_live_clone(live, &w->live);
        w->has_live = true;
    }
    platform_mutex_unlock(&w->lock);
}

static void waiting_pick(void *self, struct fzt_terminal_pick *pick, struct fzt_live *live) {
    struct waiting *w = self;
    if (!str_eq(fzt_str(&pick->kind), STR("cancel"))) return;
    platform_mutex_lock(&w->lock);
    w->left = !w->done;
    platform_mutex_unlock(&w->lock);
    fzt_live_close(live);
}

void fzt_terminal_wait_on(struct fzt_served *screen, str title, str engine_version, const struct fzt_wait *work,
                          bool *left) {
    *left = false;
    struct waiting *w = ALLOC(alloc_heap(), struct waiting, 1);
    *w = (struct waiting){.w = *work, .holders = 2};
    platform_mutex_init(&w->lock);
    w->ended = retry_ready_new();
    struct platform_thread *thread = nullptr;
    struct error err;
    if (platform_thread_start(waiting_run, w, 0, "fzt wait", &thread, &err) != status_ok) {
        // No thread to be had: it runs here, and can't be left.
        w->holders = 1;
        waiting_let_go(w);
        work->run(work->self);
        if (screen != nullptr) fzt_served_drop(screen);
        return;
    }
    platform_thread_detach(thread);
    if (retry_ready_wait(w->ended, title, WAIT_QUIET_MS, nullptr, waiting_done, w, &err) == status_ok) {
        if (screen != nullptr) fzt_served_drop(screen);
    } else {
        struct fzt_items none = {0};
        struct fzt_config cfg = {.border = true, .hide_palette = true};
        fzt_set(&cfg.title, title);
        const struct fzt_terminal_app app = {.self = w, .setup = waiting_setup, .on_pick = waiting_pick};
        // A screen that couldn't be had, or was lost, leaves the wait to the work's own end.
        (void)(screen != nullptr ? fzt_terminal_run_loop_on(screen, &none, &cfg, engine_version, &app, &err)
                                 : fzt_terminal_run_loop(&none, &cfg, engine_version, &app, &err));
        struct retry_stop *never = retry_stop_new();
        (void)retry_ready_wait(w->ended, title, retry_no_limit, never, waiting_over, w, &err);
        retry_stop_free(never);
        platform_mutex_lock(&w->lock);
        *left = w->left;
        platform_mutex_unlock(&w->lock);
    }
    waiting_let_go(w);
}

void fzt_terminal_wait(str title, str engine_version, const struct fzt_wait *work, bool *left) {
    fzt_terminal_wait_on(nullptr, title, engine_version, work, left);
}
