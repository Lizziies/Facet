#pragma once

namespace movement {

// Legacy sampler helper kept for the GameInput key-list path: returns the key that has to be removed
// when both opposing keys are down (0 = none).
struct Axis {
    int last = 0;
    int suppress(bool left, bool right, int a, int b, int latest = 0) {
        if (!left || !right) {
            last = left ? a : right ? b : 0;
            conflict = false;
            return 0;
        }
        // Both keys may arrive in the first sample. Use the transition order
        // from the window if available, then keep the choice across repeats.
        if (!conflict) last = !last && (latest == a || latest == b) ? latest : (last == b ? a : b);
        conflict = true;
        return last == a ? b : a;
    }
private:
    bool conflict = false;
};

// Stateful event filter for one opposing key pair (A/D or W/S) on the Win32 message path.
// It tracks both the physical key state and what the game has actually been told.
struct KeyAction {
    int which = 0; // 0 = first key, 1 = second key
    bool down = false;
};

struct Step {
    bool pass = true;      // forward the original message to the game
    bool filtered = false; // opposing keys were resolved
    KeyAction pre[2]{};    // synthetic events before the original message
    int preCount = 0;
    KeyAction post[2]{};   // synthetic events after the original message
    int postCount = 0;
    void before(int which, bool down) {
        if (preCount < 2) pre[preCount++] = {which, down};
    }
    void after(int which, bool down) {
        if (postCount < 2) post[postCount++] = {which, down};
    }
};

struct KeyPair {
    bool phys[2] = {false, false}; // keys physically held
    bool sent[2] = {false, false}; // keys the game currently believes are held
    int active = -1;               // last-key-wins owner while both are held

    void reset() {
        phys[0] = phys[1] = sent[0] = sent[1] = false;
        active = -1;
    }

    // Filter disabled: mirror what the game sees without changing the event. When `live` is true (gameplay,
    // no menu or chat), a held key the game never saw or a suppressed key still pressed is resynchronised
    // with synthetic events so pausing or turning the module off never leaves a key stuck.
    Step passthrough(int which, bool down, bool repeat, bool live = false) {
        Step s;
        if (which < 0 || which > 1) return s;
        const bool oldSent = sent[which];
        if (down) {
            if (!repeat || !phys[which]) {
                phys[which] = true;
                active = which;
                if (repeat && !oldSent) {
                    // A repeat of a key the game never saw down (filter resumed while held): send a fresh press.
                    sent[which] = true;
                    s.pass = false;
                    s.after(which, true);
                } else {
                    sent[which] = true;
                    s.pass = true;
                }
            } else if (!oldSent) {
                // Repeat of a held key the game never saw down: send a fresh press instead of the repeat.
                sent[which] = true;
                s.pass = false;
                s.after(which, true);
            }
        } else {
            phys[which] = false;
            if (active == which) active = phys[1 - which] ? (1 - which) : -1;
            if (oldSent) {
                sent[which] = false;
                s.pass = true;
            } else {
                s.pass = false; // the game never saw this press; its release must not reach the game
            }
        }
        if (live) {
            for (int i = 0; i < 2; i++) {
                if (i == which) continue;
                if (phys[i] && !sent[i]) {
                    sent[i] = true;
                    s.before(i, true);
                } else if (!phys[i] && sent[i]) {
                    sent[i] = false;
                    s.before(i, false);
                }
            }
        }
        return s;
    }

    // Filter enabled. Call for every physical key transition of either key.
    Step onEvent(int which, bool down, bool repeat, bool neutral) {
        Step s;
        if (which < 0 || which > 1) return s;
        const bool wasBoth = phys[0] && phys[1];
        const bool held = down && phys[which]; // auto-repeat of an already physical key

        if (down) {
            if (!held) {
                phys[which] = true;
                active = which;
            }
        } else {
            phys[which] = false;
            if (active == which) active = phys[1 - which] ? (1 - which) : -1;
        }

        const bool both = phys[0] && phys[1];
        bool desired[2]{};
        if (neutral) {
            desired[0] = phys[0] && !both;
            desired[1] = phys[1] && !both;
        } else {
            desired[0] = phys[0];
            desired[1] = phys[1];
            if (both) {
                int keep = (active == 0 || active == 1) ? active : which;
                desired[0] = keep == 0;
                desired[1] = keep == 1;
            }
        }

        const bool oldSent = sent[which];

        // Release a key the game still sees down before the event (e.g. the older key loses the conflict).
        for (int i = 0; i < 2; i++) {
            if (i == which) continue;
            if (sent[i] && !desired[i]) {
                sent[i] = false;
                s.before(i, false);
            }
        }

        if (down) {
            if (!oldSent) {
                if (repeat) {
                    // The game never saw the first press (e.g. filter resumed while held): send a fresh press.
                    s.pass = false;
                    if (desired[which]) {
                        sent[which] = true;
                        s.after(which, true);
                    }
                } else {
                    s.pass = desired[which];
                    if (s.pass) sent[which] = true;
                }
            } else {
                // Repeat of a key the game already sees held.
                if (!desired[which]) {
                    // The game still has this key down although it lost the conflict (for example after the
                    // filter resumed while both keys were already held): release it before swallowing the repeat.
                    sent[which] = false;
                    s.before(which, false);
                    s.pass = false;
                } else {
                    s.pass = true;
                }
            }
        } else {
            // Only a press the game actually saw gets its release forwarded.
            s.pass = oldSent;
            if (oldSent) sent[which] = false;
        }

        // Resume the other key that is still physically held after the event.
        for (int i = 0; i < 2; i++) {
            if (i == which) continue;
            if (!sent[i] && desired[i]) {
                sent[i] = true;
                s.after(i, true);
            }
        }

        s.filtered = wasBoth || both;
        return s;
    }
};

}
