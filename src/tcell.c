// fzt's keys from a tcell key (fzt_tcell.h).
#include "fzt_tcell.h"

enum fzt_key fzt_key_of_tcell(tcell_key k) {
    switch (k) {
    case TCELL_KEY_RUNE:
        return fzt_key_rune;
    case TCELL_KEY_ENTER:
        return fzt_key_enter;
    case TCELL_KEY_ESC:
        return fzt_key_escape;
    case TCELL_KEY_UP:
        return fzt_key_up;
    case TCELL_KEY_DOWN:
        return fzt_key_down;
    case TCELL_KEY_LEFT:
        return fzt_key_left;
    case TCELL_KEY_RIGHT:
        return fzt_key_right;
    case TCELL_KEY_TAB:
        return fzt_key_tab;
    case TCELL_KEY_BACKTAB:
        return fzt_key_backtab;
    case TCELL_KEY_BACKSPACE:
    case TCELL_KEY_BACKSPACE2:
        return fzt_key_backspace;
    case TCELL_KEY_DELETE:
        return fzt_key_delete;
    case TCELL_KEY_HOME:
        return fzt_key_home;
    case TCELL_KEY_END:
        return fzt_key_end;
    case TCELL_KEY_PG_UP:
        return fzt_key_pgup;
    case TCELL_KEY_PG_DN:
        return fzt_key_pgdn;
    case TCELL_KEY_CTRL_C:
        return fzt_key_ctrl_c;
    case TCELL_KEY_CTRL_U:
        return fzt_key_ctrl_u;
    default:
        return fzt_key_other;
    }
}
