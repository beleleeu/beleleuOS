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
    GtkMenuButton * dlbtn, * menu;
    GtkWidget * dlbox, * menubox;
    GPtrArray * dlrows;
    guint dl_timer, dl_gen;
    gboolean editing;       /* a pessoa esta digitando na barra: nao sobrescreve */
    gboolean setting;       /* o proprio programa esta trocando o texto */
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

/* --------------------------------------------- historico, favoritos, sessao
 * Texto simples em ~/.local/share/beleleu-navegador: historico.txt e
 * favoritos.txt ("endereco<TAB>titulo" por linha) e sessao.txt (as abas
 * abertas, um endereco por linha, reabertas na proxima vez). */

typedef struct { char * uri; char * title; } Item;

static GtkApplication * g_app;
static char * g_dir;
static GPtrArray * g_hist, * g_favs, * g_dls;
static guint g_dl_gen;
static unsigned g_dirty;        /* 1 historico, 2 favoritos, 4 sessao */
static guint g_save_id;
static gboolean g_frozen;       /* janela fechada no X: as abas ficam guardadas */
static gboolean g_restored;
static gboolean g_store_dirty = TRUE;
#define HIST_MAX 1000

static void item_free(gpointer p)
{
    Item * it = p;
    g_free(it->uri);
    g_free(it->title);
    g_free(it);
}

static char * one_line(const char * s)
{
    char * r = g_strdup(s ? s : "");
    g_strdelimit(r, "\t\r\n", ' ');
    return r;
}

static GPtrArray * list_load(const char * name)
{
    GPtrArray * a = g_ptr_array_new_with_free_func(item_free);
    char * path = g_build_filename(g_dir, name, NULL), * txt = NULL;
    if(g_file_get_contents(path, &txt, NULL, NULL)) {
        char ** lines = g_strsplit(txt, "\n", -1);
        for(int i = 0; lines[i]; i++) {
            if(!*lines[i]) continue;
            char * tab = strchr(lines[i], '\t');
            Item * it = g_new0(Item, 1);
            it->uri = tab ? g_strndup(lines[i], (gsize)(tab - lines[i])) : g_strdup(lines[i]);
            it->title = g_strdup(tab ? tab + 1 : "");
            g_ptr_array_add(a, it);
        }
        g_strfreev(lines);
        g_free(txt);
    }
    g_free(path);
    return a;
}

static void list_save(const char * name, GPtrArray * a)
{
    GString * s = g_string_new(NULL);
    for(guint i = 0; i < a->len; i++) {
        Item * it = a->pdata[i];
        g_string_append_printf(s, "%s\t%s\n", it->uri, it->title);
    }
    char * path = g_build_filename(g_dir, name, NULL);
    g_file_set_contents(path, s->str, (gssize)s->len, NULL);
    g_free(path);
    g_string_free(s, TRUE);
}

static int find_item(GPtrArray * a, const char * uri)
{
    for(guint i = 0; i < a->len; i++)
        if(!strcmp(((Item *)a->pdata[i])->uri, uri)) return (int)i;
    return -1;
}

static gboolean is_fav(const char * uri) { return uri && find_item(g_favs, uri) >= 0; }

/* aba restaurada que ainda nao foi aberta guarda o endereco em "pendente" */
static const char * view_uri(WebKitWebView * v)
{
    const char * u = webkit_web_view_get_uri(v);
    return u ? u : g_object_get_data(G_OBJECT(v), "pendente");
}

static void session_save(void)
{
    GString * s = g_string_new(NULL);
    for(GList * l = gtk_application_get_windows(g_app); l; l = l->next) {
        Win * w = g_object_get_data(G_OBJECT(l->data), "win");
        if(!w) continue;
        int n = gtk_notebook_get_n_pages(w->tabs);
        for(int i = 0; i < n; i++) {
            const char * u = view_uri(WEBKIT_WEB_VIEW(gtk_notebook_get_nth_page(w->tabs, i)));
            if(u && *u && !g_str_has_prefix(u, "data:")) {
                g_string_append(s, u);
                g_string_append_c(s, '\n');
            }
        }
    }
    char * path = g_build_filename(g_dir, "sessao.txt", NULL);
    g_file_set_contents(path, s->str, (gssize)s->len, NULL);
    g_free(path);
    g_string_free(s, TRUE);
}

static void flush_now(void)
{
    if(g_save_id) g_source_remove(g_save_id);
    g_save_id = 0;
    if(g_dirty & 1) list_save("historico.txt", g_hist);
    if(g_dirty & 2) list_save("favoritos.txt", g_favs);
    if((g_dirty & 4) && !g_frozen) session_save();
    g_dirty = 0;
}

static gboolean flush_cb(gpointer u)
{
    (void)u;
    g_save_id = 0;
    flush_now();
    return G_SOURCE_REMOVE;
}

/* grava alguns segundos depois, juntando varias mudancas numa escrita so */
static void mark(unsigned what)
{
    g_dirty |= what;
    if(!g_save_id) g_save_id = g_timeout_add_seconds(2, flush_cb, NULL);
}

static void hist_add(const char * uri, const char * title)
{
    if(!uri || !(g_str_has_prefix(uri, "http://") || g_str_has_prefix(uri, "https://"))) return;
    int i = find_item(g_hist, uri);
    gboolean changed = FALSE;
    Item * it;
    if(i == 0) it = g_hist->pdata[0];
    else {
        it = i > 0 ? g_ptr_array_steal_index(g_hist, (guint)i) : NULL;
        if(!it) {
            it = g_new0(Item, 1);
            it->uri = g_strdup(uri);
            it->title = g_strdup("");
        }
        g_ptr_array_insert(g_hist, 0, it);
        while(g_hist->len > HIST_MAX) g_ptr_array_remove_index(g_hist, g_hist->len - 1);
        changed = TRUE;
    }
    if(title && *title && strcmp(it->title, title)) {
        g_free(it->title);
        it->title = one_line(title);
        changed = TRUE;
    }
    if(changed) {
        mark(1);
        g_store_dirty = TRUE;
    }
}

/* ------------------------------------------------- bloqueio de anuncios
 * Regras de bloqueio de conteudo do proprio WebKit (as mesmas do Safari),
 * compiladas uma vez: barram anuncios e rastreadores de terceiros conhecidos.
 * Leve: nada roda em JavaScript, o motor so recusa a requisicao. */

static const char * ADS[] = {
    "doubleclick.net", "googlesyndication.com", "googleadservices.com", "adservice.google.com",
    "google-analytics.com", "googletagservices.com", "adnxs.com", "taboola.com", "outbrain.com",
    "criteo.com", "criteo.net", "scorecardresearch.com", "amazon-adsystem.com", "pubmatic.com",
    "rubiconproject.com", "openx.net", "moatads.com", "adsrvr.org", "quantserve.com",
    "hotjar.com", "advertising.com", "zedo.com", "popads.net", "propellerads.com",
    "exoclick.com", "adform.net", "smartadserver.com", "yieldmo.com", "casalemedia.com",
    "bidswitch.net", "3lift.com", "sharethrough.com", "media.net", "onesignal.com", NULL
};

static WebKitUserContentFilter * g_filter;

static void filter_apply(WebKitWebView * v)
{
    if(!g_filter) return;
    WebKitUserContentManager * m = webkit_web_view_get_user_content_manager(v);
    if(!m || g_object_get_data(G_OBJECT(m), "anuncios")) return;
    webkit_user_content_manager_add_filter(m, g_filter);
    g_object_set_data(G_OBJECT(m), "anuncios", GINT_TO_POINTER(1));
}

static void filter_saved(GObject * src, GAsyncResult * res, gpointer u)
{
    (void)u;
    GError * e = NULL;
    g_filter = webkit_user_content_filter_store_save_finish(WEBKIT_USER_CONTENT_FILTER_STORE(src), res, &e);
    if(!g_filter) {
        g_warning("bloqueio de anuncios: %s", e ? e->message : "?");
        g_clear_error(&e);
        return;
    }
    for(GList * l = gtk_application_get_windows(g_app); l; l = l->next) {
        Win * w = g_object_get_data(G_OBJECT(l->data), "win");
        if(!w) continue;
        for(int i = 0; i < gtk_notebook_get_n_pages(w->tabs); i++)
            filter_apply(WEBKIT_WEB_VIEW(gtk_notebook_get_nth_page(w->tabs, i)));
    }
}

static void adblock_init(void)
{
    /* cada regra: ^[^:]+://+([^:/]+\.)?dominio\.com[:/] , em JSON */
    GString * j = g_string_new("[");
    for(int i = 0; ADS[i]; i++) {
        g_string_append(j, i ? "," : "");
        g_string_append(j, "{\"trigger\":{\"url-filter\":\"^[^:]+://+([^:/]+\\\\.)?");
        for(const char * c = ADS[i]; *c; c++) {
            if(*c == '.') g_string_append(j, "\\\\.");
            else g_string_append_c(j, *c);
        }
        g_string_append(j, "[:/]\",\"load-type\":[\"third-party\"]},\"action\":{\"type\":\"block\"}}");
    }
    g_string_append_c(j, ']');
    char * dir = g_build_filename(g_dir, "filtros", NULL);
    WebKitUserContentFilterStore * st = webkit_user_content_filter_store_new(dir);
    GBytes * b = g_string_free_to_bytes(j);
    webkit_user_content_filter_store_save(st, "anuncios", b, NULL, filter_saved, NULL);
    g_bytes_unref(b);
    g_object_unref(st);
    g_free(dir);
}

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

static void url_set(Win * w, const char * t)
{
    w->setting = TRUE;
    gtk_editable_set_text(GTK_EDITABLE(w->url), t);
    w->setting = FALSE;
}

static void on_url_changed(GtkEditable * e, Win * w)
{
    (void)e;
    if(!w->setting) w->editing = TRUE;
}

static void sync_bar(Win * w)
{
    WebKitWebView * v = cur_view(w);
    if(!v) return;
    gtk_widget_set_sensitive(GTK_WIDGET(w->back), webkit_web_view_can_go_back(v));
    gtk_widget_set_sensitive(GTK_WIDGET(w->fwd), webkit_web_view_can_go_forward(v));
    gboolean loading = webkit_web_view_is_loading(v);
    gtk_button_set_icon_name(w->reload, loading ? "beleleu-parar-symbolic" : "view-refresh-symbolic");
    gtk_widget_set_tooltip_text(GTK_WIDGET(w->reload), loading ? "Parar (Esc)" : "Recarregar (Ctrl+R)");
    double p = webkit_web_view_get_estimated_load_progress(v);
    gtk_entry_set_progress_fraction(w->url, loading && p < 1.0 ? p : 0.0);
    /* mostra o endereco sempre, a nao ser que a pessoa esteja digitando outro */
    const char * u = view_uri(v);
    gboolean home = !u || !strcmp(u, HOME_URI);
    if(!w->editing) url_set(w, home ? "" : u);
    gboolean fav = !home && is_fav(u);
    gtk_entry_set_icon_from_icon_name(w->url, GTK_ENTRY_ICON_SECONDARY,
                                      home ? NULL : fav ? "beleleu-estrela-cheia-symbolic" : "beleleu-estrela-symbolic");
    if(!home)
        gtk_entry_set_icon_tooltip_text(w->url, GTK_ENTRY_ICON_SECONDARY,
                                        fav ? "Tirar dos favoritos (Ctrl+D)" : "Adicionar aos favoritos (Ctrl+D)");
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
    const char * u = view_uri(v);
    if(!t || !*t) t = (!u || !strcmp(u, HOME_URI)) ? "Nova aba" : u;
    gtk_label_set_text(GTK_LABEL(lbl), t);
    gtk_widget_set_tooltip_text(box, t);
}

/* ------------------------------------------------------------- sinais da aba */

static void on_view_changed(WebKitWebView * v, GParamSpec * ps, Win * w)
{
    const char * name = g_param_spec_get_name(ps);
    if(!strcmp(name, "uri")) {
        hist_add(webkit_web_view_get_uri(v), NULL);
        mark(4);
    } else if(!strcmp(name, "title"))
        hist_add(webkit_web_view_get_uri(v), webkit_web_view_get_title(v));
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
       g_error_matches(err, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE) ||
       g_error_matches(err, WEBKIT_PLUGIN_ERROR, WEBKIT_PLUGIN_ERROR_WILL_HANDLE_LOAD))
        return FALSE; /* WILL_HANDLE_LOAD: video/audio/pdf aberto direto, o WebKit mesmo mostra */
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

/* arquivo que a pagina nao sabe mostrar (zip, exe, deb...) ou marcado como
 * anexo: baixa. Sem isso o WebKit so ignora e a aba fica em branco */
static gboolean on_policy(WebKitWebView * v, WebKitPolicyDecision * d, WebKitPolicyDecisionType t, Win * w)
{
    (void)v; (void)w;
    if(t != WEBKIT_POLICY_DECISION_TYPE_RESPONSE) return FALSE;
    WebKitResponsePolicyDecision * r = WEBKIT_RESPONSE_POLICY_DECISION(d);
    WebKitURIResponse * resp = webkit_response_policy_decision_get_response(r);
    SoupMessageHeaders * h = webkit_uri_response_get_http_headers(resp);
    const char * cd = h ? soup_message_headers_get_one(h, "Content-Disposition") : NULL;
    gboolean anexo = cd && g_ascii_strncasecmp(cd, "attachment", 10) == 0;
    if(!anexo && webkit_response_policy_decision_is_mime_type_supported(r)) return FALSE;
    if(!webkit_response_policy_decision_is_main_frame_main_resource(r) && !anexo) return FALSE;
    webkit_policy_decision_download(d);
    return TRUE;
}

/* o processo da pagina morreu (falta de memoria, crash): avisa em vez de
 * deixar a pagina congelada */
static void on_web_died(WebKitWebView * v, WebKitWebProcessTerminationReason why, Win * w)
{
    (void)w;
    if(why == WEBKIT_WEB_PROCESS_TERMINATED_BY_API) return;
    const char * u = webkit_web_view_get_uri(v);
    g_printerr("navegador: processo da pagina terminou (%s) em %s\n",
        why == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT ? "memoria" : "crash", u ? u : "?");
    GError * e = g_error_new_literal(G_IO_ERROR, G_IO_ERROR_FAILED,
        why == WEBKIT_WEB_PROCESS_EXCEEDED_MEMORY_LIMIT ? "A p\xc3\xa1gina usou mem\xc3\xb3ria demais e foi fechada."
                                                        : "A p\xc3\xa1gina parou de funcionar.");
    on_load_failed(v, WEBKIT_LOAD_FINISHED, (char *)(u ? u : "about:blank"), e, w);
    g_error_free(e);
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
    }
    filter_apply(v);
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
    g_signal_connect(v, "web-process-terminated", G_CALLBACK(on_web_died), w);
    g_signal_connect(v, "decide-policy", G_CALLBACK(on_policy), w);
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
    (void)nb; (void)n;
    w->editing = FALSE;
    /* aba restaurada: so carrega quando a pessoa abre (poupa memoria) */
    char * p = g_object_steal_data(G_OBJECT(page), "pendente");
    if(p) {
        webkit_web_view_load_uri(WEBKIT_WEB_VIEW(page), p);
        g_free(p);
    }
    gtk_widget_grab_focus(page);
    sync_bar(w);
}

static void on_page_removed(GtkNotebook * nb, GtkWidget * page, guint n, Win * w)
{
    (void)page; (void)n;
    gtk_notebook_set_show_tabs(nb, gtk_notebook_get_n_pages(nb) > 1);
    sync_bar(w);
    mark(4);
}

/* --------------------------------------------------------------- botoes */

static void on_url_activate(GtkEntry * e, Win * w)
{
    WebKitWebView * v = cur_view(w);
    if(!v) v = new_tab(w, NULL, NULL, TRUE);
    char * u = to_uri(gtk_editable_get_text(GTK_EDITABLE(e)));
    w->editing = FALSE;
    g_free(g_object_steal_data(G_OBJECT(v), "pendente"));
    webkit_web_view_load_uri(v, u);
    url_set(w, strcmp(u, HOME_URI) ? u : "");
    g_free(u);
    gtk_widget_grab_focus(GTK_WIDGET(v));
}

/* ------------------------------------------------------------- favoritos */

static void fav_toggle(Win * w)
{
    WebKitWebView * v = cur_view(w);
    const char * u = v ? webkit_web_view_get_uri(v) : NULL;
    if(!u || !strcmp(u, HOME_URI) || g_str_has_prefix(u, "data:")) return;
    int i = find_item(g_favs, u);
    if(i >= 0) {
        g_ptr_array_remove_index(g_favs, (guint)i);
        notify_brief(w, "Removido dos favoritos");
    } else {
        Item * it = g_new0(Item, 1);
        it->uri = g_strdup(u);
        it->title = one_line(webkit_web_view_get_title(v));
        g_ptr_array_add(g_favs, it);
        notify_brief(w, "Adicionado aos favoritos (aparece na p\xc3\xa1gina inicial)");
    }
    mark(2);
    g_store_dirty = TRUE;
    sync_bar(w);
}

static void on_url_icon(GtkEntry * e, GtkEntryIconPosition pos, Win * w)
{
    (void)e;
    if(pos == GTK_ENTRY_ICON_SECONDARY) fav_toggle(w);
}

/* ---------------------------------------- sugestoes enquanto digita
 * GtkEntryCompletion esta marcado como obsoleto no GTK 4.10+, mas segue
 * funcionando e e bem mais leve que montar uma lista propria. */

G_GNUC_BEGIN_IGNORE_DEPRECATIONS

static GtkListStore * g_store;

static void store_fill(void)
{
    if(!g_store || !g_store_dirty) return;
    g_store_dirty = FALSE;
    gtk_list_store_clear(g_store);
    GHashTable * seen = g_hash_table_new(g_str_hash, g_str_equal);
    GPtrArray * src[2] = { g_favs, g_hist };
    for(int k = 0; k < 2; k++)
        for(guint i = 0; i < src[k]->len; i++) {
            Item * it = src[k]->pdata[i];
            if(!g_hash_table_add(seen, it->uri)) continue;
            gtk_list_store_insert_with_values(g_store, NULL, -1, 0, it->uri, 1, it->title, -1);
        }
    g_hash_table_destroy(seen);
}

static gboolean has_ci(const char * hay, const char * key)
{
    if(!hay || !*hay) return FALSE;
    char * f = g_utf8_casefold(hay, -1);
    gboolean r = strstr(f, key) != NULL;
    g_free(f);
    return r;
}

static gboolean comp_match(GtkEntryCompletion * c, const char * key, GtkTreeIter * iter, gpointer u)
{
    (void)u;
    GtkTreeModel * m = gtk_entry_completion_get_model(c);
    char * uri = NULL, * title = NULL;
    gtk_tree_model_get(m, iter, 0, &uri, 1, &title, -1);
    gboolean ok = has_ci(uri, key) || has_ci(title, key);
    g_free(uri);
    g_free(title);
    return ok;
}

static gboolean on_match(GtkEntryCompletion * c, GtkTreeModel * m, GtkTreeIter * iter, Win * w)
{
    (void)c;
    char * uri = NULL;
    gtk_tree_model_get(m, iter, 0, &uri, -1);
    if(uri) {
        url_set(w, uri);
        on_url_activate(w->url, w);
    }
    g_free(uri);
    return TRUE;
}

static void completion_attach(Win * w)
{
    if(!g_store) g_store = gtk_list_store_new(2, G_TYPE_STRING, G_TYPE_STRING);
    GtkEntryCompletion * c = gtk_entry_completion_new();
    gtk_entry_completion_set_model(c, GTK_TREE_MODEL(g_store));
    gtk_entry_completion_set_text_column(c, 1);
    GtkCellRenderer * r = gtk_cell_renderer_text_new();
    g_object_set(r, "foreground", "#8a90a0", "ellipsize", PANGO_ELLIPSIZE_END, NULL);
    gtk_cell_layout_pack_start(GTK_CELL_LAYOUT(c), r, TRUE);
    gtk_cell_layout_add_attribute(GTK_CELL_LAYOUT(c), r, "text", 0);
    gtk_entry_completion_set_match_func(c, comp_match, NULL, NULL);
    gtk_entry_completion_set_minimum_key_length(c, 1);
    gtk_entry_completion_set_popup_set_width(c, TRUE);
    g_signal_connect(c, "match-selected", G_CALLBACK(on_match), w);
    gtk_entry_set_completion(w->url, c);
    g_object_unref(c);
}

G_GNUC_END_IGNORE_DEPRECATIONS

static gboolean url_select_all(gpointer p)
{
    Win * w = p;
    if(!w->editing) gtk_editable_select_region(GTK_EDITABLE(w->url), 0, -1);
    return G_SOURCE_REMOVE;
}

/* clicou na barra: seleciona tudo, pra digitar por cima */
static void on_url_enter(GtkEventControllerFocus * f, Win * w)
{
    (void)f;
    store_fill();
    if(!w->editing) g_idle_add(url_select_all, w);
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
    if(key == GDK_KEY_Escape && w->editing && gtk_widget_get_focus_child(GTK_WIDGET(w->url))) {
        w->editing = FALSE;     /* desiste do que digitou: volta o endereco */
        sync_bar(w);
        if(v) gtk_widget_grab_focus(GTK_WIDGET(v));
        return TRUE;
    }
    if(ctrl && (key == GDK_KEY_t || key == GDK_KEY_T)) { new_tab(w, HOME_URI, NULL, TRUE); return TRUE; }
    if(ctrl && (key == GDK_KEY_d || key == GDK_KEY_D)) { fav_toggle(w); return TRUE; }
    if(ctrl && (key == GDK_KEY_h || key == GDK_KEY_H)) { gtk_menu_button_popup(w->menu); return TRUE; }
    if(ctrl && (key == GDK_KEY_j || key == GDK_KEY_J)) { gtk_menu_button_popup(w->dlbtn); return TRUE; }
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

static Win * g_last_win;

/* estado guardado no proprio download: 0 baixando, 1 pronto, 2 falhou/cancelado */
static int dl_state(WebKitDownload * d) { return GPOINTER_TO_INT(g_object_get_data(G_OBJECT(d), "estado")); }

/* "finished" tambem vem depois de uma falha: so avisa se deu certo */
static void dl_finished(WebKitDownload * d, gpointer u)
{
    (void)u;
    if(dl_state(d) == 2) return;
    g_object_set_data(G_OBJECT(d), "estado", GINT_TO_POINTER(1));
    if(!g_last_win) return;
    const char * dest = webkit_download_get_destination(d);
    char * base = dest ? g_path_get_basename(dest) : g_strdup("arquivo");
    char * t = g_strdup_printf("Download conclu\xc3\xad" "do: %s (pasta Downloads)", base);
    notify_brief(g_last_win, t);
    g_free(t);
    g_free(base);
}

static void dl_failed(WebKitDownload * d, GError * e, gpointer u)
{
    (void)u;
    g_object_set_data(G_OBJECT(d), "estado", GINT_TO_POINTER(2));
    if(g_error_matches(e, WEBKIT_DOWNLOAD_ERROR, WEBKIT_DOWNLOAD_ERROR_CANCELLED_BY_USER) || !g_last_win) return;
    char * t = g_strdup_printf("O download falhou: %s", e->message);
    notify_brief(g_last_win, t);
    g_free(t);
}

static void on_download(WebKitNetworkSession * s, WebKitDownload * d, gpointer u)
{
    (void)s; (void)u;
    Win * w = g_last_win;
    g_signal_connect(d, "decide-destination", G_CALLBACK(dl_destination), NULL);
    g_signal_connect(d, "finished", G_CALLBACK(dl_finished), NULL);
    g_signal_connect(d, "failed", G_CALLBACK(dl_failed), NULL);
    g_ptr_array_add(g_dls, g_object_ref(d));
    while(g_dls->len > 30) g_ptr_array_remove_index(g_dls, 0);
    g_dl_gen++;
    if(w) gtk_menu_button_popup(w->dlbtn);
}

/* ------------------------------------------------------ painel de downloads */

typedef struct { WebKitDownload * d; GtkLabel * lbl; GtkProgressBar * bar; GtkButton * btn; } DlRow;

static void dl_row_update(DlRow * r)
{
    int st = dl_state(r->d);
    const char * dest = webkit_download_get_destination(r->d);
    char * base = dest ? g_path_get_basename(dest) : g_strdup("...");
    double p = st == 1 ? 1.0 : webkit_download_get_estimated_progress(r->d);
    char * t = st == 1 ? g_strdup_printf("%s - conclu\xc3\xad" "do", base)
             : st == 2 ? g_strdup_printf("%s - n\xc3\xa3o terminou", base)
             : g_strdup_printf("%s - %d%%", base, (int)(p * 100));
    gtk_label_set_text(r->lbl, t);
    gtk_widget_set_tooltip_text(GTK_WIDGET(r->lbl), dest ? dest : base);
    gtk_progress_bar_set_fraction(r->bar, p);
    gtk_widget_set_visible(GTK_WIDGET(r->bar), st == 0);
    gtk_button_set_label(r->btn, st == 0 ? "Cancelar" : "Abrir");
    gtk_widget_set_visible(GTK_WIDGET(r->btn), st != 2);
    g_free(t);
    g_free(base);
}

/* so abre aqui dentro o que o navegador sabe mostrar (pdf, imagem, video...) */
static gboolean viewable(const char * path)
{
    char * ct = g_content_type_guess(path, NULL, 0, NULL);
    char * mime = ct ? g_content_type_get_mime_type(ct) : NULL;
    gboolean ok = mime && (g_str_has_prefix(mime, "image/") || g_str_has_prefix(mime, "video/") ||
                           g_str_has_prefix(mime, "audio/") || g_str_has_prefix(mime, "text/") ||
                           !strcmp(mime, "application/pdf"));
    g_free(mime);
    g_free(ct);
    return ok;
}

static void dl_btn_clicked(GtkButton * b, Win * w)
{
    WebKitDownload * d = g_object_get_data(G_OBJECT(b), "dl");
    if(dl_state(d) == 0) {
        webkit_download_cancel(d);
        return;
    }
    const char * dest = webkit_download_get_destination(d);
    if(!dest) return;
    gtk_menu_button_popdown(w->dlbtn);
    char * uri = g_filename_to_uri(dest, NULL, NULL);
    if(viewable(dest)) new_tab(w, uri, NULL, TRUE);
    else if(!uri || !g_app_info_launch_default_for_uri(uri, NULL, NULL))
        notify_brief(w, "Nenhum programa instalado abre esse tipo de arquivo (est\xc3\xa1 na pasta Downloads)");
    g_free(uri);
}

static GtkWidget * pop_head(const char * text)
{
    GtkWidget * l = gtk_label_new(text);
    gtk_widget_add_css_class(l, "heading");
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_set_margin_top(l, 6);
    gtk_widget_set_margin_bottom(l, 4);
    gtk_widget_set_margin_start(l, 8);
    return l;
}

static GtkWidget * pop_dim(const char * text)
{
    GtkWidget * l = gtk_label_new(text);
    gtk_widget_add_css_class(l, "dim-label");
    gtk_label_set_wrap(GTK_LABEL(l), TRUE);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_widget_set_margin_start(l, 8);
    gtk_widget_set_margin_bottom(l, 6);
    return l;
}

static void box_clear(GtkWidget * box)
{
    GtkWidget * c;
    while((c = gtk_widget_get_first_child(box))) gtk_box_remove(GTK_BOX(box), c);
}

static void dl_fill(Win * w)
{
    box_clear(w->dlbox);
    g_ptr_array_set_size(w->dlrows, 0);
    w->dl_gen = g_dl_gen;
    gtk_box_append(GTK_BOX(w->dlbox), pop_head("Downloads"));
    if(!g_dls->len)
        gtk_box_append(GTK_BOX(w->dlbox), pop_dim("Nada baixado ainda. Os arquivos v\xc3\xa3o para a pasta Downloads."));
    for(guint i = g_dls->len; i-- > 0;) {
        DlRow * r = g_new0(DlRow, 1);
        r->d = g_dls->pdata[i];
        GtkWidget * row = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
        GtkWidget * top = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
        gtk_widget_set_margin_start(row, 8);
        gtk_widget_set_margin_end(row, 8);
        gtk_widget_set_margin_bottom(row, 8);
        r->lbl = GTK_LABEL(gtk_label_new(""));
        gtk_label_set_ellipsize(r->lbl, PANGO_ELLIPSIZE_MIDDLE);
        gtk_label_set_xalign(r->lbl, 0);
        gtk_widget_set_hexpand(GTK_WIDGET(r->lbl), TRUE);
        r->btn = GTK_BUTTON(gtk_button_new_with_label("Abrir"));
        g_object_set_data(G_OBJECT(r->btn), "dl", r->d);
        g_signal_connect(r->btn, "clicked", G_CALLBACK(dl_btn_clicked), w);
        r->bar = GTK_PROGRESS_BAR(gtk_progress_bar_new());
        gtk_box_append(GTK_BOX(top), GTK_WIDGET(r->lbl));
        gtk_box_append(GTK_BOX(top), GTK_WIDGET(r->btn));
        gtk_box_append(GTK_BOX(row), top);
        gtk_box_append(GTK_BOX(row), GTK_WIDGET(r->bar));
        gtk_box_append(GTK_BOX(w->dlbox), row);
        g_ptr_array_add(w->dlrows, r);
        dl_row_update(r);
    }
}

static gboolean dl_tick(gpointer p)
{
    Win * w = p;
    if(w->dl_gen != g_dl_gen) dl_fill(w);
    else for(guint i = 0; i < w->dlrows->len; i++) dl_row_update(w->dlrows->pdata[i]);
    return G_SOURCE_CONTINUE;
}

static void on_dl_show(GtkWidget * p, Win * w)
{
    (void)p;
    dl_fill(w);
    if(!w->dl_timer) w->dl_timer = g_timeout_add(500, dl_tick, w);
}

static void on_dl_hide(GtkWidget * p, Win * w)
{
    (void)p;
    if(w->dl_timer) g_source_remove(w->dl_timer);
    w->dl_timer = 0;
}

/* ------------------------------------------- menu de favoritos e historico */

static void menu_open_uri(GtkButton * b, Win * w)
{
    const char * u = g_object_get_data(G_OBJECT(b), "uri");
    gtk_menu_button_popdown(w->menu);
    WebKitWebView * v = cur_view(w);
    if(!v) v = new_tab(w, NULL, NULL, TRUE);
    w->editing = FALSE;
    if(u) webkit_web_view_load_uri(v, u);
    gtk_widget_grab_focus(GTK_WIDGET(v));
}

static GtkWidget * menu_row(Win * w, Item * it)
{
    GtkWidget * b = gtk_button_new();
    gtk_widget_add_css_class(b, "flat");
    GtkWidget * l = gtk_label_new(*it->title ? it->title : it->uri);
    gtk_label_set_ellipsize(GTK_LABEL(l), PANGO_ELLIPSIZE_END);
    gtk_label_set_xalign(GTK_LABEL(l), 0);
    gtk_button_set_child(GTK_BUTTON(b), l);
    gtk_widget_set_tooltip_text(b, it->uri);
    g_object_set_data_full(G_OBJECT(b), "uri", g_strdup(it->uri), g_free);
    g_signal_connect(b, "clicked", G_CALLBACK(menu_open_uri), w);
    return b;
}

static void on_clear_hist(GtkButton * b, Win * w)
{
    (void)b;
    g_ptr_array_set_size(g_hist, 0);
    mark(1);
    g_store_dirty = TRUE;
    gtk_menu_button_popdown(w->menu);
    notify_brief(w, "Hist\xc3\xb3rico apagado");
}

static void on_menu_show(GtkWidget * p, Win * w)
{
    (void)p;
    box_clear(w->menubox);
    gtk_box_append(GTK_BOX(w->menubox), pop_head("Favoritos"));
    if(!g_favs->len)
        gtk_box_append(GTK_BOX(w->menubox),
                       pop_dim("Nenhum ainda: clique na estrela da barra de endere\xc3\xa7o (ou Ctrl+D)."));
    for(guint i = 0; i < g_favs->len; i++) gtk_box_append(GTK_BOX(w->menubox), menu_row(w, g_favs->pdata[i]));
    gtk_box_append(GTK_BOX(w->menubox), pop_head("Hist\xc3\xb3rico"));
    if(!g_hist->len) gtk_box_append(GTK_BOX(w->menubox), pop_dim("Vazio."));
    for(guint i = 0; i < g_hist->len && i < 25; i++) gtk_box_append(GTK_BOX(w->menubox), menu_row(w, g_hist->pdata[i]));
    if(g_hist->len) {
        GtkWidget * c = gtk_button_new_with_label("Apagar hist\xc3\xb3rico");
        gtk_widget_set_margin_top(c, 6);
        g_signal_connect(c, "clicked", G_CALLBACK(on_clear_hist), w);
        gtk_box_append(GTK_BOX(w->menubox), c);
    }
}

static GtkMenuButton * pop_button(const char * icon, const char * tip, GtkWidget ** box, GCallback show,
                                  GCallback hide, Win * w)
{
    GtkWidget * mb = gtk_menu_button_new();
    gtk_menu_button_set_icon_name(GTK_MENU_BUTTON(mb), icon);
    gtk_widget_set_tooltip_text(mb, tip);
    GtkWidget * pop = gtk_popover_new();
    GtkWidget * sc = gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(sc), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(sc), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(sc), 460);
    *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_size_request(*box, 380, -1);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(sc), *box);
    gtk_popover_set_child(GTK_POPOVER(pop), sc);
    gtk_menu_button_set_popover(GTK_MENU_BUTTON(mb), pop);
    g_signal_connect(pop, "show", show, w);
    if(hide) g_signal_connect(pop, "hide", hide, w);
    return GTK_MENU_BUTTON(mb);
}

/* ------------------------------------------------------- pagina inicial */

static const char HOME_HEAD[] =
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
    ".s a i{font-style:normal;max-width:84px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap}"
    "</style></head><body><h1>beleleuOS</h1>"
    "<form action='https://duckduckgo.com/' method='get'><input name='q' placeholder='Pesquisar ou digitar endere\xc3\xa7o' autofocus></form>"
    "<div class='s'>";

static const char HOME_TILES[] =
    "<a href='https://www.youtube.com'><b style='background:#c4302b'>&#9654;</b>YouTube</a>"
    "<a href='https://www.google.com'><b>G</b>Google</a>"
    "<a href='https://pt.wikipedia.org'><b>W</b>Wikip\xc3\xa9" "dia</a>"
    "<a href='https://github.com'><b>&lt;/&gt;</b>GitHub</a>"
    "<a href='https://web.whatsapp.com'><b style='background:#1f8f4e'>&#9993;</b>WhatsApp</a>"
    "<a href='https://www.reddit.com'><b style='background:#d94a1a'>r</b>Reddit</a>";

/* favorito vira um atalho na pagina inicial: letra do site + nome */
static void home_tile(GString * s, Item * it)
{
    GUri * gu = g_uri_parse(it->uri, G_URI_FLAGS_NONE, NULL);
    const char * host = gu ? g_uri_get_host(gu) : NULL;
    if(host && g_str_has_prefix(host, "www.")) host += 4;
    char letter = host && g_ascii_isalnum(host[0]) ? g_ascii_toupper(host[0]) : '*';
    char * eu = g_markup_escape_text(it->uri, -1);
    char * et = g_markup_escape_text(*it->title ? it->title : (host ? host : it->uri), -1);
    g_string_append_printf(s, "<a href='%s' title='%s'><b style='background:#2d4f8a'>%c</b><i>%s</i></a>",
                           eu, et, letter, et);
    g_free(eu);
    g_free(et);
    if(gu) g_uri_unref(gu);
}

static void home_scheme(WebKitURISchemeRequest * req, gpointer u)
{
    (void)u;
    GString * s = g_string_new(HOME_HEAD);
    for(guint i = 0; i < g_favs->len && i < 18; i++) home_tile(s, g_favs->pdata[i]);
    g_string_append(s, HOME_TILES);
    g_string_append(s, "</div></body></html>");
    gint64 len = (gint64)s->len;
    GBytes * b = g_string_free_to_bytes(s);
    GInputStream * st = g_memory_input_stream_new_from_bytes(b);
    webkit_uri_scheme_request_finish(req, st, len, "text/html");
    g_object_unref(st);
    g_bytes_unref(b);
}

/* ------------------------------------------------------------------ janela */

static const char CSS[] =
    "window.navegador headerbar{min-height:42px;padding:2px 6px;}"
    "window.navegador entry.url{min-height:30px;border-radius:9px;}"
    "window.navegador notebook>header{padding:0;}"
    "window.navegador notebook>header tab{min-height:26px;padding:2px 6px 2px 12px;}"
    "window.navegador button.tabclose{min-height:18px;min-width:18px;padding:0;margin:0;}"
    "window.navegador .note{padding:6px 14px;background:alpha(#000,.55);border-radius:10px;margin:10px;color:#fff;}";

static void win_destroy(GtkWidget * wd, Win * w)
{
    (void)wd;
    if(w->note_timer) g_source_remove(w->note_timer);
    if(w->dl_timer) g_source_remove(w->dl_timer);
    g_ptr_array_unref(w->dlrows);
    if(g_last_win == w) g_last_win = NULL;
    g_free(w);
}

static gboolean win_focus(GtkWindow * win, GParamSpec * ps, Win * w)
{
    (void)ps;
    if(gtk_window_is_active(win)) g_last_win = w;
    return FALSE;
}

/* fechou a janela no X: guarda as abas para reabrir na proxima vez */
static gboolean on_close_request(GtkWindow * win, Win * w)
{
    (void)win; (void)w;
    if(g_list_length(gtk_application_get_windows(g_app)) <= 1) {
        mark(4);
        flush_now();
        g_frozen = TRUE;
    }
    return FALSE;
}

static Win * new_window(GtkApplication * app)
{
    Win * w = g_new0(Win, 1);
    w->win = GTK_APPLICATION_WINDOW(gtk_application_window_new(app));
    gtk_widget_add_css_class(GTK_WIDGET(w->win), "navegador");
    gtk_window_set_default_size(GTK_WINDOW(w->win), 1100, 720);
    gtk_window_set_title(GTK_WINDOW(w->win), "Navegador");
    gtk_window_set_icon_name(GTK_WINDOW(w->win), APP_ID);
    g_object_set_data(G_OBJECT(w->win), "win", w);
    w->dlrows = g_ptr_array_new_with_free_func(g_free);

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
    g_signal_connect(w->url, "changed", G_CALLBACK(on_url_changed), w);
    g_signal_connect(w->url, "icon-press", G_CALLBACK(on_url_icon), w);
    GtkEventController * fc = gtk_event_controller_focus_new();
    g_signal_connect(fc, "enter", G_CALLBACK(on_url_enter), w);
    gtk_widget_add_controller(GTK_WIDGET(w->url), fc);
    completion_attach(w);
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(hb), GTK_WIDGET(w->url));

    GtkWidget * plus = gtk_button_new_from_icon_name("list-add-symbolic");
    gtk_widget_set_tooltip_text(plus, "Nova aba (Ctrl+T)");
    g_signal_connect(plus, "clicked", G_CALLBACK(on_newtab), w);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), plus);
    w->menu = pop_button("open-menu-symbolic", "Favoritos e hist\xc3\xb3rico (Ctrl+H)", &w->menubox,
                         G_CALLBACK(on_menu_show), NULL, w);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), GTK_WIDGET(w->menu));
    w->dlbtn = pop_button("folder-download-symbolic", "Downloads (Ctrl+J)", &w->dlbox,
                          G_CALLBACK(on_dl_show), G_CALLBACK(on_dl_hide), w);
    gtk_header_bar_pack_end(GTK_HEADER_BAR(hb), GTK_WIDGET(w->dlbtn));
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
    g_signal_connect(w->win, "close-request", G_CALLBACK(on_close_request), w);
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

    g_dir = g_build_filename(g_get_user_data_dir(), "beleleu-navegador", NULL);
    g_mkdir_with_parents(g_dir, 0700);
    g_hist = list_load("historico.txt");
    g_favs = list_load("favoritos.txt");
    g_dls = g_ptr_array_new_with_free_func(g_object_unref);
    adblock_init();

    WebKitWebContext * ctx = webkit_web_context_get_default();
    webkit_web_context_set_cache_model(ctx, WEBKIT_CACHE_MODEL_WEB_BROWSER);
    webkit_web_context_register_uri_scheme(ctx, "beleleu", home_scheme, NULL, NULL);
    const char * langs[] = { "pt-BR", "pt", "en", NULL };
    webkit_web_context_set_preferred_languages(ctx, langs);
    webkit_web_context_set_spell_checking_enabled(ctx, FALSE);
}

/* reabre as abas da ultima vez; so a primeira carrega agora, as outras
 * quando a pessoa clicar nelas */
static gboolean session_restore(Win * w)
{
    char * path = g_build_filename(g_dir, "sessao.txt", NULL), * txt = NULL;
    int n = 0;
    if(g_file_get_contents(path, &txt, NULL, NULL)) {
        char ** lines = g_strsplit(txt, "\n", -1);
        for(int i = 0; lines[i] && n < 40; i++) {
            if(!*lines[i]) continue;
            if(n == 0) new_tab(w, lines[i], NULL, TRUE);
            else {
                WebKitWebView * v = new_tab(w, NULL, NULL, FALSE);
                g_object_set_data_full(G_OBJECT(v), "pendente", g_strdup(lines[i]), g_free);
                tab_title(w, v);
            }
            n++;
        }
        g_strfreev(lines);
        g_free(txt);
    }
    g_free(path);
    return n > 0;
}

static void on_activate(GtkApplication * app, gpointer u)
{
    (void)u;
    Win * w = new_window(app);
    gboolean first = !g_restored;
    g_restored = TRUE;
    g_frozen = FALSE;
    if(!(first && session_restore(w))) new_tab(w, HOME_URI, NULL, TRUE);
    gtk_window_present(GTK_WINDOW(w->win));
}

static void on_shutdown(GApplication * app, gpointer u)
{
    (void)app; (void)u;
    flush_now();
}

static void on_open(GApplication * app, GFile ** files, int n, const char * hint, gpointer u)
{
    (void)hint; (void)u;
    /* link aberto por outro app: aba nova na janela que ja existe */
    Win * w = g_last_win;
    g_restored = TRUE;
    g_frozen = FALSE;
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
    /* sem GPU de verdade (VM, placa sem driver 3D): so a interface GTK
     * desenha na CPU. O WebKit fica no modo normal: desligar a aceleracao
     * dele (politica NEVER, sem dmabuf) trava o YouTube no 0:00 (testado
     * na VM com o MiniBrowser) */
    g_soft = !real_gpu();
    if(g_soft) g_setenv("GSK_RENDERER", "cairo", FALSE);
    GtkApplication * app = gtk_application_new(APP_ID, G_APPLICATION_HANDLES_OPEN);
    g_app = app;
    g_signal_connect(app, "shutdown", G_CALLBACK(on_shutdown), NULL);
    g_signal_connect(app, "startup", G_CALLBACK(on_startup), NULL);
    g_signal_connect(app, "activate", G_CALLBACK(on_activate), NULL);
    g_signal_connect(app, "open", G_CALLBACK(on_open), NULL);
    int r = g_application_run(G_APPLICATION(app), argc, argv);
    g_object_unref(app);
    return r;
}
