// The camera sequencer: what freecam.c does with a recorded path beyond adding and dropping its last key. freecam.c
// includes this once, below the path state P it works on; the menu's Camera paths page and the overlay (ui/menu.cpp
// path_overlay_draw) call it. The arithmetic is freecam_path.h's.
//
// A key may have a time and a curve of its own, keys can be picked, moved, replaced and dropped anywhere, playback can
// run between any two keys, pause, and be put at any second, and the whole path moves and turns about its root point.

// The plan of the path as it is now. Making one takes thousands of points of the curve, so it is kept until the keys or
// the settings it was made for change. Under P.lock, and good until that is let go.
static const FcPlan *path_plan(const FcCfg *cfg) {
    static FcPlan plan;
    static double made_for = -1.0;
    static unsigned made_edits;
    if (made_for != cfg->path_dur || made_edits != P.edits || plan.even != cfg->path_even || plan.ease != cfg->path_ease) {
        fcp_sequence(P.keys, P.count, cfg->path_dur, cfg->path_even, cfg->path_ease, &plan);
        made_for = cfg->path_dur, made_edits = P.edits;
    }
    return &plan;
}

// The keys are about to change one by one: where the whole path was moved to is where it is from now on. Under P.lock.
static void path_keys_change(void) {
    memset(P.moved, 0, sizeof P.moved);
    P.edits++;
}

static void path_root(double out[3]) {   // under P.lock
    if (P.root_set || !P.count) {
        memcpy(out, P.root, sizeof P.root);
        return;
    }
    for (int k = 0; k < 3; k++) {   // none set: the middle of the keys
        out[k] = 0.0;
        for (int i = 0; i < P.count; i++) out[k] += P.keys[i].pos[k] / P.count;
    }
}

// The path's next pose dt seconds on; 0 when it does not play. *end: it ran out just now. Under P.lock.
static int path_step(double dt, const FcCfg *cfg, FcKey *out, double *share, int *end) {
    if (!P.playing || P.count < 2) return 0;
    const FcPlan *plan = path_plan(cfg);
    double from = fcp_key_second(plan, P.play_from), to = fcp_key_second(plan, P.play_to < 0 ? P.count - 1 : P.play_to);
    if (!P.paused) P.elapsed += dt;
    if (P.elapsed < from) P.elapsed = from;
    if (P.elapsed >= to && !P.paused) {
        if (cfg->path_loop && to - from > 1e-3) {
            P.elapsed = from + fmod(P.elapsed - from, to - from);
        } else {
            P.elapsed = to;
            if (cfg->path_end == 1) P.paused = 1;   // hold: the last frame stays until the path is stopped
            else P.playing = 0, *end = 1;
        }
    }
    fcp_sequence_at(P.keys, plan, P.elapsed, out);
    *share = plan->seconds > 0.0 ? P.elapsed / plan->seconds : 0.0;
    return 1;
}

// Playback from key from to key to (-1: the last), 0 with fewer than two keys there
int freecam_path_play_part(int from, int to) {
    FcCfg cfg = read_fc_cfg();
    plat_mutex_lock(&P.lock);
    int last = to < 0 ? P.count - 1 : to, ok = P.count >= 2 && from >= 0 && from < last && last < P.count;
    if (ok) {
        P.play_from = from, P.play_to = to < 0 ? -1 : last;
        P.elapsed = fcp_key_second(path_plan(&cfg), from);
        P.playing = 1, P.paused = 0;
        rt_log("freecam: path plays from keyframe %d to %d of %d", from + 1, last + 1, P.count);
    }
    plat_mutex_unlock(&P.lock);
    if (ok && freecam_state() == FREECAM_OFF) freecam_set_state(FREECAM_MOVE);
    return ok;
}

void freecam_path_pause(int on) {
    plat_mutex_lock(&P.lock);
    if (P.playing) P.paused = on;
    plat_mutex_unlock(&P.lock);
}

// The camera to the path's pose at a second: playback goes on (or stays paused) from there, and without playback the
// camera is put there and flies on by hand.
void freecam_path_seek(double second) {
    if (!freecam_available()) return;
    FcCfg cfg = read_fc_cfg();
    plat_mutex_lock(&P.lock);
    int ok = P.count > 0;
    if (ok) {
        const FcPlan *plan = path_plan(&cfg);
        P.elapsed = clampd(second, 0.0, plan->n ? plan->seconds : 0.0);
        if (!P.playing) {
            if (plan->n) fcp_sequence_at(P.keys, plan, P.elapsed, &P.view);
            else P.view = P.keys[0];
            P.view_req = 1;
        }
    }
    plat_mutex_unlock(&P.lock);
    if (ok && freecam_state() == FREECAM_OFF) freecam_set_state(FREECAM_MOVE);
}

void freecam_path_goto(int key) {
    FcCfg cfg = read_fc_cfg();
    plat_mutex_lock(&P.lock);
    if (key < 0 || key >= P.count) key = -1;
    double at = key < 0 ? 0.0 : fcp_key_second(path_plan(&cfg), key);
    plat_mutex_unlock(&P.lock);
    if (key >= 0) freecam_path_seek(at);
}

void freecam_path_info(FreecamPathInfo *out) {
    FcCfg cfg = read_fc_cfg();
    memset(out, 0, sizeof *out);
    plat_mutex_lock(&P.lock);
    const FcPlan *plan = path_plan(&cfg);
    if (P.selected >= P.count) P.selected = P.count ? P.count - 1 : 0;
    out->keys = P.count, out->selected = P.selected;
    out->playing = P.playing, out->paused = P.playing && P.paused, out->timed = plan->n && plan->timed;
    out->seconds = plan->n ? plan->seconds : 0.0;
    out->at = clampd(P.elapsed, 0.0, out->seconds);
    out->edits = P.edits;
    for (int i = 0; i < P.count; i++) {
        out->key[i].at = fcp_key_second(plan, i);
        out->key[i].seconds = P.keys[i].seconds, out->key[i].curve = P.keys[i].curve;
    }
    memcpy(out->moved, P.moved, sizeof out->moved);
    path_root(out->root);
    out->root_set = P.root_set;
    plat_mutex_unlock(&P.lock);
}

void freecam_path_select(int key) {
    plat_mutex_lock(&P.lock);
    if (key >= 0 && key < P.count) P.selected = key;
    plat_mutex_unlock(&P.lock);
}

void freecam_path_set_seconds(int key, double seconds) {
    plat_mutex_lock(&P.lock);
    if (key >= 0 && key < P.count) P.keys[key].seconds = seconds < 0.05 ? 0.0 : fmin(seconds, FREECAM_KEY_SECONDS), P.edits++;
    plat_mutex_unlock(&P.lock);
}

void freecam_path_set_curve(int key, int curve) {
    plat_mutex_lock(&P.lock);
    if (key >= 0 && key < P.count && curve >= 0 && curve < FCP_CURVES) P.keys[key].curve = curve, P.edits++;
    plat_mutex_unlock(&P.lock);
}

// One place earlier (-1) or later (1) in the order, with its time and curve; the selection goes along
int freecam_path_reorder(int key, int by) {
    plat_mutex_lock(&P.lock);
    int to = key + (by < 0 ? -1 : 1), ok = key >= 0 && key < P.count && to >= 0 && to < P.count;
    if (ok) {
        FcKey k = P.keys[key];
        P.keys[key] = P.keys[to], P.keys[to] = k;
        P.selected = to, P.playing = 0;
        path_keys_change();
    }
    plat_mutex_unlock(&P.lock);
    return ok;
}

static void path_pose_now(FcKey *k) {   // the camera's view as it is; the key's time and curve stay. Under P.lock
    memcpy(k->pos, P.telem.pos, sizeof k->pos);
    k->yaw = P.telem.yaw_deg * M_PI / 180.0;
    k->pitch = P.telem.pitch_deg * M_PI / 180.0;
    k->roll = P.telem.roll_deg * M_PI / 180.0;
    k->fov_deg = P.telem.fov_deg;
}

// The camera's view becomes the key (insert 0), or a new one right after it (1), which is then the selected one
int freecam_path_take_view(int key, int insert) {
    plat_mutex_lock(&P.lock);
    int ok = P.telem.started && key >= 0 && key < P.count && (!insert || P.count < MAX_PATH_KEYS);
    if (ok) {
        if (insert) {
            key++;
            memmove(&P.keys[key + 1], &P.keys[key], (size_t)(P.count - key) * sizeof(FcKey));
            memset(&P.keys[key], 0, sizeof(FcKey));
            P.count++, P.selected = key;
        }
        path_pose_now(&P.keys[key]);
        P.playing = 0;
        path_keys_change();
    }
    plat_mutex_unlock(&P.lock);
    return ok;
}

int freecam_path_drop(int key) {
    plat_mutex_lock(&P.lock);
    int ok = key >= 0 && key < P.count;
    if (ok) {
        P.count--;
        memmove(&P.keys[key], &P.keys[key + 1], (size_t)(P.count - key) * sizeof(FcKey));
        if (P.selected >= P.count) P.selected = P.count ? P.count - 1 : 0;
        P.playing = 0;
        path_keys_change();
    }
    plat_mutex_unlock(&P.lock);
    return ok;
}

// The whole path, moved from where its keys were recorded, loaded or last changed: metres in x, y, z and degrees of
// turn about the root. Always worked out from there, so a slider that goes there and back leaves no trace.
void freecam_path_move(const double moved[4]) {
    static FcKey base[MAX_PATH_KEYS];
    static double base_root[3];
    plat_mutex_lock(&P.lock);
    if (P.count) {
        if (P.moved[0] == 0.0 && P.moved[1] == 0.0 && P.moved[2] == 0.0 && P.moved[3] == 0.0) {
            memcpy(base, P.keys, sizeof base);
            path_root(base_root);
        }
        for (int i = 0; i < P.count; i++) {   // the time and the curve may have been set since
            base[i].seconds = P.keys[i].seconds, base[i].curve = P.keys[i].curve;
            P.keys[i] = base[i];
        }
        memcpy(P.root, base_root, sizeof P.root);
        fcp_move_path(P.keys, P.count, P.root, moved, moved[3] * M_PI / 180.0);
        P.root_set = 1;   // an unset root is the middle, which the move has just carried along
        memcpy(P.moved, moved, sizeof P.moved);
        P.edits++;
    }
    plat_mutex_unlock(&P.lock);
}

// The whole path brought here: its first key at the camera, looking where the camera looks (up and down stays as recorded)
int freecam_path_bring(void) {
    plat_mutex_lock(&P.lock);
    int ok = P.count > 0 && P.telem.started;
    if (ok) {
        double root[3], from[3], move[3], turn = wrap_delta(P.telem.yaw_deg * M_PI / 180.0, P.keys[0].yaw);
        path_root(root);
        memcpy(from, P.keys[0].pos, sizeof from);
        for (int k = 0; k < 3; k++) move[k] = P.telem.pos[k] - from[k];
        double off[3] = {root[0] - from[0], 0, root[2] - from[2]}, c = cos(turn), s = sin(turn);
        fcp_move_path(P.keys, P.count, from, move, turn);
        P.root[0] = from[0] + off[0] * c + off[2] * s, P.root[1] = root[1] + move[1], P.root[2] = from[2] + off[2] * c - off[0] * s;
        P.root_set = 1, P.playing = 0;
        path_keys_change();
    }
    plat_mutex_unlock(&P.lock);
    return ok;
}

// The point the path turns about and the camera can keep looking at: Link's chest (at 1), the camera (2) or, again, the
// middle of the keys (0)
static int link_centre(double out[3]);
int freecam_path_set_root(int at) {
    double link[3];
    int have = at != 1 || link_centre(link);
    plat_mutex_lock(&P.lock);
    if (at == 2 && !P.telem.started) have = 0;
    if (have) {
        P.root_set = at != 0;
        if (at) memcpy(P.root, at == 1 ? link : P.telem.pos, sizeof P.root);
        memset(P.moved, 0, sizeof P.moved);
    }
    plat_mutex_unlock(&P.lock);
    return have;
}

// The path as a line for the overlay: FREECAM_PATH_FINE points a stretch, the keys at every FREECAM_PATH_FINE-th.
// Returns how many points; *edits tells the caller whether it has them already (then nothing is written).
int freecam_path_line(float (*out)[3], int cap, unsigned *edits) {
    FcCfg cfg = read_fc_cfg();
    plat_mutex_lock(&P.lock);
    unsigned now = P.edits * 2 + (unsigned)cfg.path_even;
    int n = P.count > 1 ? (P.count - 1) * FREECAM_PATH_FINE + 1 : P.count;
    if (n > cap) n = 0;
    if (*edits != now) {
        for (int i = 0; i < n; i++) {
            double at[3];
            int s = i / FREECAM_PATH_FINE, part = i % FREECAM_PATH_FINE;
            if (!part) {
                memcpy(at, P.keys[s].pos, sizeof at);
            } else if (cfg.path_even) {
                fcp_even_pos(P.keys, P.count, s, part / (double)FREECAM_PATH_FINE, at);
            } else {
                FcKey k;
                fcp_eval(P.keys, P.count, i / (double)(n - 1), &k);
                memcpy(at, k.pos, sizeof at);
            }
            for (int k = 0; k < 3; k++) out[i][k] = (float)at[k];
        }
        *edits = now;
    }
    plat_mutex_unlock(&P.lock);
    return n;
}

int freecam_path_sequence(FcKey keys[FCP_MAX_KEYS], FcPlan *plan) {
    FcCfg cfg = read_fc_cfg();
    plat_mutex_lock(&P.lock);
    int n = P.count;
    memcpy(keys, P.keys, sizeof P.keys);
    *plan = *path_plan(&cfg);
    plat_mutex_unlock(&P.lock);
    return n;
}

// The input script's PATH line (docs/controls.md), for tests: one step on the path or the actors, keys from 1 as the
// menu shows them. 0 for a step it does not know or cannot do.
static int path_command(const char *line) {
    char what[16] = "", who[64] = "";
    double a[4] = {0, 0, 0, 0};
    int off = 0;
    if (sscanf(line, "%15s%n", what, &off) != 1) return 0;
    int n = sscanf(line + off, "%lf %lf %lf %lf", &a[0], &a[1], &a[2], &a[3]);
    int key = (int)a[0] - 1;
    if (n < 1) sscanf(line + off, "%63s", who);
    if (!strcmp(what, "add")) return freecam_path_add_key();
    if (!strcmp(what, "clear")) return freecam_path_clear(), 1;
    if (!strcmp(what, "play")) return freecam_path_play_part(n < 1 ? 0 : key, n < 2 ? -1 : (int)a[1] - 1);
    if (!strcmp(what, "stop")) return freecam_path_play(0), 1;
    if (!strcmp(what, "pause")) return freecam_path_pause(n < 1 || a[0] != 0), 1;
    if (!strcmp(what, "seek")) return freecam_path_seek(a[0]), 1;
    if (!strcmp(what, "goto")) return freecam_path_goto(key), 1;
    if (!strcmp(what, "seconds")) return freecam_path_set_seconds(key, a[1]), 1;
    if (!strcmp(what, "curve")) return freecam_path_set_curve(key, (int)a[1]), 1;
    if (!strcmp(what, "earlier")) return freecam_path_reorder(key, -1);
    if (!strcmp(what, "move")) return freecam_path_move(a), 1;
    if (!strcmp(what, "root")) return freecam_path_set_root((int)a[0]);
    if (!strcmp(what, "bring")) return freecam_path_bring();
    if (!strcmp(what, "save")) return freecam_path_save(who);
    if (!strcmp(what, "load")) return freecam_path_load(who);
    if (!strcmp(what, "log")) {
        FreecamPathInfo pi;
        FreecamTelemetry tm;
        freecam_path_info(&pi), freecam_get_telemetry(&tm);
        rt_log("freecam: path %.2f of %.2f s, %s, camera %.2f %.2f %.2f yaw %.1f pitch %.1f fov %.1f", pi.at, pi.seconds,
               pi.paused ? "held" : pi.playing ? "playing" : "not playing", tm.pos[0], tm.pos[1], tm.pos[2], tm.yaw_deg,
               tm.pitch_deg, tm.fov_deg);
        return 1;
    }
    if (!strcmp(what, "give"))   // actor_path.c
        return actor_path_give(!strcmp(who, "link") ? ACTOR_PATH_LINK : !strcmp(who, "middle") ? ACTOR_PATH_CENTRE : ACTOR_PATH_SPAWNED,
                               1, !strstr(line, " glide")), 1;
    if (!strcmp(what, "act")) return actor_path_play(n < 1 || a[0] != 0), 1;
    if (!strcmp(what, "forget")) return actor_path_forget(), 1;
    return more_command(what, a[0]);
}

void freecam_path_command(const char *line) {
    if (!path_command(line)) rt_log("input: script: refused PATH %s", line);
}
