/*
 * navegador.c - o navegador do beleleuOS
 *
 * Leve por fora (uma janela GTK4 simples, sem extensoes nem sincronizacao) e
 * completo por dentro: o motor e o WebKit (WebKitGTK 6), o mesmo tipo de
 * motor de um navegador grande, entao os sites funcionam de verdade (video,
 * login, downloads, abas, buscar na pagina, tela cheia).
 *
 * Compilar:
 *   cc -O2 navegador.c -o beleleu-navegador $(pkg-config --cflags --libs gtk4 webkitgtk-6.0)
 *
 * Atalhos: Ctrl+T nova aba, Ctrl+W fecha, Ctrl+Tab troca, Ctrl+L endereco,
 * Ctrl+R/F5 recarrega, Alt+Esq/Dir volta/avanca, Ctrl+F busca na pagina,
 * Ctrl +/-/0 zoom, F11 tela cheia, Esc para de carregar.
 */
#include <gtk/gtk.h>
#include <webkit/webkit.h>
#include <string.h>

#define APP_ID   "org.beleleu.Navegador"
#define HOME_URI "beleleu://inicio"
#define SEARCH   "https://duckduckgo.com/?q="

typedef struct {
    GtkApplicationWindow * win;
    GtkNotebook * tabs;
    GtkEntry * url;
    GtkButton * back, * fwd, * reload;
    GtkSearchBar * findbar;
    GtkWidget * find;
    GtkRevealer * note_rev;
    GtkLabel * note;
    guint note_timer;
} Win;

static WebKitNetworkSession * g_net;
static gboolean g_soft;          /* sem GPU de verdade: tudo desenhado na CPU */

/* placa de video com driver 3D de verdade? (VM, vmwgfx sem 3D e afins: nao,
 * e ai emular OpenGL na CPU fica bem mais lento que desenhar direto) */
static gboolean real_gpu(void)
{
    const char * ok[] = { "i915", "xe", "amdgpu", "radeon", "nouveau", "nvidia", NULL };
    for(int n = 128; n < 132; n++) {
        char * link = g_strdup_printf("/sys/class/drm/renderD%d/device/driver", n);
        char * target = g_file_read_link(link, NULL);
        g_free(link);
        if(!target) continue;
        char * drv = g_path_get_basename(target);
        g_free(target);
        gboolean good = g_strv_contains(ok, drv);
        g_free(drv);
        if(good) return TRUE;
    }
    return FALSE;
}

static WebKitWebView * new_tab(Win * w, const char * uri, WebKitWebView * related, gboolean focus);

/* ------------------------------------------------------------- utilidades */

static WebKitWebView * cur_view(Win * w)
{
    int i = gtk_notebook_get_current_page(w->tabs);
    if(i < 0) return NULL;
    return WEBKIT_WEB_VIEW(gtk_notebook_get_nth_page(w->tabs, i));
}

/* o que a pessoa digitou vira endereco ou busca */
static char * to_uri(const char * in)
{
    while(*in == ' ') in++;
    if(!*in) return g_strdup(HOME_URI);
    if(strstr(in, "://") || g_str_has_prefix(in, "about:") || g_str_has_prefix(in, "data:") ||
       g_str_has_prefix(in, "file:"))
        return g_strdup(in);
    if(in[0] == '/') return g_strconcat("file://", in, NULL);
    gboolean space = strchr(in, ' ') != NULL;
    gboolean dot = strchr(in, '.') != NULL;
    if(!space && (dot || g_str_has_prefix(in, "localhost")))
        return g_strconcat(g_str_has_prefix(in, "localhost") ? "http://" : "https://", in, NULL);
    char * q = g_uri_escape_string(in, NULL, TRUE);
    char * r = g_strconcat(SEARCH, q, NULL);
    g_free(q);
    return r;
}

static void notify(Win * w, const char * text)
{
    gtk_label_set_text(w->note, text);
    gtk_revealer_set_reveal_child(w->note_rev, TRUE);
    if(w->note_timer) g_source_remove(w->note_timer);
    w->note_timer = 0;
}

static gboolean note_hide(gpointer p)
{
    Win * w = p;
    gtk_revealer_set_reveal_child(w->note_rev, FALSE);
    w->note_timer = 0;
    return G_SOURCE_REMOVE;
}

static void notify_brief(Win * w, const char * text)
{
    notify(w, text);
    w->note_timer = g_timeout_add_seconds(4, note_hide, w);
}

/* --------------------------------------------------- estado da barra de cima */

static void sync_bar(Win * w)
{
    WebKitWebView * v = cur_view(w);
    if(!v) return;
    gtk_widget_set_sensitive(GTK_WIDGET(w->back), webkit_web_view_can_go_back(v));
    gtk_widget_set_sensitive(GTK_WIDGET(w->fwd), webkit_web_view_can_go_forward(v));
    gboolean loading = webkit_web_view_is_loading(v);
    gtk_button_set_icon_name(w->reload, loading ? "process-stop-symbolic" : "view-refresh-symbolic");
    gtk_widget_set_tooltip_text(GTK_WIDGET(w->reload), loading ? "Parar (Esc)" : "Recarregar (Ctrl+R)");
    double p = webkit_web_view_get_estimated_load_progress(v);
    gtk_entry_set_progress_fraction(w->url, loading && p < 1.0 ? p : 0.0);
    if(!gtk_widget_has_focus(GTK_WIDGET(w->url)) &&
       !(gtk_widget_get_focus_child(GTK_WIDGET(w->url)))) {
        const char * u = webkit_web_view_get_uri(v);
        gtk_editable_set_text(GTK_EDITABLE(w->url), (!u || !strcmp(u, HOME_URI)) ? "" : u);
    }
    const char * t = webkit_web_view_get_title(v);
    char * title = g_strdup_printf("%s - Navegador", t && *t ? t : "Nova aba");
    gtk_window_set_title(GTK_WINDOW(w->win), title);
    g_free(title);
}

static void tab_title(Win * w, WebKitWebView * v)
{
    GtkWidget * box = gtk_notebook_get_tab_label(w->tabs, GTK_WIDGET(v));
    if(!box) return;
    GtkWidget * lbl = gtk_widget_get_first_child(box);
    const char * t = webkit_web_view_get_title(v);
    const char * u = webkit_web_view_get_uri(v);
    if(!t || !*t) t = (!u || !strcmp(u, HOME_URI)) ? "Nova aba" : u;
    gtk_label_set_text(GTK_LABEL(lbl), t);
    gtk_widget_set_tooltip_text(box, t);
}

/* ------------------------------------------------------------- sinais da aba */

static void on_view_changed(WebKitWebView * v, GParamSpec * ps, Win * w)
{
    (void)ps;
    tab_title(w, v);
    if(v == cur_view(w)) sync_bar(w);
}

static void on_close_view(WebKitWebView * v, Win * w)
{
    int i = gtk_notebook_page_num(w->tabs, GTK_WIDGET(v));
    if(i >= 0) gtk_notebook_remove_page(w->tabs, i);
    if(gtk_notebook_get_n_pages(w->tabs) == 0) gtk_window_destroy(GTK_WINDOW(w->win));
}

/* link com target=_blank / window.open: vira uma aba nova ao lado */
static GtkWidget * on_create(WebKitWebView * v, WebKitNavigationAction * a, Win * w)
{
    (void)a;
    return GTK_WIDGET(new_tab(w, NULL, v, TRUE));
}

static gboolean on_enter_fs(WebKitWebView * v, Win * w)
{
    (void)v;
    gtk_window_fullscreen(GTK_WINDOW(w->win));
    return FALSE;
}

static gboolean on_leave_fs(WebKitWebView * v, Win * w)
{
    (void)v;
    gtk_window_unfullscreen(GTK_WINDOW(w->win));
    return FALSE;
}

static gboolean on_load_failed(WebKitWebView * v, WebKitLoadEvent ev, char * uri, GError * err, Win * w)
{
    (void)ev; (void)w;
    if(g_error_matches(err, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) ||
       g_error_matches(err, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE))
        return FALSE;
    char * esc = g_markup_escape_text(uri, -1);
    char * msg = g_markup_escape_text(err->message, -1);
    char * html = g_strdup_printf(
        "<!doctype html><html><head><meta charset='utf-8'><title>N\xc3\xa3o carregou</title><style>"
        "body{background:#16171c;color:#e8e9ee;font:15px Inter,sans-serif;display:flex;align-items:center;"
        "justify-content:center;height:90vh;margin:0}div{max-width:560px}h1{font-size:22px;font-weight:600}"
        "p{color:#9aa0ad;word-break:break-all}a{color:#5aa9ff}</style></head><body><div>"
        "<h1>N\xc3\xa3o foi poss\xc3\xadvel abrir a p\xc3\xa1gina</h1><p>%s</p><p>%s</p>"
        "<p><a href='%s'>Tentar de novo</a></p></div></body></html>", esc, msg, esc);
    webkit_web_view_load_alternate_html(v, html, uri, NULL);
    g_free(html);
    g_free(esc);
    g_free(msg);
    return TRUE;
}

/* camera, microfone, localizacao...: a pagina pede e a pessoa decide */
static void perm_reply(GObject * src, GAsyncResult * res, gpointer req)
{
    GError * e = NULL;
    int r = gtk_alert_dialog_choose_finish(GTK_ALERT_DIALOG(src), res, &e);
    if(r == 1) webkit_permission_request_allow(req);
    else webkit_permission_request_deny(req);
    g_clear_error(&e);
    g_object_unref(req);
}

static gboolean on_permission(WebKitWebView * v, WebKitPermissionRequest * req, Win * w)
{
    const char * what = "usar um recurso do computador";
    if(WEBKIT_IS_GEOLOCATION_PERMISSION_REQUEST(req)) what = "saber sua localiza\xc3\xa7\xc3\xa3o";
    else if(WEBKIT_IS_NOTIFICATION_PERMISSION_REQUEST(req)) what = "mostrar notifica\xc3\xa7\xc3\xb5" "es";
    else if(WEBKIT_IS_USER_MEDIA_PERMISSION_REQUEST(req)) what = "usar a c\xc3\xa2mera ou o microfone";
    const char * u = webkit_web_view_get_uri(v);
    GUri * gu = u ? g_uri_parse(u, G_URI_FLAGS_NONE, NULL) : NULL;
    char * msg = g_strdup_printf("%s quer %s", gu && g_uri_get_host(gu) ? g_uri_get_host(gu) : "Esta p\xc3\xa1gina", what);
    if(gu) g_uri_unref(gu);
    GtkAlertDialog * d = gtk_alert_dialog_new("%s", msg);
    const char * btn[] = { "Bloquear", "Permitir", NULL };
    gtk_alert_dialog_set_buttons(d, btn);
    gtk_alert_dialog_set_cancel_button(d, 0);
    gtk_alert_dialog_set_default_button(d, 0);
    gtk_alert_dialog_choose(d, GTK_WINDOW(w->win), NULL, perm_reply, g_object_ref(req));
    g_object_unref(d);
    g_free(msg);
    return TRUE;
}

/* ------------------------------------------------------------------ abas */

static void on_tab_close_clicked(GtkButton * b, Win * w)
{
    GtkWidget * v = g_object_get_data(G_OBJECT(b), "view");
    on_close_view(WEBKIT_WEB_VIEW(v), w);
}

static WebKitWebView * new_tab(Win * w, const char * uri, WebKitWebView * related, gboolean focus)
{
    WebKitWebView * v;
    if(related)
        v = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "related-view", related, NULL));
    else {
        v = WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "network-session", g_net, NULL));
        WebKitSettings * s = webkit_web_view_get_settings(v);
        webkit_settings_set_enable_smooth_scrolling(s, TRUE);
        webkit_settings_set_enable_back_forward_navigation_gestures(s, TRUE);
        webkit_settings_set_javascript_can_open_windows_automatically(s, FALSE);
        webkit_settings_set_enable_developer_extras(s, TRUE);
        webkit_settings_set_media_playback_requires_user_gesture(s, FALSE);
        webkit_settings_set_enable_webrtc(s, TRUE);
        webkit_settings_set_enable_media_stream(s, TRUE);
        if(g_soft) webkit_settings_set_hardware_acceleration_policy(s, WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);
    }
    GdkRGBA bg = { 0.086, 0.09, 0.11, 1.0 };
    webkit_web_view_set_background_color(v, &bg);
    gtk_widget_set_hexpand(GTK_WIDGET(v), TRUE);
    gtk_widget_set_vexpand(GTK_WIDGET(v), TRUE);

    GtkWidget * box = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    GtkWidget * lbl = gtk_label_new("Nova aba");
    gtk_label_set_ellipsize(GTK_LABEL(lbl), PANGO_ELLIPSIZE_END);
    gtk_label_set_width_chars(GTK_LABEL(lbl), 14);
    gtk_label_set_max_width_chars(GTK_LABEL(lbl), 22);
    gtk_label_set_xalign(GTK_LABEL(lbl), 0);
    gtk_widget_set_hexpand(lbl, TRUE);
    GtkWidget * x = gtk_button_new_from_icon_name("window-close-symbolic");
    gtk_widget_add_css_class(x, "flat");
    gtk_widget_add_css_class(x, "tabclose");
    gtk_widget_set_tooltip_text(x, "Fechar aba (Ctrl+W)");
    g_object_set_data(G_OBJECT(x), "view", v);
    g_signal_connect(x, "clicked", G_CALLBACK(on_tab_close_clicked), w);
    gtk_box_append(GTK_BOX(box), lbl);
    gtk_box_append(GTK_BOX(box), x);

    int cur = gtk_notebook_get_current_page(w->tabs);
    int i = gtk_notebook_insert_page(w->tabs, GTK_WIDGET(v), box, related ? cur + 1 : -1);
    gtk_notebook_set_tab_reorderable(w->tabs, GTK_WIDGET(v), TRUE);
    gtk_notebook_set_show_tabs(w->tabs, gtk_notebook_get_n_pages(w->tabs) > 1);

    g_signal_connect(v, "notify::title", G_CALLBACK(on_view_changed), w);
    g_signal_connect(v, "notify::uri", G_CALLBACK(on_view_changed), w);
    g_signal_connect(v, "notify::is-loading", G_CALLBACK(on_view_changed), w);
    g_signal_connect(v, "notify::estimated-load-progress", G_CALLBACK(on_view_changed), w);
    g_signal_connect(v, "close", G_CALLBACK(on_close_view), w);
    g_signal_connect(v, "create", G_CALLBACK(on_create), w);
    g_signal_connect(v, "enter-fullscreen", G_CALLBACK(on_enter_fs), w);
    g_signal_connect(v, "leave-fullscreen", G_CALLBACK(on_leave_fs), w);
    g_signal_connect(v, "load-failed", G_CALLBACK(on_load_failed), w);
    g_signal_connect(v, "permission-request", G_CALLBACK(on_permission), w);
    /* a lista de voltar/avancar muda junto com a uri; o resto vem no notify */
    g_signal_connect_swapped(webkit_web_view_get_back_forward_list(v), "changed", G_CALLBACK(sync_bar), w);

    if(uri) {
        char * u = to_uri(uri);
        webkit_web_view_load_uri(v, u);
        g_free(u);
    }
    if(focus) {
        gtk_notebook_set_current_page(w->tabs, i);
        if(!uri || !strcmp(uri, HOME_URI)) gtk_widget_grab_focus(GTK_WIDGET(w->url));
        else gtk_widget_grab_focus(GTK_WIDGET(v));
    }
    return v;
}

static void on_switch_page(GtkNotebook * nb, GtkWidget * page, guint n, Win * w)
{
    (void)nb; (void)page; (void)n;
    gtk_editable_set_text(GTK_EDITABLE(w->url), "");
    gtk_widget_grab_focus(page);
    sync_bar(w);
}

static void on_page_removed(GtkNotebook * nb, GtkWidget * page, guint n, Win * w)
{
    (void)page; (void)n;
    gtk_notebook_set_show_tabs(nb, gtk_notebook_get_n_pages(nb) > 1);
    sync_bar(w);
}

/* --------------------------------------------------------------- botoes */

static void on_url_activate(GtkEntry * e, Win * w)
{
    WebKitWebView * v = cur_view(w);
    if(!v) v = new_tab(w, NULL, NULL, TRUE);
    char * u = to_uri(gtk_editable_get_text(GTK_EDITABLE(e)));
    webkit_web_view_load_uri(v, u);
    g_free(u);
    gtk_widget_grab_focus(GTK_WIDGET(v));
}

static void on_back(GtkButton * b, Win * w) { (void)b; WebKitWebView * v = cur_view(w); if(v) webkit_web_view_go_back(v); }
static void on_fwd(GtkButton * b, Win * w) { (void)b; WebKitWebView * v = cur_view(w); if(v) webkit_web_view_go_forward(v); }
static void on_reload(GtkButton * b, Win * w)
{
    (void)b;
    WebKitWebView * v = cur_view(w);
    if(!v) return;
    if(webkit_web_view_is_loading(v)) webkit_web_view_stop_loading(v);
    else webkit_web_view_reload(v);
}
static void on_newtab(GtkButton * b, Win * w) { (void)b; new_tab(w, HOME_URI, NULL, TRUE); }

/* ------------------------------------------------------- busca na pagina */

static void find_go(Win * w, gboolean back)
{
    WebKitWebView * v = cur_view(w);
    if(!v) return;
    WebKitFindController * fc = webkit_web_view_get_find_controller(v);
    const char * t = gtk_editable_get_text(GTK_EDITABLE(w->find));
    if(!*t) {
        webkit_find_controller_search_finish(fc);
        return;
    }
    if(g_strcmp0(webkit_find_controller_get_search_text(fc), t) != 0)
        webkit_find_controller_search(fc, t, WEBKIT_FIND_OPTIONS_CASE_INSENSITIVE | WEBKIT_FIND_OPTIONS_WRAP_AROUND, 1000);
    else if(back) webkit_find_controller_search_previous(fc);
    else webkit_find_controller_search_next(fc);
}
static void on_find_changed(GtkEditable * e, Win * w) { (void)e; find_go(w, FALSE); }
static void on_find_activate(GtkSearchEntry * e, Win * w) { (void)e; find_go(w, FALSE); }
static void on_find_mode(GtkSearchBar * sb, GParamSpec * ps, Win * w)
{
    (void)ps;
    if(gtk_search_bar_get_search_mode(sb)) return;
    WebKitWebView * v = cur_view(w);
    if(v) webkit_find_controller_search_finish(webkit_web_view_get_find_controller(v));
}

/* ---------------------------------------------------------------- atalhos */

static gboolean on_key(GtkEventControllerKey * k, guint key, guint code, GdkModifierType mods, Win * w)
{
    (void)k; (void)code;
    gboolean ctrl = (mods & GDK_CONTROL_MASK) != 0, alt = (mods & GDK_ALT_MASK) != 0;
    gboolean shift = (mods & GDK_SHIFT_MASK) != 0;
    WebKitWebView * v = cur_view(w);
    if(ctrl && (key == GDK_KEY_t || key == GDK_KEY_T)) { new_tab(w, HOME_URI, NULL, TRUE); return TRUE; }
    if(ctrl && (key == GDK_KEY_w || key == GDK_KEY_W)) { if(v) on_close_view(v, w); return TRUE; }
    if(ctrl && (key == GDK_KEY_l || key == GDK_KEY_L)) {
        gtk_widget_grab_focus(GTK_WIDGET(w->url));
        gtk_editable_select_region(GTK_EDITABLE(w->url), 0, -1);
        return TRUE;
    }
    if((ctrl && (key == GDK_KEY_r || key == GDK_KEY_R)) || key == GDK_KEY_F5) {
        if(v) { if(shift) webkit_web_view_reload_bypass_cache(v); else webkit_web_view_reload(v); }
        return TRUE;
    }
    if(ctrl && (key == GDK_KEY_f || key == GDK_KEY_F)) {
        gtk_search_bar_set_search_mode(w->findbar, TRUE);
        gtk_widget_grab_focus(GTK_WIDGET(w->find));
        return TRUE;
    }
    if(ctrl && key == GDK_KEY_Tab) {
        int n = gtk_notebook_get_n_pages(w->tabs), c = gtk_notebook_get_current_page(w->tabs);
        if(n > 1) gtk_notebook_set_current_page(w->tabs, (c + 1) % n);
        return TRUE;
    }
    if(ctrl && key == GDK_KEY_ISO_Left_Tab) {
        int n = gtk_notebook_get_n_pages(w->tabs), c = gtk_notebook_get_current_page(w->tabs);
        if(n > 1) gtk_notebook_set_current_page(w->tabs, (c + n - 1) % n);
        return TRUE;
    }
    if(alt && key == GDK_KEY_Left) { if(v) webkit_web_view_go_back(v); return TRUE; }
    if(alt && key == GDK_KEY_Right) { if(v) webkit_web_view_go_forward(v); return TRUE; }
    if(ctrl && v && (key == GDK_KEY_plus || key == GDK_KEY_equal || key == GDK_KEY_KP_Add)) {
        webkit_web_view_set_zoom_level(v, MIN(webkit_web_view_get_zoom_level(v) + 0.1, 3.0));
        return TRUE;
    }
    if(ctrl && v && (key == GDK_KEY_minus || key == GDK_KEY_KP_Subtract)) {
        webkit_web_view_set_zoom_level(v, MAX(webkit_web_view_get_zoom_level(v) - 0.1, 0.3));
        return TRUE;
    }
    if(ctrl && v && (key == GDK_KEY_0 || key == GDK_KEY_KP_0)) { webkit_web_view_set_zoom_level(v, 1.0); return TRUE; }
    if(key == GDK_KEY_F11) {
        if(gtk_window_is_fullscreen(GTK_WINDOW(w->win))) gtk_window_unfullscreen(GTK_WINDOW(w->win));
        else gtk_window_fullscreen(GTK_WINDOW(w->win));
        return TRUE;
    }
    if(key == GDK_KEY_Escape && v && webkit_web_view_is_loading(v)) { webkit_web_view_stop_loading(v); return TRUE; }
    return FALSE;
}

/* --------------------------------------------------------------- downloads */

static gboolean dl_destination(WebKitDownload * d, char * name, Win * w)
{
    (void)w;
    const char * dir = g_get_user_special_dir(G_USER_DIRECTORY_DOWNLOAD);
    char * fallback = g_build_filename(g_get_home_dir(), "Downloads", NULL);
    if(!dir) dir = fallback;
    g_mkdir_with_parents(dir, 0755);
    char * base = g_path_get_basename(name && *name ? name : "download");
    char * path = g_build_filename(dir, base, NULL);
    /* nao sobrescreve: "arquivo (2).pdf" */
    for(int n = 2; g_file_test(path, G_FILE_TEST_EXISTS) && n < 1000; n++) {
        g_free(path);
        const char * dot = strrchr(base, '.');
        char * stem = dot && dot != base ? g_strndup(base, (gsize)(dot - base)) : g_strdup(base);
        char * nm = g_strdup_printf("%s (%d)%s", stem, n, dot && dot != base ? dot : "");
        path = g_build_filename(dir, nm, NULL);
        g_free(stem);
        g_free(nm);
    }
    webkit_download_set_destination(d, path);
    g_free(path);
    g_free(base);
    g_free(fallback);
    return TRUE;
}

static void dl_finished(WebKitDownload * d, Win * w)
{
    const char * dest = webkit_download_get_destination(d);
    char * base = dest ? g_path_get_basename(dest) : g_strdup("arquivo");
    char * t = g_strdup_printf("Download conclu\xc3\xad" "do: %s (pasta Downloads)", base);
    notify_brief(w, t);
    g_free(t);
    g_free(base);
}

static void dl_failed(WebKitDownload * d, GError * e, Win * w)
{
    (void)d;
    if(g_error_matches(e, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER)) return;
    char * t = g_strdup_printf("O download falhou: %s", e->message);
    notify_brief(w, t);
    g_free(t);
}

static Win * g_last_win;

static void on_download(WebKitNetworkSession * s, WebKitDownload * d, gpointer u)
{
    (void)s; (void)u;
    Win * w = g_last_win;
    if(!w) return;
    g_signal_connect(d, "decide-destination", G_CALLBACK(dl_destination), w);
    g_signal_connect(d, "finished", G_CALLBACK(dl_finished), w);
    g_signal_connect(d, "failed", G_CALLBACK(dl_failed), w);
    notify(w, "Baixando...");
}

/* ------------------------------------------------------- pagina inicial */

static const char HOME_HTML[] =
    "<!doctype html><html lang='pt-BR'><head><meta charset='utf-8'><title>Nova aba</title><style>"
    "html,body{height:100%;margin:0}"
    "body{background:radial-gradient(1200px 600px at 50% -10%,#2b2f6b 0%,#16171c 60%);color:#e8e9ee;"
    "font:15px Inter,system-ui,sans-serif;display:flex;flex-direction:column;align-items:center;justify-content:center}"
    "h1{font-weight:600;font-size:40px;letter-spacing:-.5px;margin:0 0 26px}"
    "form{width:min(620px,86vw)}"
    "input{width:100%;box-sizing:border-box;padding:15px 20px;border-radius:14px;border:1px solid #3a3d4a;"
    "background:#22242c;color:#fff;font:16px Inter,sans-serif;outline:none}"
    "input:focus{border-color:#5aa9ff;box-shadow:0 0 0 3px #5aa9ff33}"
    ".s{display:flex;gap:14px;margin-top:34px;flex-wrap:wrap;justify-content:center}"
    ".s a{display:flex;flex-direction:column;align-items:center;gap:8px;width:84px;color:#c9ccd6;text-decoration:none;font-size:13px}"
    ".s a b{width:56px;height:56px;border-radius:16px;background:#262833;display:flex;align-items:center;"
    "justify-content:center;font-size:22px;color:#fff;border:1px solid #333645}"
    ".s a:hover b{background:#30333f}"
    "</style></head><body><h1>beleleuOS</h1>"
    "<form action='https://duckduckgo.com/' method='get'><input name='q' placeholder='Pesquisar ou digitar endere\xc3\xa7o' autofocus></form>"
    "<div class='s'>"
    "<a href='https://www.youtube.com'><b style='background:#c4302b'>&#9654;</b>YouTube</a>"
    "<a href='https://www.google.com'><b>G</b>Google</a>"
    "<a href='https://pt.wikipedia.org'><b>W</b>Wikip\xc3\xa9" "dia</a>"
    "<a href='https://github.com'><b>&lt;/&gt;</b>GitHub</a>"
    "<a href='https://web.whatsapp.com'><b style='background:#1f8f4e'>&#9993;</b>WhatsApp</a>"
    "<a href='https://www.reddit.com'><b style='background:#d94a1a'>r</b>Reddit</a>"
    "</div></body></html>";

static void home_scheme(WebKitURISchemeRequest * req, gpointer u)
{
    (void)u;
    GInputStream * st = g_memory_input_stream_new_from_data(HOME_HTML, (gssize)strlen(HOME_HTML), NULL);
    webkit_uri_scheme_request_finish(req, st, (gint64)strlen(HOME_HTML), "text/html");
    g_object_unref(st);
}

/* ------------------------------------------------------------------ janela */

static const char CSS[] =
    "window.navegador headerbar{min-height:42px;padding:2px 6px}"
    "window.navegador entry.url{min-height:30px;border-radius:9px}"
    "window.navegador notebook>header{padding:0}"
    "window.navegador notebook>header tab{min-height:26px;padding:2px 6px 2px 12px}"
    "window.navegador button.tabclose{min-height:18px;min-width:18px;padding:0;margin:0}"
    "window.navegador .note{padding:6px 14px;background:alpha(#000,.55);border-radius:10px;margin:10px;color:#fff}";

static void win_destroy(GtkWidget * wd, Win * w)
{
    (void)wd;
    if(w->note_timer) g_source_remove(w->note_timer);
    if(g_last_win == w) g_last_win = NULL;
    g_free(w);
}

static gboolean win_focus(GtkWindow * win, GParamSpec * ps, Win * w)
{
    (void)ps;
    if(gtk_window_is_active(win)) g_last_win = w;
    return FALSE;
}

static Win * new_window(GtkApplication * app)
{
    Win * w = g_new0(Win, 1);
    w->win = GTK_APPLICATION_WINDOW(gtk_application_window_new(app));
    gtk_widget_add_css_class(GTK_WIDGET(w->win), "navegador");
    gtk_window_set_default_size(GTK_WINDOW(w->win), 1100, 720);
    gtk_window_set_title(GTK_WINDOW(w->win), "Navegador");
    gtk_window_set_icon_name(GTK_WINDOW(w->win), "web-browser");

    GtkWidget * hb = gtk_header_bar_new();
    w->back = GTK_BUTTON(gtk_button_new_from_icon_name("go-previous-symbolic"));
    w->fwd = GTK_BUTTON(gtk_button_new_from_icon_name("go-next-symbolic"));
    w->reload = GTK_BUTTON(gtk_button_new_from_icon_name("view-refresh-symbolic"));
    gtk_widget_set_tooltip_text(GTK_WIDGET(w->back), "Voltar (Alt+\xe2\x86\x90)");
    gtk_widget_set_tooltip_text(GTK_WIDGET(w->fwd), "Avan\xc3\xa7" "ar (Alt+\xe2\x86\x92)");
    g_signal_connect(w->back, "clicked", G_CALLBACK(on_back), w);
    g_signal_connect(w->fwd, "clicked", G_CALLBACK(on_fwd), w);
    g_signal_connect(w->reload, "clicked", G_CALLBACK(on_reload), w);
    GtkWidget * nav = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
    gtk_widget_add_css_class(nav, "linked");
    gtk_box_append(GTK_BOX(nav), GTK_WIDGET(w->back));
    gtk_box_append(GTK_BOX(nav), GTK_WIDGET(w->fwd));
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), nav);
    gtk_header_bar_pack_start(GTK_HEADER_BAR(hb), GTK_WIDGET(w->reload));

    w->url = GTK_ENTRY(gtk_entry_new());
    gtk_widget_add_css_class(GTK_WIDGET(w->url), "url");
    gtk_entry_set_placeholder_text(w->url, "Pesquisar ou digitar endere\xc3\xa7o");
    gtk_entry_set_input_purpose(w->url, GTK_INPUT_PURPOSE_URL);
    gtk_widget_set_hexpand(GTK_WIDGET(w->url), TRUE);
    gtk_widget_set_size_request(GTK_WIDGET(w->url), 320, -1);
    g_signal_connect(w->url, "activate", G_CALLBACK(on_url_activate), w);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(hb), GTK_WIDGET(w->url));

    GtkWidget * plus = gtk_button_new_from_icon_name("list-add-symbolic");
    gtk_widget_set_tooltip_text(plus, "Nova aba (Ctrl+T)");
    g_signal_connect(plus, "clicked", G_CALLBACK(on_newtab), w);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), plus);
    gtk_window_set_titlebar(GTK_WINDOW(w->win), hb);

    GtkWidget * vbox = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    w->findbar = GTK_SEARCH_BAR(gtk_search_bar_new());
    w->find = gtk_search_entry_new();
    gtk_widget_set_size_request(GTK_WIDGET(w->find), 340, -1);
    gtk_search_bar_set_child(w->findbar, GTK_WIDGET(w->find));
    gtk_search_bar_set_show_close_button(w->findbar, TRUE);
    gtk_search_bar_connect_entry(w->findbar, GTK_EDITABLE(w->find));
    g_signal_connect(w->find, "search-changed", G_CALLBACK(on_find_changed), w);
    g_signal_connect(w->find, "activate", G_CALLBACK(on_find_activate), w);
    g_signal_connect(w->findbar, "notify::search-mode-enabled", G_CALLBACK(on_find_mode), w);
    gtk_box_append(GTK_BOX(vbox), GTK_WIDGET(w->findbar));

    GtkWidget * overlay = gtk_overlay_new();
    w->tabs = GTK_NOTEBOOK(gtk_notebook_new());
    gtk_notebook_set_scrollable(w->tabs, TRUE);
    gtk_notebook_set_show_border(w->tabs, FALSE);
    gtk_widget_set_vexpand(GTK_WIDGET(w->tabs), TRUE);
    g_signal_connect_after(w->tabs, "switch-page", G_CALLBACK(on_switch_page), w);
    g_signal_connect(w->tabs, "page-removed", G_CALLBACK(on_page_removed), w);
    gtk_overlay_set_child(GTK_OVERLAY(overlay), GTK_WIDGET(w->tabs));

    w->note_rev = GTK_REVEALER(gtk_revealer_new());
    gtk_revealer_set_transition_type(w->note_rev, GTK_REVEALER_TRANSITION_TYPE_CROSSFADE);
    gtk_widget_set_halign(GTK_WIDGET(w->note_rev), GTK_ALIGN_CENTER);
    gtk_widget_set_valign(GTK_WIDGET(w->note_rev), GTK_ALIGN_END);
    gtk_widget_set_can_target(GTK_WIDGET(w->note_rev), FALSE);
    w->note = GTK_LABEL(gtk_label_new(""));
    gtk_widget_add_css_class(GTK_WIDGET(w->note), "note");
    gtk_revealer_set_child(w->note_rev, GTK_WIDGET(w->note));
    gtk_overlay_add_overlay(GTK_OVERLAY(overlay), GTK_WIDGET(w->note_rev));
    gtk_box_append(GTK_BOX(vbox), overlay);
    gtk_window_set_child(GTK_WINDOW(w->win), vbox);

    GtkEventController * k = gtk_event_controller_key_new();
    gtk_event_controller_set_propagation_phase(k, GTK_PHASE_CAPTURE);
    g_signal_connect(k, "key-pressed", G_CALLBACK(on_key), w);
    gtk_widget_add_controller(GTK_WIDGET(w->win), k);
    g_signal_connect(w->win, "destroy", G_CALLBACK(win_destroy), w);
    g_signal_connect(w->win, "notify::is-active", G_CALLBACK(win_focus), w);
    g_last_win = w;
    return w;
}

/* ------------------------------------------------------------- aplicativo */

static void on_startup(GtkApplication * app, gpointer u)
{
    (void)app; (void)u;
    GtkCssProvider * css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, CSS);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
    g_object_set(gtk_settings_get_default(), "gtk-application-prefer-dark-theme", TRUE, NULL);

    char * data = g_build_filename(g_get_user_data_dir(), "beleleu-navegador", NULL);
    char * cache = g_build_filename(g_get_user_cache_dir(), "beleleu-navegador", NULL);
    g_net = webkit_network_session_new(data, cache);
    g_free(data);
    g_free(cache);
    WebKitCookieManager * cm = webkit_network_session_get_cookie_manager(g_net);
    char * cookies = g_build_filename(g_get_user_data_dir(), "beleleu-navegador", "cookies.sqlite", NULL);
    webkit_cookie_manager_set_persistent_storage(cm, cookies, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE);
    webkit_cookie_manager_set_accept_policy(cm, WEBKIT_COOKIE_POLICY_ACCEPT_ALWAYS);
    g_free(cookies);
    webkit_network_session_set_itp_enabled(g_net, TRUE);   /* bloqueia rastreio entre sites */
    g_signal_connect(g_net, "download-started", G_CALLBACK(on_download), NULL);

    WebKitWebContext * ctx = webkit_web_context_get_default();
    webkit_web_context_set_cache_model(ctx, WEBKIT_CACHE_MODEL_WEB_BROWSER);
    webkit_web_context_register_uri_scheme(ctx, "beleleu", home_scheme, NULL, NULL);
    const char * langs[] = { "pt-BR", "pt", "en", NULL };
    webkit_web_context_set_preferred_languages(ctx, langs);
    webkit_web_context_set_spell_checking_enabled(ctx, FALSE);
}

static void on_activate(GtkApplication * app, gpointer u)
{
    (void)u;
    Win * w = new_window(app);
    new_tab(w, HOME_URI, NULL, TRUE);
    gtk_window_present(GTK_WINDOW(w->win));
}

static void on_open(GApplication * app, GFile ** files, int n, const char * hint, gpointer u)
{
    (void)hint; (void)u;
    /* link aberto por outro app: aba nova na janela que ja existe */
    Win * w = g_last_win;
    if(!w) w = new_window(GTK_APPLICATION(app));
    for(int i = 0; i < n; i++) {
        char * uri = g_file_get_uri(files[i]);
        new_tab(w, uri, NULL, i == n - 1);
        g_free(uri);
    }
    gtk_window_present(GTK_WINDOW(w->win));
}

int main(int argc, char ** argv)
{
    /* sem GPU de verdade (VM, placa sem driver 3D): desenha na CPU direto,
     * que e mais leve que emular OpenGL por software */
    g_soft = !real_gpu();
    if(g_soft) {
        g_setenv("GSK_RENDERER", "cairo", FALSE);
        g_setenv("WEBKIT_DISABLE_DMABUF_RENDERER", "1", FALSE);
        g_setenv("LIBGL_ALWAYS_SOFTWARE", "1", FALSE);
    }
    GtkApplication * app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_OPEN);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
    int r = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return r;
}
