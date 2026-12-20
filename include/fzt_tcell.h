// fzt's keys from a tcell key: for an app that reads its terminal's keys as tcell's (ix/tcell-types)
// and hands them to an fzt session (fzt_session_handle_key). guitar-tabs, ozzy-mari-extravaganza and
// the recorder each carried a copy (ix/checks' twice rule).
#ifndef FZT_TCELL_H
#define FZT_TCELL_H

#include <fzt.h>
#include <tcell.h>

// The fzt key k is: Backspace and Backspace2 both fzt_key_backspace, Ctrl+C and Ctrl+U their own,
// and a key fzt doesn't bind fzt_key_other.
enum fzt_key fzt_key_of_tcell(tcell_key k);

#endif
