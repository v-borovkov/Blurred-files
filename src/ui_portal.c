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

void portal_confirm_selected_file(AppState *state, const char *file_path)
{
    if (!state || !state->window)
        return;
    PortalChooserCtx *ctx = g_object_get_data(G_OBJECT(state->window), "portal-ctx");
    if (!ctx)
        return;
    if (ctx->is_save && ctx->filename_entry && file_path)
    {
        char *base = g_path_get_basename(file_path);
        gtk_editable_set_text(GTK_EDITABLE(ctx->filename_entry), base);
        g_free(base);
        return;
    }
    if (!ctx->directory && file_path && !g_file_test(file_path, G_FILE_TEST_IS_DIR))
    {
        GPtrArray *uris = g_ptr_array_new_with_free_func(g_free);
        char *uri = g_filename_to_uri(file_path, NULL, NULL);
        if (uri)
            g_ptr_array_add(uris, uri);
        if (uris->len > 0)
            finish_portal_response(ctx, 0, uris);
        g_ptr_array_free(uris, TRUE);
    }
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

static void on_portal_grid_btn(GtkButton *b, gpointer u)
{
    (void)b;
    AppState *s = u;
    if (!s->is_list_view) return;
    s->is_list_view = FALSE;
    gtk_widget_add_css_class(s->grid_btn, "active");
    gtk_widget_remove_css_class(s->list_btn, "active");
    if (s->current_path) populate_directory(s, s->current_path);
}

static void on_portal_list_btn(GtkButton *b, gpointer u)
{
    (void)b;
    AppState *s = u;
    if (s->is_list_view) return;
    s->is_list_view = TRUE;
    gtk_widget_add_css_class(s->list_btn, "active");
    gtk_widget_remove_css_class(s->grid_btn, "active");
    if (s->current_path) populate_directory(s, s->current_path);
}

static void on_portal_root_btn(GtkButton *b, gpointer u)
{
    (void)b;
    navigate_to_path((AppState *)u, "/", TRUE);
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
    blurred_theme_init();

    GtkCssProvider *provider = gtk_css_provider_new();
    if (g_file_test("src/bfiles.css", G_FILE_TEST_EXISTS))
        gtk_css_provider_load_from_path(provider, "src/bfiles.css");
    else if (g_file_test(DATADIR "/bfiles.css", G_FILE_TEST_EXISTS))
        gtk_css_provider_load_from_path(provider, DATADIR "/bfiles.css");
    if (gdk_display_get_default())
    {
        gtk_style_context_add_provider_for_display(
            gdk_display_get_default(), GTK_STYLE_PROVIDER(provider), GTK_STYLE_PROVIDER_PRIORITY_USER);
    }
    g_object_unref(provider);

    AppState *state = g_new0(AppState, 1);
    state->is_list_view = TRUE;
    state->double_click_open = FALSE;
    state->enable_thumbnails = TRUE;
    state->grid_cols = 2;
    state->sort_column = SORT_BY_NAME;
    state->sort_ascending = TRUE;
    state->col_type_w = 120;
    state->col_date_w = 135;
    state->col_size_w = 75;
    load_app_settings(state);
    state->is_portal_chooser = TRUE;
    state->double_click_open = TRUE;
    state->grid_cols = CLAMP(state->grid_cols, 0, 4);

    GtkWidget *win = app ? gtk_application_window_new(app) : gtk_window_new();
    gtk_window_set_title(GTK_WINDOW(win), title ? title : (is_save ? "Save File" : "Open File"));
    gtk_window_set_decorated(GTK_WINDOW(win), FALSE);
    gtk_window_set_default_size(GTK_WINDOW(win), 920, 580);
    gtk_widget_set_size_request(win, 740, 460);
    state->window = win;
    g_object_set_data(G_OBJECT(win), "app-state", state);

    PortalChooserCtx *ctx = g_new0(PortalChooserCtx, 1);
    ctx->state = state;
    ctx->window = win;
    ctx->invocation = invocation;
    ctx->is_save = is_save;
    ctx->multiple = multiple;
    ctx->directory = directory;
    g_object_set_data(G_OBJECT(win), "portal-ctx", ctx);

    g_signal_connect(win, "close-request", G_CALLBACK(on_portal_close_req), ctx);
    g_signal_connect(win, "destroy", G_CALLBACK(on_portal_win_destroy), ctx);

    GtkEventController *kc = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(kc, GTK_PHASE_CAPTURE);
    g_signal_connect(kc, "key-pressed", G_CALLBACK(on_portal_key_pressed), ctx);
    gtk_widget_add_controller(win, kc);

    GtkWidget *overlay = gtk_overlay_new();
    gtk_window_set_child(GTK_WINDOW(win), overlay);

    GtkWidget *bg = gtk_drawing_area_new();
    gtk_drawing_area_set_draw_func(GTK_DRAWING_AREA(bg), on_draw_squircle_bg, NULL, NULL);
    blurred_theme_register_canvas(bg);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), bg);

    GtkWidget *main_hbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(main_hbox, "window-inner");
    gtk_box_append(GTK_BOX(main_hbox), build_sidebar_widget(state));

    GtkWidget *content_pane = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_add_css_class(content_pane, "content-controls");
    gtk_widget_set_hexpand(content_pane, TRUE);

    /* Header */
    GtkWidget *wh = gtk_window_handle_new();
    GtkWidget *hdr = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(hdr, "squircle-header-content");
    gtk_window_handle_set_child(GTK_WINDOW_HANDLE(wh), hdr);

    GtkWidget *back_b = gtk_button_new_from_icon_name("go-previous-symbolic");
    GtkWidget *fwd_b = gtk_button_new_from_icon_name("go-next-symbolic");
    gtk_widget_remove_css_class(back_b, "circular");
    gtk_widget_remove_css_class(fwd_b, "circular");
    gtk_widget_add_css_class(back_b, "nav-btn");
    gtk_widget_add_css_class(fwd_b, "nav-btn");
    gtk_widget_set_size_request(back_b, 30, 30);
    gtk_widget_set_size_request(fwd_b, 30, 30);
    g_signal_connect(back_b, "clicked", G_CALLBACK(on_back_clicked), state);
    g_signal_connect(fwd_b, "clicked", G_CALLBACK(on_fwd_clicked), state);
    state->back_btn = back_b;
    state->fwd_btn = fwd_b;

    GtkWidget *nav_grp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(nav_grp, "joined-btn-group");
    gtk_widget_set_valign(nav_grp, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(nav_grp), back_b);
    gtk_box_append(GTK_BOX(nav_grp), fwd_b);

    GtkWidget *root_b = gtk_button_new_with_label("/");
    gtk_widget_add_css_class(root_b, "breadcrumb-pill");
    gtk_widget_set_size_request(root_b, -1, 30);
    gtk_widget_set_valign(root_b, GTK_ALIGN_CENTER);

g_signal_connect(root_b, "clicked", G_CALLBACK(on_portal_root_btn), state);
state->root_btn = root_b;
GtkWidget *bc_scroll = gtk_scrolled_window_new();
gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(bc_scroll), GTK_POLICY_EXTERNAL, GTK_POLICY_NEVER);
gtk_widget_set_hexpand(bc_scroll, TRUE);
gtk_widget_set_valign(bc_scroll, GTK_ALIGN_CENTER);
state->breadcrumb_scroll = bc_scroll;
GtkWidget *bc_box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
gtk_widget_add_css_class(bc_box, "breadcrumb-container");
gtk_widget_set_valign(bc_box, GTK_ALIGN_CENTER);
state->breadcrumb_box = bc_box;
gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(bc_scroll), bc_box);
GtkWidget *crumb_sec = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
gtk_widget_set_hexpand(crumb_sec, TRUE);
gtk_widget_set_valign(crumb_sec, GTK_ALIGN_CENTER);
gtk_widget_set_margin_start(crumb_sec, 12);
gtk_widget_set_margin_end(crumb_sec, 12);
gtk_box_append(GTK_BOX(crumb_sec), root_b);
gtk_box_append(GTK_BOX(crumb_sec), bc_scroll);
GtkWidget *grid_b = gtk_button_new_from_icon_name("view-grid-symbolic");
GtkWidget *list_b = gtk_button_new_from_icon_name("view-list-symbolic");
gtk_widget_remove_css_class(grid_b, "circular");
gtk_widget_remove_css_class(list_b, "circular");
gtk_widget_add_css_class(grid_b, "view-btn");
gtk_widget_add_css_class(list_b, "view-btn");
gtk_widget_add_css_class(state->is_list_view ? list_b : grid_b, "active");
gtk_widget_set_size_request(grid_b, 30, 30);
gtk_widget_set_size_request(list_b, 30, 30);
g_signal_connect(grid_b, "clicked", G_CALLBACK(on_portal_grid_btn), state);
g_signal_connect(list_b, "clicked", G_CALLBACK(on_portal_list_btn), state);
state->grid_btn = grid_b;
state->list_btn = list_b;
GtkWidget *view_grp = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
gtk_widget_add_css_class(view_grp, "joined-btn-group");
gtk_widget_set_valign(view_grp, GTK_ALIGN_CENTER);
gtk_box_append(GTK_BOX(view_grp), grid_b);
gtk_box_append(GTK_BOX(view_grp), list_b);
GtkWidget *search = gtk_search_entry_new();
gtk_widget_add_css_class(search, "header-search");
gtk_widget_set_size_request(search, 160, 30);
gtk_widget_set_valign(search, GTK_ALIGN_CENTER);
gtk_widget_set_margin_start(search, 8);
g_signal_connect(search, "search-changed", G_CALLBACK(on_search_changed), state);
state->search_entry = search;
GtkWidget *cls_b = gtk_button_new_from_icon_name("window-close-symbolic");
gtk_widget_add_css_class(cls_b, "win-ctrl-btn");
gtk_widget_set_size_request(cls_b, 30, 30);
gtk_widget_set_valign(cls_b, GTK_ALIGN_CENTER);
gtk_widget_set_margin_start(cls_b, 12);
g_signal_connect(cls_b, "clicked", G_CALLBACK(on_portal_cancel_clicked), ctx);
gtk_box_append(GTK_BOX(hdr), nav_grp);
gtk_box_append(GTK_BOX(hdr), crumb_sec);
gtk_box_append(GTK_BOX(hdr), view_grp);
gtk_box_append(GTK_BOX(hdr), search);
gtk_box_append(GTK_BOX(hdr), cls_b);
gtk_box_append(GTK_BOX(content_pane), wh);
/* File Grid / List Area */
gtk_box_append(GTK_BOX(content_pane), build_list_column_headers(state));
GtkWidget *grid_area = build_file_grid_overlay(state);
gtk_widget_set_vexpand(grid_area, TRUE);
gtk_widget_set_hexpand(grid_area, TRUE);
gtk_box_append(GTK_BOX(content_pane), grid_area);
/* Bottom Action Footer */
    GtkWidget *footer = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_add_css_class(footer, "portal-footer-bar");
    gtk_widget_set_margin_start(footer, 20);
    gtk_widget_set_margin_end(footer, 32);
    gtk_widget_set_margin_top(footer, 2);
    gtk_widget_set_margin_bottom(footer, 18);
    gtk_widget_set_valign(footer, GTK_ALIGN_CENTER);

    GtkWidget *status = gtk_label_new("");
    gtk_widget_add_css_class(status, "status-bar-label");
    gtk_widget_set_hexpand(status, TRUE);
    gtk_widget_set_halign(status, GTK_ALIGN_START);
    gtk_widget_set_valign(status, GTK_ALIGN_CENTER);
    state->status_label = status;
    gtk_box_append(GTK_BOX(footer), status);

    if (is_save)
    {
        GtkWidget *fentry = gtk_entry_new();
        gtk_widget_add_css_class(fentry, "modal-text-entry");
        gtk_widget_set_size_request(fentry, 230, 32);
        gtk_widget_set_valign(fentry, GTK_ALIGN_CENTER);
        if (suggested_name && *suggested_name)
            gtk_editable_set_text(GTK_EDITABLE(fentry), suggested_name);
        ctx->filename_entry = fentry;
        gtk_box_append(GTK_BOX(footer), fentry);
    }

    GtkWidget *cancel_btn = gtk_button_new_with_label("Cancel");
    gtk_widget_add_css_class(cancel_btn, "portal-btn-cancel");
    gtk_widget_set_valign(cancel_btn, GTK_ALIGN_CENTER);
    g_signal_connect(cancel_btn, "clicked", G_CALLBACK(on_portal_cancel_clicked), ctx);

    GtkWidget *ok_btn = gtk_button_new_with_label(is_save ? "Save" : (directory ? "Select Folder" : "Open"));
    gtk_widget_add_css_class(ok_btn, "portal-btn-open");
    gtk_widget_set_valign(ok_btn, GTK_ALIGN_CENTER);
    g_signal_connect(ok_btn, "clicked", G_CALLBACK(on_portal_confirm_clicked), ctx);
    ctx->confirm_btn = ok_btn;

    gtk_box_append(GTK_BOX(footer), cancel_btn);
    gtk_box_append(GTK_BOX(footer), ok_btn);
    gtk_box_append(GTK_BOX(content_pane), footer);
gtk_box_append(GTK_BOX(main_hbox), content_pane);
gtk_overlay_add_overlay(GTK_OVERLAY(overlay), main_hbox);
const char *init_dir = (start_dir && g_file_test(start_dir, G_FILE_TEST_IS_DIR))
? start_dir
: g_get_home_dir();
navigate_to_path(state, init_dir, FALSE);
gtk_window_present(GTK_WINDOW(win));
return win;
}
static const char *PORTAL_XML =
    "<node>"
    "  <interface name='org.freedesktop.impl.portal.FileChooser'>"
    "    <method name='OpenFile'>"
    "      <arg type='o' name='handle' direction='in'/>"
    "      <arg type='s' name='app_id' direction='in'/>"
    "      <arg type='s' name='parent_window' direction='in'/>"
    "      <arg type='s' name='title' direction='in'/>"
    "      <arg type='a{sv}' name='options' direction='in'/>"
    "      <arg type='u' name='response' direction='out'/>"
    "      <arg type='a{sv}' name='results' direction='out'/>"
    "    </method>"
    "    <method name='SaveFile'>"
    "      <arg type='o' name='handle' direction='in'/>"
    "      <arg type='s' name='app_id' direction='in'/>"
    "      <arg type='s' name='parent_window' direction='in'/>"
    "      <arg type='s' name='title' direction='in'/>"
    "      <arg type='a{sv}' name='options' direction='in'/>"
    "      <arg type='u' name='response' direction='out'/>"
    "      <arg type='a{sv}' name='results' direction='out'/>"
    "    </method>"
    "  </interface>"
    "</node>";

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
    (void)user_data;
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
    if (!gtk_is_initialized())
    {
        if (!g_getenv("WAYLAND_DISPLAY"))
        {
            g_autofree char *sock = g_build_filename(g_get_user_runtime_dir(), "wayland-1", NULL);
            if (g_file_test(sock, G_FILE_TEST_EXISTS))
                g_setenv("WAYLAND_DISPLAY", "wayland-1", TRUE);
            else
                g_setenv("WAYLAND_DISPLAY", "wayland-0", TRUE);
        }
        gtk_init();
        blurred_theme_init();
    }
    open_portal_chooser_dialog(NULL, title, start_dir, cur_name, is_save, multiple, directory, invocation);
    g_free(start_dir);
}

static const GDBusInterfaceVTable portal_vtable = {
    .method_call = on_portal_method_call,
    .get_property = NULL,
    .set_property = NULL,
};

static GDBusNodeInfo *g_portal_node_info = NULL;

static void on_portal_bus_acquired(GDBusConnection *conn, const gchar *name, gpointer user_data)
{
    (void)name;
    GError *err = NULL;
    if (!g_portal_node_info)
        g_portal_node_info = g_dbus_node_info_new_for_xml(PORTAL_XML, &err);
    if (err)
    {
        g_warning("Portal XML parse failed: %s", err->message);
        g_clear_error(&err);
        return;
    }
    if (g_portal_node_info && g_portal_node_info->interfaces && g_portal_node_info->interfaces[0])
    {
        g_dbus_connection_register_object(conn,
                                          "/org/freedesktop/portal/desktop",
                                          g_dbus_interface_info_ref(g_portal_node_info->interfaces[0]),
                                          &portal_vtable,
                                          user_data,
                                          (GDestroyNotify)g_dbus_interface_info_unref,
                                          &err);
        if (err)
        {
            g_warning("Portal object register failed: %s", err->message);
            g_clear_error(&err);
        }
    }
}

static void on_portal_name_lost(GDBusConnection *conn, const gchar *name, gpointer user_data)
{
    (void)conn;
    (void)name;
    GMainLoop *loop = (GMainLoop *)user_data;
    if (loop && g_main_loop_is_running(loop))
        g_main_loop_quit(loop);
}

int run_portal_mode(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    g_setenv("GTK_USE_PORTAL", "0", TRUE);

    GMainLoop *loop = g_main_loop_new(NULL, FALSE);
    guint owner_id = g_bus_own_name(G_BUS_TYPE_SESSION,
                                    "org.freedesktop.impl.portal.desktop.blurred",
                                    G_BUS_NAME_OWNER_FLAGS_REPLACE,
                                    on_portal_bus_acquired,
                                    NULL,
                                    on_portal_name_lost,
                                    loop,
                                    NULL);
    g_main_loop_run(loop);
    g_bus_unown_name(owner_id);
    g_main_loop_unref(loop);
    return 0;
}
