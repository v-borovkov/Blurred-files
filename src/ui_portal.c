#include "app.h"
#include <string.h>

typedef struct {
    AppState *state;
    GtkWidget *window;
    GtkWidget *filename_entry;
    GtkWidget *confirm_btn;
    GDBusMethodInvocation *invocation;
    gboolean is_save;
    gboolean multiple;
    gboolean directory;
    gboolean completed;
} PortalChooserCtx;

static void finish_portal_response(PortalChooserCtx *ctx, guint32 response_code, GPtrArray *uris)
{
    if (!ctx || ctx->completed)
        return;
    ctx->completed = TRUE;

    if (ctx->invocation)
    {
        GVariantBuilder b;
        g_variant_builder_init(&b, G_VARIANT_TYPE_VARDICT);
        if (response_code == 0 && uris && uris->len > 0)
        {
            g_ptr_array_add(uris, NULL);
            g_variant_builder_add(&b, "{sv}", "uris",
                                  g_variant_new_strv((const gchar *const *)uris->pdata, (gssize)(uris->len - 1)));
        }
        g_dbus_method_invocation_return_value(ctx->invocation,
                                              g_variant_new("(ua{sv})", response_code, &b));
        ctx->invocation = NULL;
    }

    if (ctx->window && GTK_IS_WINDOW(ctx->window))
        gtk_window_destroy(GTK_WINDOW(ctx->window));
}

static void on_portal_cancel_clicked(GtkButton *btn, gpointer user_data)
{
    (void)btn;
    finish_portal_response((PortalChooserCtx *)user_data, 1, NULL);
}

static gboolean on_portal_close_req(GtkWindow *win, gpointer user_data)
{
    (void)win;
    finish_portal_response((PortalChooserCtx *)user_data, 1, NULL);
    return FALSE;
}

static void on_portal_confirm_clicked(GtkButton *btn, gpointer user_data)
{
    (void)btn;
    PortalChooserCtx *ctx = (PortalChooserCtx *)user_data;
    AppState *s = ctx->state;
    GPtrArray *uris = g_ptr_array_new_with_free_func(g_free);

    if (ctx->is_save && ctx->filename_entry)
    {
        const char *fname = gtk_editable_get_text(GTK_EDITABLE(ctx->filename_entry));
        if (fname && *fname && s->current_path)
        {
            char *full = g_build_filename(s->current_path, fname, NULL);
            char *uri = g_filename_to_uri(full, NULL, NULL);
            if (uri)
                g_ptr_array_add(uris, uri);
            g_free(full);
        }
    }
    else
    {
        GList *sel = get_selected_paths(s);
        for (GList *l = sel; l != NULL; l = l->next)
        {
            const char *p = (const char *)l->data;
            if (!ctx->directory && g_file_test(p, G_FILE_TEST_IS_DIR))
                continue;
            char *uri = g_filename_to_uri(p, NULL, NULL);
            if (uri)
                g_ptr_array_add(uris, uri);
            if (!ctx->multiple)
                break;
        }
        g_list_free_full(sel, g_free);

        if (uris->len == 0 && ctx->directory && s->current_path)
        {
            char *uri = g_filename_to_uri(s->current_path, NULL, NULL);
            if (uri)
                g_ptr_array_add(uris, uri);
        }
    }

    if (uris->len > 0)
        finish_portal_response(ctx, 0, uris);
    g_ptr_array_free(uris, TRUE);
}

static gboolean on_portal_key_pressed(GtkEventControllerKey *ctrl, guint keyval, guint keycode, GdkModifierType mods, gpointer user_data)
{
    (void)ctrl;
    (void)keycode;
    (void)mods;
    PortalChooserCtx *ctx = (PortalChooserCtx *)user_data;
    if (keyval == GDK_KEY_Escape)
    {
        finish_portal_response(ctx, 1, NULL);
        return TRUE;
    }
    if (keyval == GDK_KEY_Return || keyval == GDK_KEY_KP_Enter)
    {
        on_portal_confirm_clicked(NULL, ctx);
        return TRUE;
    }
    return FALSE;
}

static void on_portal_win_destroy(GtkWidget *w, gpointer user_data)
{
    (void)w;
    PortalChooserCtx *ctx = (PortalChooserCtx *)user_data;
    AppState *s = ctx->state;
    if (s)
    {
        if (s->dir_monitor)
        {
            g_file_monitor_cancel(s->dir_monitor);
            g_object_unref(s->dir_monitor);
        }
        if (s->refresh_timeout_id)
            g_source_remove(s->refresh_timeout_id);
        if (s->load_cancellable)
        {
            g_cancellable_cancel(s->load_cancellable);
            g_object_unref(s->load_cancellable);
        }
        g_free(s->current_path);
        g_list_free_full(s->back_stack, g_free);
        g_list_free_full(s->forward_stack, g_free);
        g_list_free_full(s->clipboard_paths, g_free);
        g_list_free_full(s->pinned_folders, g_free);
        g_free(s);
    }
    g_free(ctx);
}

GtkWidget *open_portal_chooser_dialog(GtkApplication *app,
                                      const char *title,
                                      const char *start_dir,
                                      const char *suggested_name,
                                      gboolean is_save,
                                      gboolean multiple,
                                      gboolean directory,
                                      GDBusMethodInvocation *invocation)
{
    GtkCssProvider *provider = gtk_css_provider_new();
    if (g_file_test("src/bfiles.css", G_FILE_TEST_EXISTS))
        gtk_css_provider_load_from_path(provider, "src/bfiles.css");
    else if (g_file_test(DATADIR "/bfiles.css", G_FILE_TEST_EXISTS))
        gtk_css_provider_load_from_path(provider, DATADIR "/bfiles.css");
    if (gdk_display_get_default())
    {
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    }
    g_object_unref(provider);

    AppState *state = g_new0(AppState, 1);
    state->double_click_open = FALSE;
    state->enable_thumbnails = TRUE;
    state->grid_cols = 2;
    state->sort_column = SORT_BY_NAME;
    state->sort_ascending = TRUE;
    load_app_settings(state);

    GtkWidget *win = app ? gtk_application_window_new(app) : gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(win), title ? title : (is_save ? "Save File" : "Open File"));
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win), 840, 540);
    gtk_widget_set_size_request(win, 680, 440);
    gtk_widget_add_css_class(win, "blurred-files-window");
    state->window = win;
    g_object_set_data(G_OBJECT(win), "app-state", state);

    PortalChooserCtx *ctx = g_new0(PortalChooserCtx, 1);
    ctx->state = state;
    ctx->window = win;
    ctx->invocation = invocation;
    ctx->is_save = is_save;
    ctx->multiple = multiple;
    ctx->directory = directory;

    g_signal_connect(win, "close-request", G_CALLBACK(on_portal_close_req), ctx);
    g_signal_connect(win, "destroy", G_CALLBACK(on_portal_win_destroy), ctx);

    GtkEventController *kc = gtk_event_controller_key_new();
    g_signal_connect(kc, "key-pressed", G_CALLBACK(on_portal_key_pressed), ctx);
    gtk_widget_add_controller(win, kc);

    GtkWidget *overlay = gtk_overlay_new();
    GtkWidget *bg = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(bg), on_draw_squircle_bg, NULL, NULL);
    blurred_theme_register_canvas(bg);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), bg);

    GtkWidget *inner = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(inner, "window-inner");

    /* Header */
    GtkWidget *wh = gtk_window_handle_new();
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_add_css_class(hdr, "squircle-header-content");
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(wh), hdr);

    GtkWidget *back_b = gtk_button_new_from_icon_name("go-previous-symbolic");
    GtkWidget *fwd_b = gtk_button_new_from_icon_name("go-next-symbolic");
    gtk_widget_add_css_class(back_b, "nav-btn");
    gtk_widget_add_css_class(fwd_b, "nav-btn");
    g_signal_connect(back_b, "clicked", G_CALLBACK(on_back_clicked), state);
    g_signal_connect(fwd_b, "clicked", G_CALLBACK(on_fwd_clicked), state);
    state->back_btn = back_b;
    state->fwd_btn = fwd_b;

    GtkWidget *bc_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_add_css_class(bc_box, "breadcrumb-bar");
    gtk_widget_set_hexpand(bc_box, TRUE);
    state->breadcrumb_box = bc_box;

    GtkWidget *search = gtk_search_entry_new();
    gtk_widget_add_css_class(search, "header-search");
    gtk_widget_set_size_request(search, 180, 30);
    g_object_set(search, "placeholder-text", "Filter files...", NULL);
    g_signal_connect(search, "search-changed", G_CALLBACK(on_search_changed), state);
    state->search_entry = search;

    GtkWidget *cls_b = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(cls_b, "win-ctrl-btn");
    gtk_widget_set_size_request(cls_b, 30, 30);
    g_signal_connect(cls_b, "clicked", G_CALLBACK(on_portal_cancel_clicked), ctx);

    gtk_box_append(GTK_BOX(hdr), back_b);
    gtk_box_append(GTK_BOX(hdr), fwd_b);
    gtk_box_append(GTK_BOX(hdr), bc_box);
    gtk_box_append(GTK_BOX(hdr), search);
    gtk_box_append(GTK_BOX(hdr), cls_b);
    gtk_box_append(GTK_BOX(inner), wh);

    /* Body: Sidebar + File Grid */
    GtkWidget *body = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_vexpand(body, TRUE);
    gtk_widget_set_margin_start(body, 22);
    gtk_widget_set_margin_end(body, 22);

    gtk_box_append(GTK_BOX(body), build_sidebar_widget(state));
    gtk_box_append(GTK_BOX(body), build_file_grid_overlay(state));
    gtk_box_append(GTK_BOX(inner), body);

    /* Bottom Action Footer */
    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_margin_start(footer, 26);
    gtk_widget_set_margin_end(footer, 26);
    gtk_widget_set_margin_bottom(footer, 10);

    GtkWidget *status = gtk_label_new("");
    gtk_widget_add_css_class(status, "status-bar-label");
    gtk_widget_set_hexpand(status, TRUE);
    gtk_widget_set_halign(status, GTK_ALIGN_START);
    state->status_label = status;
    gtk_box_append(GTK_BOX(footer), status);

    if (is_save)
    {

GtkWidget *fentry = gtk_entry_new();
gtk_widget_add_css_class(fentry, "modal-text-entry");
gtk_widget_set_size_request(fentry, 240, -1);
if (suggested_name && *suggested_name)
gtk_editable_set_text(GTK_EDITABLE(fentry), suggested_name);
ctx->filename_entry = fentry;
gtk_box_append(GTK_BOX(footer), fentry);
}
GtkWidget *cancel_btn = gtk_button_new_with_label("Cancel");
gtk_widget_add_css_class(cancel_btn, "modal-secondary-btn");
g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_portal_cancel_clicked), ctx);
GtkWidget *ok_btn = gtk_button_new_with_label(is_save ? "Save" : (directory ? "Select Folder" : "Open"));
gtk_widget_add_css_class(ok_btn, "modal-primary-btn");
g_signal_connect(ok_btn, "clicked", G_CALLBACK(on_portal_confirm_clicked), ctx);
ctx->confirm_btn = ok_btn;
gtk_box_append(GTK_BOX(footer), cancel_btn);
gtk_box_append(GTK_BOX(footer), ok_btn);
gtk_box_append(GTK_BOX(inner), footer);
gtk_overlay_add_overlay(GTK_OVERLAY(overlay), inner);
gtk_overlay_set_measure_overlay(GTK_OVERLAY(overlay), inner, TRUE);
gtk_window_set_child(GTK_WINDOW(win), overlay);
const char *init_dir = (start_dir && g_file_test(start_dir, G_FILE_TEST_IS_DIR))
? start_dir
: g_get_home_dir();
navigate_to_path(state, init_dir, FALSE);
gtk_window_present(GTK_WINDOW(win));
return win;
}
static const char *PORTAL_XML =
""
"  "
"    "
"      "
"      "
"      "
"      "
"      "
"      "
"      "
"    "
"    "
"      "
"      "
"      "
"      "
"      "
"      "
"      "
"    "
"  "
"";
static void on_portal_method_call(GDBusConnection *conn,
const gchar *sender,
const gchar *obj_path,
const gchar *iface_name,
const gchar *method_name,
GVariant *parameters,
GDBusMethodInvocation *invocation,
gpointer user_data)
{
(void)conn;
(void)sender;
(void)obj_path;
(void)iface_name;
GtkApplication *app = GTK_APPLICATION(user_data);
const char *handle = NULL, *app_id = NULL, *parent = NULL, *title = NULL;
GVariant *opts = NULL;
g_variant_get(parameters, "(&o&s&s&s@a{sv})", &handle, &app_id, &parent, &title, &opts);
gboolean is_save = (g_strcmp0(method_name, "SaveFile") == 0);
gboolean multiple = FALSE;
gboolean directory = FALSE;
const char *cur_name = NULL;
char *start_dir = NULL;
if (opts)
{
g_variant_lookup(opts, "multiple", "b", &multiple);
g_variant_lookup(opts, "directory", "b", &directory);
g_variant_lookup(opts, "current_name", "&s", &cur_name);
const gchar *folder_bytes = NULL;
if (g_variant_lookup(opts, "current_folder", "^&ay", &folder_bytes) && folder_bytes && *folder_bytes)
start_dir = g_strdup(folder_bytes);
g_variant_unref(opts);
}
open_portal_chooser_dialog(app, title, start_dir, cur_name, is_save, multiple, directory, invocation);
g_free(start_dir);
}
static const GDBusInterfaceVTable portal_vtable = {
.method_call = on_portal_method_call,
.get_property = NULL,
.set_property = NULL,
};
static void on_portal_bus_acquired(GDBusConnection *conn, const gchar *name, gpointer user_data)
{
(void)name;
GDBusNodeInfo *info = g_dbus_node_info_new_for_xml(PORTAL_XML, NULL);
if (info && info->interfaces && info->interfaces[0])
{
g_dbus_connection_register_object(conn,
"/org/freedesktop/portal/desktop",
info->interfaces[0],
&portal_vtable,
user_data,
NULL,
NULL);
}
if (info)
g_dbus_node_info_unref(info);
}
static void on_portal_activate(GtkApplication *app, gpointer user_data)
{
(void)user_data;
g_application_hold(G_APPLICATION(app));
g_bus_own_name(G_BUS_TYPE_SESSION,
"org.freedesktop.impl.portal.desktop.blurred",
G_BUS_NAME_OWNER_FLAGS_REPLACE,
on_portal_bus_acquired,
NULL,
NULL,
app,
NULL);
}
int run_portal_mode(int argc, char **argv)
{
(void)argc;
(void)argv;
GtkApplication *app = gtk_application_new("org.freedesktop.impl.portal.desktop.blurred", G_APPLICATION_DEFAULT_FLAGS);
g_signal_connect(app, "activate", G_CALLBACK(on_portal_activate), NULL);
int status = g_application_run(G_APPLICATION(app), 0, NULL);
g_object_unref(app);
return status;
}
