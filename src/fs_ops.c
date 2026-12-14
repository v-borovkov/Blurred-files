#include "app.h"
#include <glib/gstdio.h>
#include <string.h>

static gboolean on_progress_pulse_tick(gpointer user_data)
{
    AppState *state = (AppState *)user_data;
    if (!state || !state->progress_box || !gtk_widget_get_visible(state->progress_box)) {
        if (state) state->progress_pulse_id = 0;
        return G_SOURCE_REMOVE;
    }
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(state->progress_bar));
    return G_SOURCE_CONTINUE;
}

void show_file_op_progress(AppState *state, const char *text, double fraction, gboolean pulse)
{
    if (!state || !state->progress_box || !GTK_IS_WIDGET(state->progress_box)) return;
    if (pulse) {
        if (state->progress_label && text)
            gtk_label_set_text(GTK_LABEL(state->progress_label), text);
        gtk_widget_set_visible(state->progress_box, TRUE);
        gtk_progress_bar_pulse(GTK_PROGRESS_BAR(state->progress_bar));
        if (state->progress_pulse_id == 0)
            state->progress_pulse_id = g_timeout_add(90, on_progress_pulse_tick, state);
        return;
    }
    if (state->progress_pulse_id > 0) {
        g_source_remove(state->progress_pulse_id);
        state->progress_pulse_id = 0;
    }
    double clamped = CLAMP(fraction, 0.0, 1.0);
    if (state->progress_label && text)
        gtk_label_set_text(GTK_LABEL(state->progress_label), text);
    if (state->progress_bar && GTK_IS_PROGRESS_BAR(state->progress_bar)) {
        char pct[16];
        g_snprintf(pct, sizeof(pct), "%d%%", (int)(clamped * 100.0 + 0.5));
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(state->progress_bar), clamped);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(state->progress_bar), pct);
    }
    gtk_widget_set_visible(state->progress_box, TRUE);
}

void hide_file_op_progress(AppState *state)
{
    if (!state) return;
    state->op_generation++;
    if (state->progress_pulse_id > 0) {
        g_source_remove(state->progress_pulse_id);
        state->progress_pulse_id = 0;
    }
    if (state->progress_bar && GTK_IS_PROGRESS_BAR(state->progress_bar)) {
        gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(state->progress_bar), 0.0);
        gtk_progress_bar_set_text(GTK_PROGRESS_BAR(state->progress_bar), "");
    }
    if (state->progress_box && GTK_IS_WIDGET(state->progress_box))
        gtk_widget_set_visible(state->progress_box, FALSE);
}

/* --- Selection Helpers --- */
void clear_item_selection(AppState *state)
{
    if (!state->flowbox)
        return;

    for (GtkWidget *child = gtk_widget_get_first_child(state->flowbox);
         child != NULL;
         child = gtk_widget_get_next_sibling(child))
    {
        GtkWidget *btn = gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(child));
        if (btn)
        {
            gtk_widget_remove_css_class(btn, "selected");
        }
    }
    update_status_bar(state);
}

void select_all_items(AppState *state)
{
    if (!state->flowbox)
        return;

    for (GtkWidget *child = gtk_widget_get_first_child(state->flowbox);
         child != NULL;
         child = gtk_widget_get_next_sibling(child))
    {
        GtkWidget *btn = gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(child));
        if (btn)
        {
            gtk_widget_add_css_class(btn, "selected");
        }
    }
    update_status_bar(state);
}

GList *get_selected_paths(AppState *state)
{
    GList *paths = NULL;
    if (!state->flowbox)
        return NULL;

    for (GtkWidget *child = gtk_widget_get_first_child(state->flowbox);
         child != NULL;
         child = gtk_widget_get_next_sibling(child))
    {
        GtkWidget *btn = gtk_flow_box_child_get_child(GTK_FLOW_BOX_CHILD(child));
        if (btn && gtk_widget_has_css_class(btn, "selected"))
        {
            const char *p = (const char *)g_object_get_data(G_OBJECT(btn), "full-path");
            if (p)
            {
                paths = g_list_prepend(paths, g_strdup(p));
            }
        }
    }
    return g_list_reverse(paths);
}

/* --- Recursive Copy & Delete Helpers --- */
static gboolean copy_file_or_dir_recursive(GFile *src, GFile *dst, GError **error)
{
    GFileType type = g_file_query_file_type(src, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL);

    if (type == G_FILE_TYPE_DIRECTORY)
    {
        if (!g_file_make_directory_with_parents(dst, NULL, error))
        {
            if (*error && (*error)->code == G_IO_ERROR_EXISTS)
            {
                g_clear_error(error);
            }
            else
            {
                return FALSE;
            }
        }

        GFileEnumerator *enumerator = g_file_enumerate_children(
            src, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, error);
        if (!enumerator)
            return FALSE;

        GFileInfo *info;
        while ((info = g_file_enumerator_next_file(enumerator, NULL, error)) != NULL)
        {
            const char *child_name = g_file_info_get_name(info);
            GFile *child_src = g_file_get_child(src, child_name);
            GFile *child_dst = g_file_get_child(dst, child_name);

            gboolean ok = copy_file_or_dir_recursive(child_src, child_dst, error);
            g_object_unref(child_src);
            g_object_unref(child_dst);
            g_object_unref(info);

            if (!ok)
            {
                g_object_unref(enumerator);
                return FALSE;
            }
        }
        g_object_unref(enumerator);
        return TRUE;
    }
    else
    {
        return g_file_copy(src, dst, G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS, NULL, NULL, NULL, error);
    }
}

static gboolean delete_file_or_dir_recursive(GFile *target, GError **error)
{
    GFileType type = g_file_query_file_type(target, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL);

    if (type == G_FILE_TYPE_DIRECTORY)
    {
        GFileEnumerator *enumerator = g_file_enumerate_children(
            target, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, NULL, error);
        if (!enumerator)
            return FALSE;

        GFileInfo *info;
        while ((info = g_file_enumerator_next_file(enumerator, NULL, error)) != NULL)
        {
            const char *child_name = g_file_info_get_name(info);
            GFile *child = g_file_get_child(target, child_name);
            gboolean ok = delete_file_or_dir_recursive(child, error);
            g_object_unref(child);
            g_object_unref(info);
            if (!ok)
            {
                g_object_unref(enumerator);
                return FALSE;
            }
        }
        g_object_unref(enumerator);
    }

    return g_file_delete(target, NULL, error);
}

/* --- Undo / Redo Stack Recording & Execution (Ctrl+Z / Ctrl+Y) --- */
static void free_undo_action(UndoAction *act)
{
    if (!act)
        return;
    g_list_free_full(act->src_paths, g_free);
    g_list_free_full(act->dst_paths, g_free);
    g_free(act);
}

static GList *duplicate_string_list(GList *list)
{
    GList *copy = NULL;
    for (GList *l = list; l != NULL; l = l->next)
    {
        copy = g_list_prepend(copy, g_strdup((const char *)l->data));
    }
    return g_list_reverse(copy);
}

void record_undo_action(AppState *state, UndoType type, GList *src_paths, GList *dst_paths)
{
    g_list_free_full(state->redo_stack, (GDestroyNotify)free_undo_action);
    state->redo_stack = NULL;

    UndoAction *act = g_new0(UndoAction, 1);
    act->type = type;
    act->src_paths = src_paths;
    act->dst_paths = dst_paths;
    state->undo_stack = g_list_prepend(state->undo_stack, act);
}

static char *find_latest_trashed_path_for_original(const char *orig_path)
{
    char *info_dir = g_build_filename(g_get_user_data_dir(), "Trash", "info", NULL);
    char *files_dir = g_build_filename(g_get_user_data_dir(), "Trash", "files", NULL);
    GDir *d = g_dir_open(info_dir, 0, NULL);
    if (!d)
    {
        g_free(info_dir);
        g_free(files_dir);
        return NULL;
    }

    char *matched_trashed_file = NULL;
    const char *name;
    while ((name = g_dir_read_name(d)) != NULL)
    {
        if (!g_str_has_suffix(name, ".trashinfo"))
            continue;

        char *info_path = g_build_filename(info_dir, name, NULL);
        GKeyFile *kf = g_key_file_new();
        if (g_key_file_load_from_file(kf, info_path, G_KEY_FILE_NONE, NULL))
        {
            char *raw = g_key_file_get_string(kf, "Trash Info", "Path", NULL);
            if (raw)
            {
                char *unescaped = g_uri_unescape_string(raw, NULL);
                char *resolved = (unescaped && *unescaped == '/')
                                     ? g_strdup(unescaped)
                                     : g_build_filename(g_get_home_dir(), unescaped ? unescaped : raw, NULL);

                if (g_strcmp0(resolved, orig_path) == 0)
                {
                    char *base_name = g_strndup(name, strlen(name) - strlen(".trashinfo"));
                    g_free(matched_trashed_file);
                    matched_trashed_file = g_build_filename(files_dir, base_name, NULL);
                    g_free(base_name);
                }
                g_free(resolved);
                g_free(unescaped);
                g_free(raw);
            }
        }
        g_key_file_free(kf);
        g_free(info_path);
    }

    g_dir_close(d);
    g_free(info_dir);
    g_free(files_dir);
    return matched_trashed_file;
}

void perform_undo(AppState *state)
{
    if (!state->undo_stack)
        return;

    UndoAction *act = (UndoAction *)state->undo_stack->data;
    state->undo_stack = g_list_delete_link(state->undo_stack, state->undo_stack);

    gboolean any_changed = FALSE;

    if (act->type == UNDO_DELETE_COPIES)
    {
        for (GList *l = act->dst_paths; l != NULL; l = l->next)
        {
            const char *copied_path = (const char *)l->data;
            if (g_file_test(copied_path, G_FILE_TEST_EXISTS))
            {
                GFile *f = g_file_new_for_path(copied_path);
                if (delete_file_or_dir_recursive(f, NULL))
                {
                    any_changed = TRUE;
                }
                g_object_unref(f);
            }
        }
    }
    else if (act->type == UNDO_MOVE_BACK)
    {
        GList *s = act->src_paths;
        GList *d = act->dst_paths;
        while (s != NULL && d != NULL)
        {
            const char *orig_path = (const char *)s->data;
            const char *curr_path = (const char *)d->data;
            if (g_file_test(curr_path, G_FILE_TEST_EXISTS) && !g_file_test(orig_path, G_FILE_TEST_EXISTS))
            {
                GFile *f_curr = g_file_new_for_path(curr_path);
                GFile *f_orig = g_file_new_for_path(orig_path);
                if (g_file_move(f_curr, f_orig, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL))
                {
                    any_changed = TRUE;
                }
                g_object_unref(f_curr);
                g_object_unref(f_orig);
            }
            s = s->next;
            d = d->next;
        }
    }
    else if (act->type == UNDO_RESTORE_TRASH)
    {
        for (GList *l = act->src_paths; l != NULL; l = l->next)
        {
            const char *orig_path = (const char *)l->data;
            char *trashed_path = find_latest_trashed_path_for_original(orig_path);
            if (trashed_path && g_file_test(trashed_path, G_FILE_TEST_EXISTS))
            {
                char *parent_dir = g_path_get_dirname(orig_path);
                g_mkdir_with_parents(parent_dir, 0755);
                g_free(parent_dir);

                GFile *f_trash = g_file_new_for_path(trashed_path);
                GFile *f_orig = g_file_new_for_path(orig_path);
                if (g_file_move(f_trash, f_orig, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL))
                {
                    char *base = g_path_get_basename(trashed_path);
                    char *info_name = g_strdup_printf("%s.trashinfo", base);
                    char *info_path = g_build_filename(g_get_user_data_dir(), "Trash", "info", info_name, NULL);
                    g_unlink(info_path);
                    g_free(info_path);
                    g_free(info_name);
                    g_free(base);
                    any_changed = TRUE;
                }

                g_object_unref(f_trash);
                g_object_unref(f_orig);
            }
            g_free(trashed_path);
        }
    }
    if (any_changed)
    {
        state->redo_stack = g_list_prepend(state->redo_stack, act);
        if (state->current_path)
        {
            populate_directory(state, state->current_path);
        }
    }
    else
    {
        free_undo_action(act);
    }
}
void perform_redo(AppState *state)
{
    if (!state->redo_stack)
        return;
    UndoAction *act = (UndoAction *)state->redo_stack->data;
    state->redo_stack = g_list_delete_link(state->redo_stack, state->redo_stack);
    gboolean any_changed = FALSE;
    if (act->type == UNDO_DELETE_COPIES)
    {
        GList *s = act->src_paths;
        GList *d = act->dst_paths;
        while (s != NULL && d != NULL)
        {
            const char *src_path = (const char *)s->data;
            const char *dst_path = (const char *)d->data;
            if (g_file_test(src_path, G_FILE_TEST_EXISTS))
            {
                GFile *f_src = g_file_new_for_path(src_path);
                GFile *f_dst = g_file_new_for_path(dst_path);
                if (copy_file_or_dir_recursive(f_src, f_dst, NULL))
                {
                    any_changed = TRUE;
                }
                g_object_unref(f_src);
                g_object_unref(f_dst);
            }
            s = s->next;
            d = d->next;
        }
    }
    else if (act->type == UNDO_MOVE_BACK)
    {
        GList *s = act->src_paths;
        GList *d = act->dst_paths;
        while (s != NULL && d != NULL)
        {
            const char *orig_path = (const char *)s->data;
            const char *dst_path = (const char *)d->data;
            if (g_file_test(orig_path, G_FILE_TEST_EXISTS) && !g_file_test(dst_path, G_FILE_TEST_EXISTS))
            {
                GFile *f_orig = g_file_new_for_path(orig_path);
                GFile *f_dst = g_file_new_for_path(dst_path);
                if (g_file_move(f_orig, f_dst, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL))
                {
                    any_changed = TRUE;
                }
                g_object_unref(f_orig);
                g_object_unref(f_dst);
            }
            s = s->next;
            d = d->next;
        }
    }
    else if (act->type == UNDO_RESTORE_TRASH)
    {
        for (GList *l = act->src_paths; l != NULL; l = l->next)
        {
            const char *orig_path = (const char *)l->data;
            if (g_file_test(orig_path, G_FILE_TEST_EXISTS))
            {
                GFile *f_orig = g_file_new_for_path(orig_path);
                if (g_file_trash(f_orig, NULL, NULL))
                {
                    any_changed = TRUE;
                }
                g_object_unref(f_orig);
            }
        }
    }
    (void)duplicate_string_list;
    if (any_changed)
    {
        state->undo_stack = g_list_prepend(state->undo_stack, act);
        if (state->current_path)
        {
            populate_directory(state, state->current_path);
        }
    }
    else
    {
        free_undo_action(act);
    }
}
/* --- Copy / Cut / Paste (Cross-Window GdkClipboard + Shared State) --- */
static GList *g_shared_clip_paths = NULL;
static gboolean g_shared_clip_is_cut = FALSE;

static GList *resolve_clipboard_paths(AppState *state, gboolean *out_is_cut)
{
    if (state && state->clipboard_paths) {
        if (out_is_cut) *out_is_cut = state->clipboard_is_cut;
        return duplicate_string_list(state->clipboard_paths);
    }
    if (g_shared_clip_paths) {
        if (out_is_cut) *out_is_cut = g_shared_clip_is_cut;
        return duplicate_string_list(g_shared_clip_paths);
    }
    if (out_is_cut) *out_is_cut = FALSE;
    return NULL;
}

guint clipboard_available_file_count(AppState *state)
{
    GList *list = resolve_clipboard_paths(state, NULL);
    if (list) {
        guint n = g_list_length(list);
        g_list_free_full(list, g_free);
        return n;
    }
    GdkClipboard *cb = gdk_display_get_clipboard(gdk_display_get_default());
    GdkContentFormats *fmts = cb ? gdk_clipboard_get_formats(cb) : NULL;
    if (fmts && (gdk_content_formats_contain_gtype(fmts, GDK_TYPE_FILE_LIST) ||
                 gdk_content_formats_contain_mime_type(fmts, "text/uri-list")))
        return 1;
    return 0;
}

void bulk_copy_selected_items(AppState *state, gboolean is_cut)
{
    GList *paths = get_selected_paths(state);
    if (!paths) return;
    g_list_free_full(state->clipboard_paths, g_free);
    state->clipboard_paths = duplicate_string_list(paths);
    state->clipboard_is_cut = is_cut;

    g_list_free_full(g_shared_clip_paths, g_free);
    g_shared_clip_paths = duplicate_string_list(paths);
    g_shared_clip_is_cut = is_cut;

    GSList *gfiles = NULL;
    for (GList *l = paths; l != NULL; l = l->next)
        gfiles = g_slist_prepend(gfiles, g_file_new_for_path((const char *)l->data));
    gfiles = g_slist_reverse(gfiles);

    GdkFileList *fl = gdk_file_list_new_from_list(gfiles);
    GdkClipboard *clipboard = gdk_display_get_clipboard(gdk_display_get_default());
    gdk_clipboard_set(clipboard, GDK_TYPE_FILE_LIST, fl);
    g_boxed_free(GDK_TYPE_FILE_LIST, fl);
    g_slist_free_full(gfiles, g_object_unref);
    g_list_free_full(paths, g_free);
}

static char *build_unique_destination_path(const char *dest_dir, const char *basename)
{
    char *candidate = g_build_filename(dest_dir, basename, NULL);
    if (!g_file_test(candidate, G_FILE_TEST_EXISTS)) return candidate;
    g_free(candidate);
    const char *dot = strrchr(basename, '.');
    gboolean has_ext = (dot != NULL && dot != basename);
    char *stem = has_ext ? g_strndup(basename, (gsize)(dot - basename)) : g_strdup(basename);
    const char *ext = has_ext ? dot : "";
    for (int i = 1; i < 1000; i++) {
        char *alt = g_strdup_printf("%s (copy %d)%s", stem, i, ext);
        candidate = g_build_filename(dest_dir, alt, NULL);
        g_free(alt);
        if (!g_file_test(candidate, G_FILE_TEST_EXISTS)) { g_free(stem); return candidate; }
        g_free(candidate);
    }
    g_free(stem);
    return g_build_filename(dest_dir, basename, NULL);
}

typedef struct {
    AppState *state; char *dest_dir; GList *src_paths; gboolean is_cut;
    GList *recorded_srcs; GList *recorded_dsts;
} PasteTaskData;

typedef struct { AppState *state; guint gen; char *label; double fraction; } PasteProgMsg;

static gboolean on_paste_prog_idle(gpointer d) {
    PasteProgMsg *m = d;
    if (m->state && m->gen == m->state->op_generation)
        show_file_op_progress(m->state, m->label, m->fraction, FALSE);
    g_free(m->label); g_free(m);
    return G_SOURCE_REMOVE;
}

static void emit_paste_prog(AppState *s, const char *lbl, double f) {
    if (!s) return;
    PasteProgMsg *m = g_new0(PasteProgMsg, 1);
    m->state = s; m->gen = s->op_generation; m->label = g_strdup(lbl); m->fraction = f;
    g_idle_add(on_paste_prog_idle, m);
}

typedef struct { AppState *state; const char *verb; const char *name; guint idx; guint total; } CopyProgCtx;

static void on_copy_bytes_prog(goffset cur, goffset tot, gpointer d) {
    CopyProgCtx *c = d;
    double sub = (tot > 0) ? ((double)cur / (double)tot) : 0.0;
    double all = ((double)c->idx + sub) / (double)MAX(1u, c->total);
    char *lbl = g_strdup_printf("%s %u/%u: %s", c->verb, c->idx + 1, c->total, c->name);
    emit_paste_prog(c->state, lbl, all);
    g_free(lbl);
}
static gboolean copy_rec_prog(GFile *src, GFile *dst, GCancellable *can, CopyProgCtx *c, GError **err) {
    if (g_cancellable_is_cancelled(can)) return FALSE;
    if (g_file_query_file_type(src, G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, can) == G_FILE_TYPE_DIRECTORY) {
        if (!g_file_make_directory_with_parents(dst, can, err)) {
            if (*err && (*err)->code == G_IO_ERROR_EXISTS) g_clear_error(err);
            else return FALSE;
        }
        GFileEnumerator *en = g_file_enumerate_children(src, "standard::name", G_FILE_QUERY_INFO_NOFOLLOW_SYMLINKS, can, err);
        if (!en) return FALSE;
        GFileInfo *inf;
        while ((inf = g_file_enumerator_next_file(en, can, err)) != NULL) {
            const char *cn = g_file_info_get_name(inf);
            GFile *cs = g_file_get_child(src, cn), *cd = g_file_get_child(dst, cn);
            gboolean ok = copy_rec_prog(cs, cd, can, c, err);
            g_object_unref(cs); g_object_unref(cd); g_object_unref(inf);
            if (!ok) { g_object_unref(en); return FALSE; }
        }
        g_object_unref(en);
        return TRUE;
    }
    return g_file_copy(src, dst, G_FILE_COPY_OVERWRITE | G_FILE_COPY_NOFOLLOW_SYMLINKS, can, on_copy_bytes_prog, c, err);
}

static void paste_thread_fn(GTask *t, gpointer so, gpointer td, GCancellable *can) {
    (void)so;
    PasteTaskData *p = td;
    guint tot = g_list_length(p->src_paths), i = 0;
    for (GList *l = p->src_paths; l; l = l->next, i++) {
        if (g_cancellable_is_cancelled(can)) break;
        const char *sp = l->data;
        if (!g_file_test(sp, G_FILE_TEST_EXISTS)) continue;
        char *base = g_path_get_basename(sp), *dp = build_unique_destination_path(p->dest_dir, base);
        CopyProgCtx c = { p->state, p->is_cut ? "Moving" : "Copying", base, i, tot };
        char *lbl = g_strdup_printf("%s %u/%u: %s", c.verb, i + 1, tot, base);
        emit_paste_prog(p->state, lbl, (double)i / (double)MAX(1u, tot));
        g_free(lbl);
        GFile *sf = g_file_new_for_path(sp), *df = g_file_new_for_path(dp);
        GError *err = NULL;
        gboolean ok = p->is_cut ? g_file_move(sf, df, G_FILE_COPY_NONE, can, on_copy_bytes_prog, &c, &err)
                                : copy_rec_prog(sf, df, can, &c, &err);
        if (ok) {
            p->recorded_srcs = g_list_prepend(p->recorded_srcs, g_strdup(sp));
            p->recorded_dsts = g_list_prepend(p->recorded_dsts, g_strdup(dp));
        } else if (err) g_error_free(err);
        g_object_unref(sf); g_object_unref(df); g_free(dp); g_free(base);
    }
    g_task_return_boolean(t, TRUE);
}

static void on_paste_done(GObject *so, GAsyncResult *res, gpointer ud) {
    (void)so; (void)res;
    PasteTaskData *p = ud;
    hide_file_op_progress(p->state);
    g_clear_object(&p->state->op_cancellable);
    if (p->recorded_dsts) {
        record_undo_action(p->state, p->is_cut ? UNDO_MOVE_BACK : UNDO_DELETE_COPIES,
                           g_list_reverse(p->recorded_srcs), g_list_reverse(p->recorded_dsts));
        if (p->state->current_path) populate_directory(p->state, p->state->current_path);
    }
    g_list_free_full(p->src_paths, g_free); g_free(p->dest_dir); g_free(p);
}

static void start_paste_paths_job(AppState *state, GList *paths, gboolean is_cut) {
    if (!state || !paths || !state->current_path) { g_list_free_full(paths, g_free); return; }
    PasteTaskData *p = g_new0(PasteTaskData, 1);
    p->state = state; p->dest_dir = g_strdup(state->current_path);
    p->src_paths = paths; p->is_cut = is_cut;
    g_clear_object(&state->op_cancellable);
    state->op_cancellable = g_cancellable_new();
    show_file_op_progress(state, is_cut ? "Moving items..." : "Copying items...", 0.0, FALSE);
    GTask *t = g_task_new(NULL, state->op_cancellable, on_paste_done, p);
    g_task_set_task_data(t, p, NULL);
    g_task_run_in_thread(t, paste_thread_fn);
    g_object_unref(t);
}

static void on_ext_clipboard_files_read(GObject *src, GAsyncResult *res, gpointer user_data) {
    AppState *state = (AppState *)user_data;
    const GValue *val = gdk_clipboard_read_value_finish(GDK_CLIPBOARD(src), res, NULL);
    if (!val || !G_VALUE_HOLDS(val, GDK_TYPE_FILE_LIST)) return;
    GSList *list = g_value_get_boxed(val);
    GList *paths = NULL;
    for (GSList *l = list; l; l = l->next) {
        char *p = g_file_get_path(G_FILE(l->data));
        if (p) paths = g_list_prepend(paths, p);
    }
    paths = g_list_reverse(paths);
    if (paths) start_paste_paths_job(state, paths, FALSE);
}

void bulk_paste_clipboard_items(AppState *state) {
    if (!state || !state->current_path) return;
    gboolean is_cut = FALSE;
    GList *paths = resolve_clipboard_paths(state, &is_cut);
    if (paths) {
        if (is_cut) {
            g_list_free_full(state->clipboard_paths, g_free); state->clipboard_paths = NULL; state->clipboard_is_cut = FALSE;
            g_list_free_full(g_shared_clip_paths, g_free); g_shared_clip_paths = NULL; g_shared_clip_is_cut = FALSE;
        }
        start_paste_paths_job(state, paths, is_cut);
        return;
    }
    GdkClipboard *cb = gdk_display_get_clipboard(gdk_display_get_default());
    if (cb) gdk_clipboard_read_value_async(cb, GDK_TYPE_FILE_LIST, G_PRIORITY_DEFAULT, NULL, on_ext_clipboard_files_read, state);
}

/* --- Drag-and-Drop Destination Handler with Copy / Move / Cancel Modal --- */
typedef struct {
    AppState *state;
    char *dest_dir;
    GList *src_paths;
    GtkWidget *dialog;
} DropChoiceCtx;

static void free_drop_choice_ctx(gpointer p)
{
    DropChoiceCtx *c = (DropChoiceCtx *)p;
    if (!c) return;
    g_list_free_full(c->src_paths, g_free);
    g_free(c->dest_dir);
    g_free(c);
}

static void run_drop_choice_action(DropChoiceCtx *c, gboolean is_move)
{
    if (!c || !c->state || !c->dest_dir || !c->src_paths) return;
    AppState *st = c->state;
    char *dest = g_strdup(c->dest_dir);
    GList *paths = duplicate_string_list(c->src_paths);
    gtk_window_destroy(GTK_WINDOW(c->dialog));

    PasteTaskData *p = g_new0(PasteTaskData, 1);
    p->state = st;
    p->dest_dir = dest;
    p->src_paths = paths;
    p->is_cut = is_move;

    g_clear_object(&st->op_cancellable);
    st->op_cancellable = g_cancellable_new();
    show_file_op_progress(st, is_move ? "Moving items..." : "Copying items...", 0.0, FALSE);
    GTask *t = g_task_new(NULL, st->op_cancellable, on_paste_done, p);
    g_task_set_task_data(t, p, NULL);
    g_task_run_in_thread(t, paste_thread_fn);
    g_object_unref(t);
}

static void on_drop_copy_clicked(GtkButton *b, gpointer u) { (void)b; run_drop_choice_action((DropChoiceCtx *)u, FALSE); }
static void on_drop_move_clicked(GtkButton *b, gpointer u) { (void)b; run_drop_choice_action((DropChoiceCtx *)u, TRUE); }
static void on_drop_cancel_clicked(GtkButton *b, gpointer u) {
    (void)b;
    GtkWidget *dlg = GTK_WIDGET(u);
    if (dlg && GTK_IS_WINDOW(dlg)) gtk_window_destroy(GTK_WINDOW(dlg));
}

static gboolean on_drop_choice_key(GtkEventControllerKey *ctrl, guint keyval,
                                   guint kc, GdkModifierType mods, gpointer u)
{
    (void)ctrl; (void)kc; (void)mods;
    if (keyval == GDK_KEY_Escape) {
        GtkWidget *dlg = GTK_WIDGET(u);
        if (dlg && GTK_IS_WINDOW(dlg)) gtk_window_destroy(GTK_WINDOW(dlg));
        return TRUE;
    }
    return FALSE;
}

static void show_drop_copy_or_move_dialog(AppState *state, const char *dest_dir, GList *src_paths)
{
    if (!state || !state->window || !dest_dir || !src_paths) { g_list_free_full(src_paths, g_free); return; }
    guint count = g_list_length(src_paths);
    char *dest_name = g_path_get_basename(dest_dir);

    GtkWidget *win = gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(win), "Drop Action");
    gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(state->window));
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win), 380, 195);
    gtk_widget_add_css_class(win, "settings-modal-window");

    GtkEventController *kc = gtk_event_controller_key_new();
    g_signal_connect(kc, "key-pressed", G_CALLBACK(on_drop_choice_key), win);
    gtk_widget_add_controller(win, kc);

    GtkWidget *ov = gtk_overlay_new(), *bg = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(bg), on_draw_modal_squircle, NULL, NULL);
    blurred_theme_register_canvas(bg);
    gtk_overlay_set_child(GTK_OVERLAY(ov), bg);

    GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    gtk_widget_add_css_class(vbox, "squircle-modal-inner");

    GtkWidget *hdl = gtk_window_handle_new(), *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(hdr, "settings-modal-header");
    char *title_s = g_strdup_printf("Drop %u Item%s into \"%s\"", count, count == 1 ? "" : "s", dest_name);
    GtkWidget *tl = gtk_label_new(title_s); g_free(title_s);
    gtk_widget_add_css_class(tl, "settings-modal-title"); gtk_widget_set_hexpand(tl, TRUE); gtk_widget_set_halign(tl, GTK_ALIGN_START);
    GtkWidget *cb = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(cb, "win-ctrl-btn"); gtk_widget_add_css_class(cb, "modal-close-btn"); gtk_widget_set_size_request(cb, 28, 28);
    g_signal_connect(cb, "clicked", G_CALLBACK(on_drop_cancel_clicked), win);
    gtk_box_append(GTK_BOX(hdr), tl); gtk_box_append(GTK_BOX(hdr), cb);
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(hdl), hdr); gtk_box_append(GTK_BOX(vbox), hdl);

    GtkWidget *sub = gtk_label_new("Choose whether to copy or move the dropped items:");
    gtk_widget_add_css_class(sub, "settings-row-sub"); gtk_widget_set_halign(sub, GTK_ALIGN_START);
    gtk_box_append(GTK_BOX(vbox), sub);

    GtkWidget *btn_row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_halign(btn_row, GTK_ALIGN_END);
    GtkWidget *b_cancel = gtk_button_new_with_label("Cancel"); gtk_widget_add_css_class(b_cancel, "modal-secondary-btn");
    g_signal_connect(b_cancel, "clicked", G_CALLBACK(on_drop_cancel_clicked), win);
    GtkWidget *b_copy = gtk_button_new_with_label("Copy Here"); gtk_widget_add_css_class(b_copy, "modal-secondary-btn");
    GtkWidget *b_move = gtk_button_new_with_label("Move Here"); gtk_widget_add_css_class(b_move, "modal-primary-btn");

    DropChoiceCtx *ctx = g_new0(DropChoiceCtx, 1);
    ctx->state = state; ctx->dest_dir = g_strdup(dest_dir); ctx->src_paths = src_paths; ctx->dialog = win;
    g_object_set_data_full(G_OBJECT(win), "drop-choice-ctx", ctx, free_drop_choice_ctx);
    g_signal_connect(b_copy, "clicked", G_CALLBACK(on_drop_copy_clicked), ctx);
    g_signal_connect(b_move, "clicked", G_CALLBACK(on_drop_move_clicked), ctx);

    gtk_box_append(GTK_BOX(btn_row), b_cancel); gtk_box_append(GTK_BOX(btn_row), b_copy); gtk_box_append(GTK_BOX(btn_row), b_move);
    gtk_box_append(GTK_BOX(vbox), btn_row);
    gtk_overlay_add_overlay(GTK_OVERLAY(ov), vbox); gtk_window_set_child(GTK_WINDOW(win), ov);
    g_free(dest_name); gtk_window_present(GTK_WINDOW(win));
}
gboolean move_dropped_files_to_directory(AppState *state, const GValue *value, const char *dest_dir, gboolean to_trash)
{
    GList *files_to_move = NULL;
    if (G_VALUE_HOLDS(value, GDK_TYPE_FILE_LIST)) {
        for (GSList *l = g_value_get_boxed(value); l != NULL; l = l->next)
            files_to_move = g_list_prepend(files_to_move, g_object_ref(G_FILE(l->data)));
        files_to_move = g_list_reverse(files_to_move);
    } else if (G_VALUE_HOLDS(value, G_TYPE_FILE)) {
        files_to_move = g_list_prepend(files_to_move, g_object_ref(G_FILE(g_value_get_object(value))));
    } else return FALSE;

    if (to_trash) {
        gboolean any_moved = FALSE;
        GList *recorded_srcs = NULL;
        for (GList *l = files_to_move; l != NULL; l = l->next) {
            char *sp = g_file_get_path(G_FILE(l->data));
            if (!sp) continue;
            if (g_file_trash(G_FILE(l->data), NULL, NULL)) { any_moved = TRUE; recorded_srcs = g_list_prepend(recorded_srcs, g_strdup(sp)); }
            g_free(sp);
        }
        if (recorded_srcs) record_undo_action(state, UNDO_RESTORE_TRASH, g_list_reverse(recorded_srcs), NULL);
        g_list_free_full(files_to_move, g_object_unref);
        if (any_moved && state->current_path) populate_directory(state, state->current_path);
        return any_moved;
    }

    if (!dest_dir) { g_list_free_full(files_to_move, g_object_unref); return FALSE; }
    GList *valid_paths = NULL;
    for (GList *l = files_to_move; l != NULL; l = l->next) {
        char *sp = g_file_get_path(G_FILE(l->data));
        if (!sp) continue;
        char *parent = g_path_get_dirname(sp);
        if (g_strcmp0(sp, dest_dir) != 0 && g_strcmp0(parent, dest_dir) != 0) valid_paths = g_list_prepend(valid_paths, sp);
        else g_free(sp);
        g_free(parent);
    }
    valid_paths = g_list_reverse(valid_paths);
    g_list_free_full(files_to_move, g_object_unref);
    if (!valid_paths) return FALSE;

    if (g_test_initialized() || !state->window || !gtk_widget_get_mapped(state->window)) {
        gboolean moved = FALSE;
        GList *r_srcs = NULL, *r_dsts = NULL;
        for (GList *l = valid_paths; l; l = l->next) {
            const char *sp = (const char *)l->data;
            char *bn = g_path_get_basename(sp), *dp = g_build_filename(dest_dir, bn, NULL);
            GFile *sf = g_file_new_for_path(sp), *df = g_file_new_for_path(dp);
            if (g_file_move(sf, df, G_FILE_COPY_NONE, NULL, NULL, NULL, NULL)) { moved = TRUE; r_srcs = g_list_prepend(r_srcs, g_strdup(sp)); r_dsts = g_list_prepend(r_dsts, g_strdup(dp)); }
            g_object_unref(sf); g_object_unref(df); g_free(dp); g_free(bn);
        }
        if (r_srcs) record_undo_action(state, UNDO_MOVE_BACK, g_list_reverse(r_srcs), g_list_reverse(r_dsts));
        g_list_free_full(valid_paths, g_free);
        if (moved && state->current_path) populate_directory(state, state->current_path);
        return moved;
    }
    show_drop_copy_or_move_dialog(state, dest_dir, valid_paths);
    return TRUE;
}

/* --- Trash, Restore & Empty Trash --- */
void bulk_trash_selected_items(AppState *state)
{
    GList *paths = get_selected_paths(state);
    if (!paths)
        return;
    gboolean in_trash = is_current_dir_trash(state);
    gboolean any_changed = FALSE;
    GList *trashed_srcs = NULL;
    for (GList *l = paths; l != NULL; l = l->next)
    {
        const char *item_path = (const char *)l->data;
        GFile *file = g_file_new_for_path(item_path);
        GError *err = NULL;
        if (in_trash)
        {
            if (delete_file_or_dir_recursive(file, &err))
            {
                any_changed = TRUE;
                char *base = g_path_get_basename(item_path);
                char *info_name = g_strdup_printf("%s.trashinfo", base);
                char *info_path = g_build_filename(g_get_user_data_dir(), "Trash", "info", info_name, NULL);
                g_unlink(info_path);
                g_free(info_path);
                g_free(info_name);
                g_free(base);
            }
            else if (err)
            {
                g_warning("Permanent delete failed: %s", err->message);
                g_error_free(err);
            }
        }
        else
        {
            if (g_file_trash(file, NULL, &err))
            {
                any_changed = TRUE;
                trashed_srcs = g_list_prepend(trashed_srcs, g_strdup(item_path));
            }
            else if (err)
            {
                g_warning("Move to trash failed: %s", err->message);
                g_error_free(err);
            }
        }
        g_object_unref(file);
    }
    if (trashed_srcs != NULL)
    {
        record_undo_action(state, UNDO_RESTORE_TRASH, g_list_reverse(trashed_srcs), NULL);
    }
    g_list_free_full(paths, g_free);
    if (any_changed && state->current_path)
    {
        populate_directory(state, state->current_path);
    }
}
void bulk_restore_selected_trash_items(AppState *state)
{
    if (!is_current_dir_trash(state))
        return;
    GList *paths = get_selected_paths(state);
    if (!paths)
        return;
    gboolean any_restored = FALSE;
    for (GList *l = paths; l != NULL; l = l->next)
    {
        const char *trashed_path = (const char *)l->data;
        char *base = g_path_get_basename(trashed_path);
        char *info_name = g_strdup_printf("%s.trashinfo", base);
        char *info_path = g_build_filename(g_get_user_data_dir(), "Trash", "info", info_name, NULL);
        GKeyFile *kf = g_key_file_new();
        char *dest_path = NULL;
        if (g_key_file_load_from_file(kf, info_path, G_KEY_FILE_NONE, NULL))
        {
            char *raw_path = g_key_file_get_string(kf, "Trash Info", "Path", NULL);
            if (raw_path)
            {
                char *unescaped = g_uri_unescape_string(raw_path, NULL);
                if (unescaped && *unescaped == '/')
                {
                    dest_path = unescaped;
                }
                else
                {
                    g_free(unescaped);
                    dest_path = g_build_filename(g_get_home_dir(), raw_path, NULL);
                }
                g_free(raw_path);
            }
        }
        g_key_file_free(kf);
        if (!dest_path)
        {
            dest_path = g_build_filename(g_get_home_dir(), base, NULL);
        }
        char *parent_dir = g_path_get_dirname(dest_path);
        g_mkdir_with_parents(parent_dir, 0755);
        g_free(parent_dir);
        GFile *src = g_file_new_for_path(trashed_path);
        GFile *dst = g_file_new_for_path(dest_path);
        GError *err = NULL;
        if (g_file_move(src, dst, G_FILE_COPY_NONE, NULL, NULL, NULL, &err))
        {
            g_unlink(info_path);
            any_restored = TRUE;
        }
        else if (err)
        {
            g_warning("Restore failed: %s", err->message);
            g_error_free(err);
        }
        g_object_unref(src);
        g_object_unref(dst);
        g_free(dest_path);
        g_free(info_path);
        g_free(info_name);
        g_free(base);
    }
    g_list_free_full(paths, g_free);
    if (any_restored && state->current_path)
    {
        populate_directory(state, state->current_path);
    }
}
static void clear_directory_contents(const char *dir_path)
{
    GDir *d = g_dir_open(dir_path, 0, NULL);
    if (!d)
        return;
    const char *name;
    while ((name = g_dir_read_name(d)) != NULL)
    {
        char *full = g_build_filename(dir_path, name, NULL);
        GFile *f = g_file_new_for_path(full);
        delete_file_or_dir_recursive(f, NULL);
        g_object_unref(f);
        g_free(full);
    }
    g_dir_close(d);
}
static void empty_trash_thread_func(GTask *task,
                                    gpointer source_object,
                                    gpointer task_data,
                                    GCancellable *cancellable)
{
    (void)source_object;
    (void)task_data;
    (void)cancellable;
    char *trash_files = g_build_filename(g_get_user_data_dir(), "Trash", "files", NULL);
    char *trash_info = g_build_filename(g_get_user_data_dir(), "Trash", "info", NULL);
    clear_directory_contents(trash_files);
    clear_directory_contents(trash_info);
    g_free(trash_files);
    g_free(trash_info);
    g_task_return_boolean(task, TRUE);
}
static void on_empty_trash_finished(GObject *source_object, GAsyncResult *res, gpointer user_data)
{
    (void)res;
    GtkWidget *window = GTK_WIDGET(source_object);
    AppState *state = (AppState *)user_data;
    if (GTK_IS_WINDOW(window) && gtk_widget_get_root(window) != NULL &&
        state && state->current_path && GTK_IS_WIDGET(state->flowbox))
    {
        populate_directory(state, state->current_path);
    }
}
void empty_trash_completely(AppState *state)
{
    if (!state || !state->window)
        return;
    GTask *task = g_task_new(state->window, NULL, on_empty_trash_finished, state);
    g_task_run_in_thread(task, empty_trash_thread_func);
    g_object_unref(task);
}
/* --- Archive Compression, Extraction (.zip/.tar.gz/.7z/.rar) & Preview --- */
gboolean is_supported_archive_name(const char *name)
{
    if (!name) return FALSE;
    char *low = g_ascii_strdown(name, -1);
    const char *exts[] = {
        ".zip", ".7z", ".tar.gz", ".tgz", ".tar.xz", ".txz",
        ".tar.zst", ".tzst", ".tar.bz2", ".tbz2", ".tar", ".rar", NULL
    };
    gboolean match = FALSE;
    for (int i = 0; exts[i] != NULL; i++) {
        if (g_str_has_suffix(low, exts[i])) { match = TRUE; break; }
    }
    g_free(low);
    return match;
}

static gboolean is_tar_like(const char *low)
{
    return g_str_has_suffix(low, ".tar.gz") || g_str_has_suffix(low, ".tgz") ||
           g_str_has_suffix(low, ".tar.xz") || g_str_has_suffix(low, ".txz") ||
           g_str_has_suffix(low, ".tar.zst") || g_str_has_suffix(low, ".tzst") ||
           g_str_has_suffix(low, ".tar.bz2") || g_str_has_suffix(low, ".tbz2") ||
           g_str_has_suffix(low, ".tar");
}

static char *find_7z_binary(void)
{
    const char *cands[] = {"7z", "7zz", "7za", NULL};
    for (int i = 0; cands[i]; i++) {
        char *p = g_find_program_in_path(cands[i]);
        if (p) return p;
    }
    return NULL;
}

typedef struct {
    AppState *state;
    char *cwd;
    GList *paths;
    gboolean is_extract;
    gboolean use_tar_gz;
} ArchiveJobData;

static guint count_archive_entries(const char *arch_path)
{
    char *base = g_path_get_basename(arch_path);
    char *low = g_ascii_strdown(base, -1);
    GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);

    if (is_tar_like(low)) {
        g_ptr_array_add(argv, g_strdup("tar"));
        g_ptr_array_add(argv, g_strdup("-tf"));
        g_ptr_array_add(argv, g_strdup(arch_path));
    } else if (g_str_has_suffix(low, ".zip") && g_find_program_in_path("unzip")) {
        g_ptr_array_add(argv, g_strdup("unzip"));
        g_ptr_array_add(argv, g_strdup("-Z1"));
        g_ptr_array_add(argv, g_strdup(arch_path));
    } else {
        char *bin7z = find_7z_binary();
        if (bin7z) {
            g_ptr_array_add(argv, bin7z);
            g_ptr_array_add(argv, g_strdup("l"));
            g_ptr_array_add(argv, g_strdup("-ba"));
            g_ptr_array_add(argv, g_strdup(arch_path));
        }
    }
    g_free(low);
    g_free(base);

    if (argv->len == 0) {
        g_ptr_array_free(argv, TRUE);
        return 1;
    }
    g_ptr_array_add(argv, NULL);

    GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
    g_subprocess_launcher_unsetenv(l, "LD_PRELOAD");
    GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, NULL);
    g_object_unref(l);
    g_ptr_array_free(argv, TRUE);
    if (!p) return 1;

    char *out = NULL;
    g_subprocess_communicate_utf8(p, NULL, NULL, &out, NULL, NULL);
    g_object_unref(p);
    guint lines = 0;
    if (out) {
        for (const char *c = out; *c; c++)
            if (*c == 10) lines++;
        g_free(out);
    }
    return MAX(1u, lines);
}

static void archive_worker_thread(GTask *task, gpointer so, gpointer td, GCancellable *can)
{
    (void)so;
    ArchiveJobData *job = (ArchiveJobData *)td;
    guint total_archives = g_list_length(job->paths);
    guint idx = 0;

    if (!job->is_extract) {
        char *first_base = g_path_get_basename((const char *)job->paths->data);
        char *arch_name = g_strdup_printf("%s%s", total_archives > 1 ? "Archive" : first_base,
                                          job->use_tar_gz ? ".tar.gz" : ".zip");
        char *uniq = build_unique_destination_path(job->cwd, arch_name);
        char *final_base = g_path_get_basename(uniq);

        GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
        if (job->use_tar_gz) {
            g_ptr_array_add(argv, g_strdup("tar"));
            g_ptr_array_add(argv, g_strdup("--warning=no-file-changed"));
            g_ptr_array_add(argv, g_strdup("-czvf"));
            g_ptr_array_add(argv, g_strdup_printf("./%s", final_base));
        } else {
            g_ptr_array_add(argv, g_strdup("zip"));
            g_ptr_array_add(argv, g_strdup("-r"));
            g_ptr_array_add(argv, g_strdup_printf("./%s", final_base));
        }
        for (GList *l = job->paths; l; l = l->next) {
            char *b = g_path_get_basename((const char *)l->data);
            g_ptr_array_add(argv, g_strdup_printf("./%s", b));
            g_free(b);
        }
        g_ptr_array_add(argv, NULL);

        char *msg = g_strdup_printf("Creating %s...", final_base);
        emit_paste_prog(job->state, msg, 0.15);
        g_free(msg);

        GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE);
        g_subprocess_launcher_unsetenv(l, "LD_PRELOAD");
        g_subprocess_launcher_set_cwd(l, job->cwd);
        GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, NULL);
        g_object_unref(l);
        g_ptr_array_free(argv, TRUE);

        if (p) {
            GInputStream *in = g_subprocess_get_stdout_pipe(p);
            GDataInputStream *din = g_data_input_stream_new(in);
            guint done_lines = 0;
            char *line;
            while (!g_cancellable_is_cancelled(can) &&
                   (line = g_data_input_stream_read_line(din, NULL, can, NULL)) != NULL) {
                done_lines++;
                double frac = MIN(0.95, 0.15 + 0.80 * (1.0 - exp(-(double)done_lines / 25.0)));
                char *lbl = g_strdup_printf("Archiving: %s", final_base);
                emit_paste_prog(job->state, lbl, frac);
                g_free(lbl);
                g_free(line);
            }
            if (g_cancellable_is_cancelled(can)) g_subprocess_force_exit(p);
            g_subprocess_wait(p, NULL, NULL);
            g_object_unref(din);
            g_object_unref(p);
        }
        g_free(final_base); g_free(uniq); g_free(arch_name); g_free(first_base);
        g_task_return_boolean(task, TRUE);
        return;
    }

    for (GList *l = job->paths; l; l = l->next, idx++) {
        if (g_cancellable_is_cancelled(can)) break;
        const char *arch_path = (const char *)l->data;
        char *base = g_path_get_basename(arch_path);
        char *low = g_ascii_strdown(base, -1);

        char *prep_lbl = g_strdup_printf("Inspecting %s...", base);
        emit_paste_prog(job->state, prep_lbl, (double)idx / (double)MAX(1u, total_archives));
        g_free(prep_lbl);

        guint total_entries = count_archive_entries(arch_path);
        GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);

        if (is_tar_like(low)) {
            g_ptr_array_add(argv, g_strdup("tar"));
            g_ptr_array_add(argv, g_strdup("-xvf"));
            g_ptr_array_add(argv, g_strdup(arch_path));
        } else if (g_str_has_suffix(low, ".zip") && g_find_program_in_path("unzip")) {
            g_ptr_array_add(argv, g_strdup("unzip"));
            g_ptr_array_add(argv, g_strdup("-o"));
            g_ptr_array_add(argv, g_strdup(arch_path));
        } else {
            char *bin7z = find_7z_binary();
            if (bin7z) {
                g_ptr_array_add(argv, bin7z);
                g_ptr_array_add(argv, g_strdup("x"));
                g_ptr_array_add(argv, g_strdup("-y"));
                g_ptr_array_add(argv, g_strdup("-bb1"));
                g_ptr_array_add(argv, g_strdup(arch_path));
            }
        }
        g_free(low);

        if (argv->len == 0) {
            g_ptr_array_free(argv, TRUE);
            g_free(base);
            continue;
        }
        g_ptr_array_add(argv, NULL);

        GSubprocessLauncher *launcher = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_MERGE);
        g_subprocess_launcher_unsetenv(launcher, "LD_PRELOAD");
        g_subprocess_launcher_set_cwd(launcher, job->cwd);
        GSubprocess *proc = g_subprocess_launcher_spawnv(launcher, (const char *const *)argv->pdata, NULL);
        g_object_unref(launcher);
        g_ptr_array_free(argv, TRUE);

        if (proc) {
            GInputStream *in = g_subprocess_get_stdout_pipe(proc);
            GDataInputStream *din = g_data_input_stream_new(in);
            guint done_lines = 0;
            char *line;
            while (!g_cancellable_is_cancelled(can) &&
                   (line = g_data_input_stream_read_line(din, NULL, can, NULL)) != NULL) {
                done_lines++;
                double sub = CLAMP((double)done_lines / (double)total_entries, 0.0, 0.99);
                double all = ((double)idx + sub) / (double)MAX(1u, total_archives);
                char *lbl = g_strdup_printf("Extracting %s", base);
                emit_paste_prog(job->state, lbl, all);
                g_free(lbl);
                g_free(line);
            }
            if (g_cancellable_is_cancelled(can)) g_subprocess_force_exit(proc);
            g_subprocess_wait(proc, NULL, NULL);
            g_object_unref(din);
            g_object_unref(proc);
        }
        g_free(base);
    }
    g_task_return_boolean(task, TRUE);
}

static void on_archive_job_done(GObject *so, GAsyncResult *res, gpointer ud)
{
    (void)so; (void)res;
    ArchiveJobData *job = (ArchiveJobData *)ud;
    if (job->state) {
        hide_file_op_progress(job->state);
        g_clear_object(&job->state->op_cancellable);
        if (job->state->current_path && GTK_IS_WIDGET(job->state->flowbox))
            populate_directory(job->state, job->state->current_path);
    }
    g_list_free_full(job->paths, g_free);
    g_free(job->cwd);
    g_free(job);
}


static void start_archive_job(AppState *state, GList *paths, gboolean is_extract, gboolean use_tar_gz)
{
if (!state || !paths || !state->current_path) {
g_list_free_full(paths, g_free);
return;
}
ArchiveJobData *job = g_new0(ArchiveJobData, 1);
job->state = state;
job->cwd = g_strdup(state->current_path);
job->paths = paths;
job->is_extract = is_extract;
job->use_tar_gz = use_tar_gz;
g_clear_object(&state->op_cancellable);
state->op_cancellable = g_cancellable_new();
show_file_op_progress(state, is_extract ? "Extracting..." : "Archiving...", 0.0, FALSE);
GTask *t = g_task_new(NULL, state->op_cancellable, on_archive_job_done, job);
g_task_set_task_data(t, job, NULL);
g_task_run_in_thread(t, archive_worker_thread);
g_object_unref(t);
}
void bulk_compress_selected_items(AppState *state, gboolean use_tar_gz)
{
GList *paths = get_selected_paths(state);
if (paths) start_archive_job(state, paths, FALSE, use_tar_gz);
}
void bulk_extract_selected_archives(AppState *state)
{
GList *paths = get_selected_paths(state);
if (paths) start_archive_job(state, paths, TRUE, FALSE);
}
/* --- Archive Contents Preview Modal on Left-Click --- */
typedef struct {
AppState *state;
char *archive_path;
GtkWidget *dialog;
} ArchivePreviewCtx;
static void free_archive_preview_ctx(gpointer p)
{
ArchivePreviewCtx *c = (ArchivePreviewCtx *)p;
if (!c) return;
g_free(c->archive_path);
g_free(c);
}
static void on_arch_preview_extract_clicked(GtkButton *btn, gpointer user_data)
{
(void)btn;
ArchivePreviewCtx *c = (ArchivePreviewCtx *)user_data;
AppState *st = c->state;
GList *list = g_list_append(NULL, g_strdup(c->archive_path));
gtk_window_destroy(GTK_WINDOW(c->dialog));
start_archive_job(st, list, TRUE, FALSE);
}
static void on_arch_preview_close_clicked(GtkButton *btn, gpointer user_data)
{
(void)btn;
GtkWidget *dlg = GTK_WIDGET(user_data);
if (dlg && GTK_IS_WINDOW(dlg))
gtk_window_destroy(GTK_WINDOW(dlg));
}
static gboolean on_arch_preview_key_pressed(GtkEventControllerKey *ctrl, guint keyval,
guint keycode, GdkModifierType mods, gpointer user_data)
{
(void)ctrl; (void)keycode; (void)mods;
if (keyval == GDK_KEY_Escape) {
GtkWidget *dlg = GTK_WIDGET(user_data);
if (dlg && GTK_IS_WINDOW(dlg))
gtk_window_destroy(GTK_WINDOW(dlg));
return TRUE;
}
return FALSE;
}
static GPtrArray *read_archive_entry_names(const char *arch_path)
{
GPtrArray *entries = g_ptr_array_new_with_free_func(g_free);
char *base = g_path_get_basename(arch_path);
char *low = g_ascii_strdown(base, -1);
gboolean is_7z_fmt = FALSE;
GPtrArray *argv = g_ptr_array_new_with_free_func(g_free);
if (is_tar_like(low)) {
g_ptr_array_add(argv, g_strdup("tar"));
g_ptr_array_add(argv, g_strdup("-tf"));
g_ptr_array_add(argv, g_strdup(arch_path));
} else if (g_str_has_suffix(low, ".zip") && g_find_program_in_path("unzip")) {
g_ptr_array_add(argv, g_strdup("unzip"));
g_ptr_array_add(argv, g_strdup("-Z1"));
g_ptr_array_add(argv, g_strdup(arch_path));
} else {
char *bin7z = find_7z_binary();
if (bin7z) {
is_7z_fmt = TRUE;
g_ptr_array_add(argv, bin7z);
g_ptr_array_add(argv, g_strdup("l"));
g_ptr_array_add(argv, g_strdup("-ba"));
g_ptr_array_add(argv, g_strdup(arch_path));
}
}
g_free(low);
g_free(base);
if (argv->len == 0) {
g_ptr_array_free(argv, TRUE);
return entries;
}
g_ptr_array_add(argv, NULL);
GSubprocessLauncher *l = g_subprocess_launcher_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE);
g_subprocess_launcher_unsetenv(l, "LD_PRELOAD");
GSubprocess *p = g_subprocess_launcher_spawnv(l, (const char *const *)argv->pdata, NULL);
g_object_unref(l);
g_ptr_array_free(argv, TRUE);
if (!p) return entries;
char *out = NULL;
g_subprocess_communicate_utf8(p, NULL, NULL, &out, NULL, NULL);
g_object_unref(p);
if (out) {
char **lines = g_strsplit(out, "\n", -1);
for (int i = 0; lines[i] != NULL; i++) {
char *ln = lines[i];
size_t len = strlen(ln);
if (len > 0 && ln[len - 1] == '\r') ln[--len] = '\0';
if (len == 0) continue;
if (is_7z_fmt) {
if (len > 53) {
const char *name_part = ln + 53;
while (*name_part == ' ') name_part++;
if (*name_part != '\0')
g_ptr_array_add(entries, g_strdup(name_part));
}
} else {
g_ptr_array_add(entries, g_strdup(ln));
}
}
g_strfreev(lines);
g_free(out);
}
return entries;
}
void show_archive_preview_dialog(AppState *state, const char *archive_path)
{
if (!state || !archive_path || !state->window) return;
GPtrArray *entries = read_archive_entry_names(archive_path);
char *base = g_path_get_basename(archive_path);
GtkWidget *win = gtk_window_new();
gtk_window_set_title(GTK_WINDOW(win), "Archive Preview");
gtk_window_set_transient_for(GTK_WINDOW(win), GTK_WINDOW(state->window));
gtk_window_set_modal(GTK_WINDOW(win), FALSE);
gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
gtk_window_set_default_size(GTK_WINDOW(win), 500, 440);
gtk_widget_add_css_class(win, "settings-modal-window");
GtkEventController *kc = gtk_event_controller_key_new();
g_signal_connect(kc, "key-pressed", G_CALLBACK(on_arch_preview_key_pressed), win);
gtk_widget_add_controller(win, kc);
GtkWidget *overlay = gtk_overlay_new();
GtkWidget *bg = gtk_drawing_area_new();
gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(bg), on_draw_modal_squircle, NULL, NULL);
blurred_theme_register_canvas(bg);
gtk_overlay_set_child(GTK_OVERLAY(overlay), bg);
GtkWidget *vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
gtk_widget_add_css_class(vbox, "squircle-modal-inner");
GtkWidget *handle = gtk_window_handle_new();
GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
gtk_widget_add_css_class(hdr, "settings-modal-header");
GtkWidget *ico = gtk_image_new_from_icon_name("package-x-generic");
gtk_image_set_pixel_size(GTK_IMAGE(ico), 18);
gtk_widget_add_css_class(ico, "settings-header-icon");
char *title_txt = g_strdup_printf("%s  (%u item%s)", base, entries->len, entries->len == 1 ? "" : "s");
GtkWidget *title = gtk_label_new(title_txt);
g_free(title_txt);
gtk_widget_add_css_class(title, "settings-modal-title");
gtk_widget_set_hexpand(title, TRUE);
gtk_widget_set_halign(title, GTK_ALIGN_START);
gtk_label_set_ellipsize(GTK_LABEL(title), PANGO_ELLIPSIZE_MIDDLE);
GtkWidget *close_btn = gtk_button_new_from_icon_name("window-close-symbolic");
gtk_widget_add_css_class(close_btn, "win-ctrl-btn");
gtk_widget_add_css_class(close_btn, "modal-close-btn");
gtk_widget_set_size_request(close_btn, 28, 28);
g_signal_connect(close_btn, "clicked", G_CALLBACK(on_arch_preview_close_clicked), win);
gtk_box_append(GTK_BOX(hdr), ico);
gtk_box_append(GTK_BOX(hdr), title);
gtk_box_append(GTK_BOX(hdr), close_btn);
gtk_window_handle_set_child(GTK_WINDOW_HANDLE(handle), hdr);
gtk_box_append(GTK_BOX(vbox), handle);
GtkWidget *sw = gtk_scrolled_window_new();
gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sw), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
gtk_widget_set_vexpand(sw, TRUE);
GtkWidget *list_box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 5);
if (entries->len == 0) {
GtkWidget *empty = gtk_label_new("Empty or unreadable archive");
gtk_widget_add_css_class(empty, "settings-row-sub");
gtk_box_append(GTK_BOX(list_box), empty);
} else {
guint max_show = MIN(entries->len, 400u);
for (guint i = 0; i < max_show; i++) {
const char *ename = (const char *)g_ptr_array_index(entries, i);
gboolean is_folder = g_str_has_suffix(ename, "/");
GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
gtk_widget_add_css_class(row, "settings-row");
GtkWidget *eico = gtk_image_new_from_icon_name(is_folder ? "folder" : "text-x-generic");
gtk_image_set_pixel_size(GTK_IMAGE(eico), 18);
GtkWidget *elbl = gtk_label_new(ename);
gtk_widget_add_css_class(elbl, "settings-row-title");
gtk_widget_set_hexpand(elbl, TRUE);
gtk_widget_set_halign(elbl, GTK_ALIGN_START);
gtk_label_set_ellipsize(GTK_LABEL(elbl), PANGO_ELLIPSIZE_MIDDLE);
gtk_box_append(GTK_BOX(row), eico);
gtk_box_append(GTK_BOX(row), elbl);
gtk_box_append(GTK_BOX(list_box), row);
}
}
gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sw), list_box);
gtk_box_append(GTK_BOX(vbox), sw);
GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
gtk_widget_set_halign(footer, GTK_ALIGN_END);
gtk_widget_set_margin_top(footer, 4);
GtkWidget *btn_cancel = gtk_button_new_with_label("Close");
gtk_widget_add_css_class(btn_cancel, "modal-secondary-btn");
g_signal_connect(btn_cancel, "clicked", G_CALLBACK(on_arch_preview_close_clicked), win);
GtkWidget *btn_extract = gtk_button_new_with_label("Extract Here");
gtk_widget_add_css_class(btn_extract, "modal-primary-btn");
ArchivePreviewCtx *ctx = g_new0(ArchivePreviewCtx, 1);
ctx->state = state;
ctx->archive_path = g_strdup(archive_path);
ctx->dialog = win;
g_object_set_data_full(G_OBJECT(win), "arch-preview-ctx", ctx, free_archive_preview_ctx);
g_signal_connect(btn_extract, "clicked", G_CALLBACK(on_arch_preview_extract_clicked), ctx);
gtk_box_append(GTK_BOX(footer), btn_cancel);
gtk_box_append(GTK_BOX(footer), btn_extract);
gtk_box_append(GTK_BOX(vbox), footer);
gtk_overlay_add_overlay(GTK_OVERLAY(overlay), vbox);
gtk_window_set_child(GTK_WINDOW(win), overlay);
g_ptr_array_free(entries, TRUE);
g_free(base);
gtk_window_present(GTK_WINDOW(win));
}
/* --- Open Directory in Terminal --- */
void open_directory_in_terminal(const char *dir_path)
{
    if (!dir_path || !g_file_test(dir_path, G_FILE_TEST_IS_DIR))
        return;
    const char *env_term = g_getenv("TERMINAL");
    const char *candidates[] = {
        env_term,
        "foot",
        "kitty",
        "alacritty",
        "wezterm",
        "ghostty",
        "gnome-terminal",
        "konsole",
        "xfce4-terminal",
        "xterm",
        NULL};
    for (int i = 0; i < (int)G_N_ELEMENTS(candidates) - 1; i++)
    {
        const char *term = candidates[i];
        if (!term || *term == '\0')
            continue;
        char *found = g_find_program_in_path(term);
        if (found != NULL)
        {
            const char *argv[] = {found, NULL};
            GError *err = NULL;
            if (g_spawn_async(dir_path, (char **)argv, NULL,
                              G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, &err))
            {
                g_free(found);
                return;
            }
            if (err)
            {
                g_warning("Terminal launch failed (%s): %s", found, err->message);
                g_error_free(err);
            }
            g_free(found);
        }
    }
    g_warning("No supported terminal emulator found in PATH.");
}