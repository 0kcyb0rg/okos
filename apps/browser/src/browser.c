/* okos-browser: the Web app. A small browser in okOS's style on WebKit (WebKitGTK, kept up to date by
   Ubuntu's own updates). Runs full screen under cage, launched from okOS like any app.

   Light on purpose: two tabs at most, pictures can be switched off, no GPU work (the GMA 4500 can't help),
   cache sized for reading rather than for a hundred tabs, video waits for a tap.

   Keys (shown along the bottom, like everywhere in okOS):
     Ctrl+L address bar   Ctrl+T second tab   Ctrl+W close tab   Ctrl+Tab / Ctrl+1 / Ctrl+2 switch tabs
     Alt+Left / Alt+Right back / forward     F5 reload   Esc stop (or leave the address bar)
     Ctrl+I pictures on/off   Ctrl+M phone-sized pages   Ctrl+= / Ctrl+- / Ctrl+0 zoom
     Windows key: back to the okOS home screen (tabs come back next time)   Ctrl+Q quit

   Settings: ~/.config/okos/web.conf. Open tabs: ~/.config/okos/web-session. Cookies and site data:
   ~/.local/share/okos/web. Downloads: ~/Downloads. */
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>

#define MAXTABS 2
#define SEARCH "https://html.duckduckgo.com/html/?q="
#define MOBILE_UA "Mozilla/5.0 (Linux; Android 14; okOS) AppleWebKit/605.1.15 (KHTML, like Gecko) Version/18.0 Mobile Safari/605.1.15"

typedef struct { WebKitWebView *v; GtkWidget *pill, *label; } Tab;
static Tab tabs[MAXTABS]; static int ntabs, cur;
static GtkWidget *win, *stack, *entry, *tabbox, *plus, *back_b, *fwd_b, *img_b, *mob_b, *zoom_l, *status, *progress, *hints;
static WebKitWebContext *ctx;
static WebKitSettings *settings;
static gboolean images = TRUE, mobile = FALSE;
static double zoom = 1.25;
static char cfg_dir[600], data_dir[600], cache_dir[600];
static char col[32][2][16]; static int ncol;   /* the okOS theme's colours */

/* ---------------- okOS theme ---------------- */
static const char *C(const char *k, const char *def) { for (int i = 0; i < ncol; i++) if (!strcmp(col[i][0], k)) return col[i][1]; return def; }
static void theme_load(void) {
    int idx = 1;
    const char *tf = getenv("ATV_THEME_FILE"); char tp[700];
    if (!tf) { snprintf(tp, sizeof tp, "%s/theme", cfg_dir); tf = tp; }
    FILE *f = fopen(tf, "r"); if (f) { if (fscanf(f, "%d", &idx) != 1) idx = 1; fclose(f); }
    gchar *js = 0;
    if (!g_file_get_contents("/usr/share/okos/themes.json", &js, 0, 0)) return;
    /* the idx-th {"name": ...} object, then "key": "#rrggbb" pairs in it */
    char *p = js;
    for (int i = 0; i <= idx && p; i++) { p = strstr(p, "\"name\""); if (p && i < idx) p++; }
    if (!p) { p = strstr(js, "\"name\""); if (!p) { g_free(js); return; } }
    char *end = strstr(p + 1, "\"name\""); if (!end) end = p + strlen(p);
    while ((p = strchr(p, '"')) && p < end && ncol < 32) {
        char *k1 = p + 1, *k2 = strchr(k1, '"'); if (!k2 || k2 > end) break;
        char *v1 = k2 + 1; while (*v1 == ':' || *v1 == ' ') v1++;
        if (*v1 == '"' && v1[1] == '#') {
            char *v2 = strchr(v1 + 1, '"');
            if (v2 && v2 - v1 - 1 < 16 && k2 - k1 < 16) {
                snprintf(col[ncol][0], 16, "%.*s", (int)(k2 - k1), k1);
                snprintf(col[ncol][1], 16, "%.*s", (int)(v2 - v1 - 1), v1 + 1);
                ncol++;
            }
            p = v2 ? v2 + 1 : v1 + 1;
        } else p = k2 + 1;
    }
    g_free(js);
}
static void css_apply(void) {
    char css[6000];
    snprintf(css, sizeof css,
        "* { font-family: 'm5x7 Term', monospace; font-size: 22px; letter-spacing: -2px; }"
        "window, .okbg { background: %s; }"
        ".bar { background: %s; border-bottom: 3px solid %s; padding: 4px 6px; }"
        ".foot { background: %s; border-top: 3px solid %s; padding: 2px 10px; color: %s; }"
        "button { background: %s; color: %s; border: 2px solid %s; border-radius: 6px; padding: 0 10px; min-height: 34px; box-shadow: none; text-shadow: none; -gtk-icon-shadow: none; }"
        "button:hover { background: %s; }"
        "button:disabled { color: %s; background: %s; }"
        "button.on { background: %s; color: %s; border-color: %s; }"
        "button.pill { border-radius: 14px; }"
        "button.pill.cur { background: %s; color: %s; border-color: %s; }"
        "entry { background: %s; color: %s; border: 2px solid %s; border-radius: 6px; min-height: 34px; caret-color: %s; box-shadow: none; }"
        "entry:focus { border-color: %s; }"
        "entry selection { background: %s; color: %s; }"
        "progressbar trough { min-height: 3px; background: %s; border: none; border-radius: 0; }"
        "progressbar progress { min-height: 3px; background: %s; border: none; border-radius: 0; }"
        "label { color: %s; } label.dim { color: %s; }"
        "menu, .menu { background: %s; border: 3px solid %s; padding: 6px; } menuitem { padding: 8px 18px; } menuitem:hover { background: %s; } menuitem:hover label { color: %s; }",
        C("bg1", "#16162c"),
        C("win", "#282a4e"), C("outline", "#0a0a18"),
        C("win", "#282a4e"), C("outline", "#0a0a18"), C("dim", "#8282aa"),
        C("panel", "#1e203e"), C("text", "#e8e8fa"), C("rim", "#464a78"),
        C("rowalt", "#242648"),
        C("dim", "#8282aa"), C("panel", "#1e203e"),
        C("accent", "#ff6ea0"), C("hitext", "#ffffff"), C("accentd", "#c84682"),
        C("hilite", "#785adc"), C("hitext", "#ffffff"), C("hiedge", "#503caa"),
        C("panel", "#1e203e"), C("text", "#e8e8fa"), C("rim", "#464a78"), C("accent", "#ff6ea0"),
        C("accent", "#ff6ea0"),
        C("hilite", "#785adc"), C("hitext", "#ffffff"),
        C("panel", "#1e203e"), C("accent", "#ff6ea0"),
        C("text", "#e8e8fa"), C("dim", "#8282aa"),
        C("win", "#282a4e"), C("outline", "#0a0a18"), C("hilite", "#785adc"), C("hitext", "#ffffff"));
    GtkCssProvider *pr = gtk_css_provider_new();
    gtk_css_provider_load_from_data(pr, css, -1, 0);
    gtk_style_context_add_provider_for_screen(gdk_screen_get_default(), GTK_STYLE_PROVIDER(pr), GTK_STYLE_PROVIDER_PRIORITY_USER);
}

/* ---------------- settings and the session ---------------- */
static void conf_load(void) {
    char p[700]; snprintf(p, sizeof p, "%s/web.conf", cfg_dir);
    FILE *f = fopen(p, "r"); if (!f) return;
    char l[200];
    while (fgets(l, sizeof l, f)) {
        if (!strncmp(l, "images=", 7)) images = atoi(l + 7) != 0;
        else if (!strncmp(l, "mobile=", 7)) mobile = atoi(l + 7) != 0;
        else if (!strncmp(l, "zoom=", 5)) { double z = g_ascii_strtod(l + 5, 0); if (z >= 0.5 && z <= 3) zoom = z; }
    }
    fclose(f);
}
static void conf_save(void) {
    char p[700]; snprintf(p, sizeof p, "%s/web.conf", cfg_dir);
    FILE *f = fopen(p, "w"); if (!f) return;
    char z[32]; g_ascii_dtostr(z, sizeof z, zoom);
    fprintf(f, "images=%d\nmobile=%d\nzoom=%s\n", images, mobile, z);
    fclose(f);
}
static void session_save(void) {
    char p[700]; snprintf(p, sizeof p, "%s/web-session", cfg_dir);
    FILE *f = fopen(p, "w"); if (!f) return;
    for (int i = 0; i < ntabs; i++) {
        const char *u = webkit_web_view_get_uri(tabs[i].v);
        fprintf(f, "%s%s\n", i == cur ? "*" : "", u && strncmp(u, "about:", 6) && strncmp(u, "okos:", 5) ? u : "");
    }
    fclose(f);
}

/* ---------------- the start page ---------------- */
static void start_page(WebKitWebView *v) {
    char html[5000];
    snprintf(html, sizeof html,
        "<!doctype html><html><head><meta name=viewport content='width=device-width'><title>New tab</title><style>"
        "body{background:%s;color:%s;font:20px/1.5 sans-serif;margin:0;padding:48px 64px}"
        "h1{font-size:30px;margin:0 0 6px;color:%s} p{color:%s;margin:0 0 28px}"
        "a{display:inline-block;margin:0 14px 14px 0;padding:12px 20px;border-radius:12px;background:%s;color:%s;text-decoration:none;border:2px solid %s}"
        "a:hover{background:%s;color:%s}</style></head><body>"
        "<h1>Where to?</h1><p>Type an address or some words in the bar at the top (Ctrl+L).</p>"
        "<a href='https://en.m.wikipedia.org/'>Wikipedia</a>"
        "<a href='https://html.duckduckgo.com/html/'>DuckDuckGo</a>"
        "<a href='https://text.npr.org/'>NPR (text)</a>"
        "<a href='https://lite.cnn.com/'>CNN Lite</a>"
        "<a href='https://news.ycombinator.com/'>Hacker News</a>"
        "<a href='https://okcyborg.com/'>okcyborg.com</a>"
        "</body></html>",
        C("bg1", "#16162c"), C("text", "#e8e8fa"), C("accent", "#ff6ea0"), C("dim", "#8282aa"),
        C("panel", "#1e203e"), C("text", "#e8e8fa"), C("rim", "#464a78"), C("hilite", "#785adc"), C("hitext", "#ffffff"));
    webkit_web_view_load_html(v, html, "okos:start");
}
static void error_page(WebKitWebView *v, const char *uri, const char *why) {
    char html[4000];
    gchar *eu = g_markup_escape_text(uri ? uri : "", -1), *ew = g_markup_escape_text(why ? why : "", -1);
    snprintf(html, sizeof html,
        "<!doctype html><html><head><title>Not opened</title><style>body{background:%s;color:%s;font:20px/1.5 sans-serif;padding:48px 64px}"
        "h1{color:%s;font-size:28px} code{color:%s}</style></head><body><h1>That page didn't open.</h1>"
        "<p>Is the Wi-Fi on? Press F5 to try again.</p><p><code>%s</code></p><p style='color:%s'>%s</p></body></html>",
        C("bg1", "#16162c"), C("text", "#e8e8fa"), C("accent", "#ff6ea0"), C("dim", "#8282aa"), eu, C("dim", "#8282aa"), ew);
    webkit_web_view_load_alternate_html(v, html, uri, 0);
    g_free(eu); g_free(ew);
}

/* ---------------- tabs ---------------- */
static int tab_of(WebKitWebView *v) { for (int i = 0; i < ntabs; i++) if (tabs[i].v == v) return i; return -1; }
static void bar_update(void) {
    if (!ntabs) return;
    WebKitWebView *v = tabs[cur].v;
    gtk_widget_set_sensitive(back_b, webkit_web_view_can_go_back(v));
    gtk_widget_set_sensitive(fwd_b, webkit_web_view_can_go_forward(v));
    if (!gtk_widget_has_focus(entry)) {
        const char *u = webkit_web_view_get_uri(v);
        gtk_entry_set_text(GTK_ENTRY(entry), u && strncmp(u, "okos:", 5) && strcmp(u, "about:blank") ? u : "");
    }
    for (int i = 0; i < ntabs; i++) {
        GtkStyleContext *sc = gtk_widget_get_style_context(tabs[i].pill);
        if (i == cur) gtk_style_context_add_class(sc, "cur"); else gtk_style_context_remove_class(sc, "cur");
        const char *t = webkit_web_view_get_title(tabs[i].v);
        char lab[64]; snprintf(lab, sizeof lab, "%d %.16s%s", i + 1, t && *t ? t : "New tab", t && strlen(t) > 16 ? ".." : "");
        gtk_label_set_text(GTK_LABEL(tabs[i].label), lab);
    }
    gtk_widget_set_visible(plus, ntabs < MAXTABS);
    char z[16]; snprintf(z, sizeof z, "%d%%", (int)(zoom * 100 + 0.5)); gtk_label_set_text(GTK_LABEL(zoom_l), z);
    GtkStyleContext *ic = gtk_widget_get_style_context(img_b), *mc = gtk_widget_get_style_context(mob_b);
    if (images) gtk_style_context_add_class(ic, "on"); else gtk_style_context_remove_class(ic, "on");
    if (mobile) gtk_style_context_add_class(mc, "on"); else gtk_style_context_remove_class(mc, "on");
    gtk_button_set_label(GTK_BUTTON(img_b), images ? "Pics" : "No pics");
}
static void tab_switch(int i) {
    if (i < 0 || i >= ntabs) return;
    cur = i;
    gtk_stack_set_visible_child(GTK_STACK(stack), GTK_WIDGET(tabs[i].v));
    gtk_widget_grab_focus(GTK_WIDGET(tabs[i].v));
    double p = webkit_web_view_get_estimated_load_progress(tabs[i].v);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), p >= 1 ? 0 : p);
    bar_update();
}
static void on_pill(GtkButton *b, gpointer d) { (void)b; tab_switch(GPOINTER_TO_INT(d)); }
static void on_title(WebKitWebView *v, GParamSpec *ps, gpointer d) { (void)v; (void)ps; (void)d; bar_update(); }
static void on_progress(WebKitWebView *v, GParamSpec *ps, gpointer d) {
    (void)ps; (void)d;
    if (tab_of(v) != cur) return;
    double p = webkit_web_view_get_estimated_load_progress(v);
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(progress), p >= 1 ? 0 : p);
}
static void on_load(WebKitWebView *v, WebKitLoadEvent ev, gpointer d) { (void)d; if (getenv("OKOS_WEB_DEBUG")) fprintf(stderr, "web: load %d %s\n", ev, webkit_web_view_get_uri(v)); bar_update(); }
static gboolean on_fail(WebKitWebView *v, WebKitLoadEvent ev, gchar *uri, GError *err, gpointer d) {
    (void)ev; (void)d;
    if (getenv("OKOS_WEB_DEBUG")) fprintf(stderr, "web: failed %s: %s\n", uri, err ? err->message : "?");
    if (g_error_matches(err, WEBKIT_NETWORK_ERROR, WEBKIT_NETWORK_ERROR_CANCELLED) || g_error_matches(err, WEBKIT_POLICY_ERROR, WEBKIT_POLICY_ERROR_FRAME_LOAD_INTERRUPTED_BY_POLICY_CHANGE)) return FALSE;
    error_page(v, uri, err ? err->message : "");
    return TRUE;
}
static gboolean on_tls(WebKitWebView *v, gchar *uri, GTlsCertificate *c, GTlsCertificateFlags e, gpointer d) {
    (void)c; (void)e; (void)d;
    error_page(v, uri, "Its security certificate isn't valid, so okOS didn't open it. (Is the laptop's clock right?)");
    return TRUE;
}
static void on_hover(WebKitWebView *v, WebKitHitTestResult *h, guint mods, gpointer d) {
    (void)mods; (void)d;
    if (tab_of(v) != cur) return;
    const char *u = webkit_hit_test_result_context_is_link(h) ? webkit_hit_test_result_get_link_uri(h) : 0;
    gtk_label_set_text(GTK_LABEL(status), u ? u : "");
}
static void zoom_set(double z);
static WebKitWebView *tab_new(WebKitWebView *related, const char *uri, gboolean show);
static GtkWidget *on_create(WebKitWebView *v, WebKitNavigationAction *a, gpointer d) {
    (void)d;
    WebKitURIRequest *r = webkit_navigation_action_get_request(a);
    const char *u = r ? webkit_uri_request_get_uri(r) : 0;
    if (ntabs >= MAXTABS) { if (u) webkit_web_view_load_uri(v, u); return 0; }   /* two tabs is the most: open it here */
    return GTK_WIDGET(tab_new(v, 0, TRUE));
}
static void on_ready(WebKitWebView *v, gpointer d) { (void)d; gtk_widget_show(GTK_WIDGET(v)); tab_switch(tab_of(v)); }
static void on_close(WebKitWebView *v, gpointer d);
static WebKitWebView *tab_new(WebKitWebView *related, const char *uri, gboolean show) {
    if (ntabs >= MAXTABS) return 0;
    WebKitWebView *v = related ? WEBKIT_WEB_VIEW(webkit_web_view_new_with_related_view(related))
                               : WEBKIT_WEB_VIEW(g_object_new(WEBKIT_TYPE_WEB_VIEW, "web-context", ctx, "settings", settings, NULL));
    if (related) webkit_web_view_set_settings(v, settings);
    webkit_web_view_set_zoom_level(v, zoom);
    int i = ntabs++;
    tabs[i].v = v;
    tabs[i].pill = gtk_button_new(); tabs[i].label = gtk_label_new("");
    gtk_container_add(GTK_CONTAINER(tabs[i].pill), tabs[i].label);
    gtk_style_context_add_class(gtk_widget_get_style_context(tabs[i].pill), "pill");
    gtk_widget_set_can_focus(tabs[i].pill, FALSE);
    g_signal_connect(tabs[i].pill, "clicked", G_CALLBACK(on_pill), GINT_TO_POINTER(i));
    gtk_box_pack_start(GTK_BOX(tabbox), tabs[i].pill, FALSE, FALSE, 0);
    gtk_widget_show_all(tabs[i].pill);
    gtk_stack_add_named(GTK_STACK(stack), GTK_WIDGET(v), i ? "t2" : "t1");
    g_signal_connect(v, "notify::title", G_CALLBACK(on_title), 0);
    g_signal_connect(v, "notify::estimated-load-progress", G_CALLBACK(on_progress), 0);
    g_signal_connect(v, "load-changed", G_CALLBACK(on_load), 0);
    g_signal_connect(v, "load-failed", G_CALLBACK(on_fail), 0);
    g_signal_connect(v, "load-failed-with-tls-errors", G_CALLBACK(on_tls), 0);
    g_signal_connect(v, "mouse-target-changed", G_CALLBACK(on_hover), 0);
    g_signal_connect(v, "create", G_CALLBACK(on_create), 0);
    g_signal_connect(v, "ready-to-show", G_CALLBACK(on_ready), 0);
    g_signal_connect(v, "close", G_CALLBACK(on_close), 0);
    if (!related) {
        gtk_widget_show(GTK_WIDGET(v));
        if (uri && *uri) webkit_web_view_load_uri(v, uri); else start_page(v);
        if (show) tab_switch(i);
    }
    return v;
}
static void tab_close(int i) {
    if (i < 0 || i >= ntabs) return;
    if (ntabs == 1) { start_page(tabs[0].v); return; }   /* the last tab: back to the start page */
    gtk_widget_destroy(tabs[i].pill);
    gtk_widget_destroy(GTK_WIDGET(tabs[i].v));
    for (int j = i; j < ntabs - 1; j++) {
        tabs[j] = tabs[j + 1];
        g_signal_handlers_disconnect_matched(tabs[j].pill, G_SIGNAL_MATCH_FUNC, 0, 0, 0, (gpointer)on_pill, 0);
        g_signal_connect(tabs[j].pill, "clicked", G_CALLBACK(on_pill), GINT_TO_POINTER(j));
    }
    ntabs--;
    tab_switch(cur >= ntabs ? ntabs - 1 : cur > i ? cur - 1 : cur);
}
static void on_close(WebKitWebView *v, gpointer d) { (void)d; tab_close(tab_of(v)); }

/* ---------------- the bar ---------------- */
static void go(const char *text) {
    while (*text == ' ') text++;
    if (!*text) return;
    gchar *u;
    if (strstr(text, "://") || !strncmp(text, "about:", 6)) u = g_strdup(text);
    else if (!strchr(text, ' ') && (strchr(text, '.') || !strncmp(text, "localhost", 9))) u = g_strconcat("https://", text, NULL);
    else { gchar *q = g_uri_escape_string(text, 0, TRUE); u = g_strconcat(SEARCH, q, NULL); g_free(q); }
    webkit_web_view_load_uri(tabs[cur].v, u);
    g_free(u);
    gtk_widget_grab_focus(GTK_WIDGET(tabs[cur].v));
}
static void on_entry(GtkEntry *e, gpointer d) { (void)d; go(gtk_entry_get_text(e)); }
static void on_back(GtkButton *b, gpointer d) { (void)b; (void)d; webkit_web_view_go_back(tabs[cur].v); }
static void on_fwd(GtkButton *b, gpointer d) { (void)b; (void)d; webkit_web_view_go_forward(tabs[cur].v); }
static void on_reload(GtkButton *b, gpointer d) { (void)b; (void)d; webkit_web_view_reload(tabs[cur].v); }
static void on_plus(GtkButton *b, gpointer d) { (void)b; (void)d; tab_new(0, 0, TRUE); gtk_widget_grab_focus(entry); }
static void images_set(gboolean on) {
    images = on; webkit_settings_set_auto_load_images(settings, on); conf_save(); bar_update();
    webkit_web_view_reload(tabs[cur].v);
}
static void mobile_set(gboolean on) {
    mobile = on;
    if (on) webkit_settings_set_user_agent(settings, MOBILE_UA); else webkit_settings_set_user_agent(settings, 0);
    conf_save(); bar_update();
    webkit_web_view_reload(tabs[cur].v);
}
static void on_img(GtkButton *b, gpointer d) { (void)b; (void)d; images_set(!images); }
static void on_mob(GtkButton *b, gpointer d) { (void)b; (void)d; mobile_set(!mobile); }
static void zoom_set(double z) {
    if (z < 0.5) z = 0.5;
    if (z > 3) z = 3;
    zoom = z;
    for (int i = 0; i < ntabs; i++) webkit_web_view_set_zoom_level(tabs[i].v, zoom);
    conf_save(); bar_update();
}
static void on_zin(GtkButton *b, gpointer d) { (void)b; (void)d; zoom_set(zoom + 0.1); }
static void on_zout(GtkButton *b, gpointer d) { (void)b; (void)d; zoom_set(zoom - 0.1); }
static void quit_all(void) { session_save(); conf_save(); gtk_main_quit(); }
static gboolean on_delete(GtkWidget *w, GdkEvent *e, gpointer d) { (void)w; (void)e; (void)d; quit_all(); return TRUE; }

/* F10: the okOS app menu. Web can't wait in the background (it has the whole screen to itself), so
   going home closes it; the tabs come back next time. */
static void on_menu_home(GtkMenuItem *i, gpointer d) { (void)i; (void)d; quit_all(); }
static void app_menu(void) {
    GtkWidget *m = gtk_menu_new();
    GtkWidget *a = gtk_menu_item_new_with_label("Home screen (tabs come back next time)");
    GtkWidget *b = gtk_menu_item_new_with_label("Quit Web");
    GtkWidget *c = gtk_menu_item_new_with_label("Back");
    g_signal_connect(a, "activate", G_CALLBACK(on_menu_home), 0);
    g_signal_connect(b, "activate", G_CALLBACK(on_menu_home), 0);
    gtk_menu_shell_append(GTK_MENU_SHELL(m), a); gtk_menu_shell_append(GTK_MENU_SHELL(m), b); gtk_menu_shell_append(GTK_MENU_SHELL(m), c);
    gtk_widget_show_all(m);
    gtk_menu_popup_at_widget(GTK_MENU(m), entry, GDK_GRAVITY_SOUTH, GDK_GRAVITY_NORTH, 0);
    gtk_menu_shell_select_first(GTK_MENU_SHELL(m), FALSE);
}
static gboolean on_key(GtkWidget *w, GdkEventKey *e, gpointer d) {
    (void)w; (void)d;
    guint k = gdk_keyval_to_lower(e->keyval);
    gboolean ctrl = e->state & GDK_CONTROL_MASK, alt = e->state & GDK_MOD1_MASK;
    if (k == GDK_KEY_Super_L || k == GDK_KEY_Super_R) { quit_all(); return TRUE; }   /* okOS: the Windows key goes home */
    if (ctrl) switch (k) {
        case GDK_KEY_l: gtk_widget_grab_focus(entry); gtk_editable_select_region(GTK_EDITABLE(entry), 0, -1); return TRUE;
        case GDK_KEY_t: if (ntabs < MAXTABS) { tab_new(0, 0, TRUE); gtk_widget_grab_focus(entry); } return TRUE;
        case GDK_KEY_w: tab_close(cur); return TRUE;
        case GDK_KEY_Tab: case GDK_KEY_ISO_Left_Tab: tab_switch((cur + 1) % ntabs); return TRUE;
        case GDK_KEY_1: tab_switch(0); return TRUE;
        case GDK_KEY_2: tab_switch(1); return TRUE;
        case GDK_KEY_i: images_set(!images); return TRUE;
        case GDK_KEY_m: mobile_set(!mobile); return TRUE;
        case GDK_KEY_equal: case GDK_KEY_plus: case GDK_KEY_KP_Add: zoom_set(zoom + 0.1); return TRUE;
        case GDK_KEY_minus: case GDK_KEY_KP_Subtract: zoom_set(zoom - 0.1); return TRUE;
        case GDK_KEY_0: zoom_set(1.25); return TRUE;
        case GDK_KEY_r: webkit_web_view_reload(tabs[cur].v); return TRUE;
        case GDK_KEY_q: quit_all(); return TRUE;
    }
    if (alt && k == GDK_KEY_Left) { webkit_web_view_go_back(tabs[cur].v); return TRUE; }
    if (alt && k == GDK_KEY_Right) { webkit_web_view_go_forward(tabs[cur].v); return TRUE; }
    if (k == GDK_KEY_F5) { webkit_web_view_reload(tabs[cur].v); return TRUE; }
    if (k == GDK_KEY_F10 || k == GDK_KEY_Menu) { app_menu(); return TRUE; }
    if (k == GDK_KEY_F6) { gtk_widget_grab_focus(entry); return TRUE; }
    if (k == GDK_KEY_Escape) {
        if (gtk_widget_has_focus(entry)) { gtk_widget_grab_focus(GTK_WIDGET(tabs[cur].v)); bar_update(); return TRUE; }
        webkit_web_view_stop_loading(tabs[cur].v); return FALSE;
    }
    return FALSE;
}

/* downloads go to ~/Downloads */
static gboolean on_dest(WebKitDownload *dl, gchar *name, gpointer d) {
    (void)d;
    const char *home = g_get_home_dir();
    gchar *dir = g_build_filename(home, "Downloads", NULL); g_mkdir_with_parents(dir, 0755);
    gchar *path = g_build_filename(dir, name, NULL), *uri = g_filename_to_uri(path, 0, 0);
    webkit_download_set_destination(dl, uri);
    char s[300]; snprintf(s, sizeof s, "Downloading %s...", name); gtk_label_set_text(GTK_LABEL(status), s);
    g_free(dir); g_free(path); g_free(uri);
    return TRUE;
}
static void on_dl_done(WebKitDownload *dl, gpointer d) { (void)dl; (void)d; gtk_label_set_text(GTK_LABEL(status), "Saved in Downloads"); }
static void on_download(WebKitWebContext *c, WebKitDownload *dl, gpointer d) {
    (void)c; (void)d;
    g_signal_connect(dl, "decide-destination", G_CALLBACK(on_dest), 0);
    g_signal_connect(dl, "finished", G_CALLBACK(on_dl_done), 0);
}

static GtkWidget *btn(const char *label, GCallback cb) {
    GtkWidget *b = gtk_button_new_with_label(label);
    gtk_widget_set_can_focus(b, FALSE);
    g_signal_connect(b, "clicked", cb, 0);
    return b;
}
static void hint(GString *s, const char *key, const char *what) {
    g_string_append_printf(s, "<span background='%s' foreground='%s'> %s </span> %s   ", C("accent", "#ff6ea0"), C("hitext", "#ffffff"), key, what);
}

int main(int argc, char **argv) {
    gtk_init(&argc, &argv);
    snprintf(cfg_dir, sizeof cfg_dir, "%s/.config/okos", g_get_home_dir()); g_mkdir_with_parents(cfg_dir, 0755);
    snprintf(data_dir, sizeof data_dir, "%s/.local/share/okos/web", g_get_home_dir()); g_mkdir_with_parents(data_dir, 0700);
    snprintf(cache_dir, sizeof cache_dir, "%s/.cache/okos/web", g_get_home_dir()); g_mkdir_with_parents(cache_dir, 0700);
    theme_load(); conf_load(); css_apply();

    WebKitWebsiteDataManager *dm = webkit_website_data_manager_new("base-data-directory", data_dir, "base-cache-directory", cache_dir, NULL);
    ctx = webkit_web_context_new_with_website_data_manager(dm);
    webkit_web_context_set_cache_model(ctx, WEBKIT_CACHE_MODEL_DOCUMENT_BROWSER);   /* small caches: 2 GB of memory */
    { gchar *bw = getenv("OKOS_WEB_NOSANDBOX") ? 0 : g_find_program_in_path("bwrap"); if (bw) { webkit_web_context_set_sandbox_enabled(ctx, TRUE); g_free(bw); } }
    { char cp[700]; snprintf(cp, sizeof cp, "%s/cookies.sqlite", data_dir);
      webkit_cookie_manager_set_persistent_storage(webkit_website_data_manager_get_cookie_manager(dm), cp, WEBKIT_COOKIE_PERSISTENT_STORAGE_SQLITE); }
    g_signal_connect(ctx, "download-started", G_CALLBACK(on_download), 0);
    if (getenv("OKOS_WEB_IGNORE_TLS")) webkit_website_data_manager_set_tls_errors_policy(dm, WEBKIT_TLS_ERRORS_POLICY_IGNORE);   /* testing behind a proxy only */
    {   /* a proxy from the environment (https_proxy), if there is one */
        const char *px = getenv("https_proxy"); if (!px || !*px) px = getenv("HTTPS_PROXY");
        if (px && *px) {
            WebKitNetworkProxySettings *ps = webkit_network_proxy_settings_new(px, 0);
            webkit_website_data_manager_set_network_proxy_settings(dm, WEBKIT_NETWORK_PROXY_MODE_CUSTOM, ps);
            webkit_network_proxy_settings_free(ps);
        }
    }

    settings = webkit_settings_new();
    webkit_settings_set_hardware_acceleration_policy(settings, WEBKIT_HARDWARE_ACCELERATION_POLICY_NEVER);
    webkit_settings_set_enable_webgl(settings, FALSE);
    webkit_settings_set_enable_smooth_scrolling(settings, FALSE);
    webkit_settings_set_media_playback_requires_user_gesture(settings, TRUE);
    webkit_settings_set_enable_developer_extras(settings, FALSE);
    webkit_settings_set_enable_page_cache(settings, FALSE);   /* don't keep old pages alive in memory */
    webkit_settings_set_auto_load_images(settings, images);
    if (mobile) webkit_settings_set_user_agent(settings, MOBILE_UA);

    win = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_title(GTK_WINDOW(win), "Web");
    gtk_window_set_default_size(GTK_WINDOW(win), 1280, 768);
    g_signal_connect(win, "delete-event", G_CALLBACK(on_delete), 0);
    g_signal_connect(win, "key-press-event", G_CALLBACK(on_key), 0);

    GtkWidget *vb = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
    gtk_container_add(GTK_CONTAINER(win), vb);
    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "bar");
    tabbox = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
    plus = btn("+", G_CALLBACK(on_plus));
    back_b = btn("<", G_CALLBACK(on_back)); fwd_b = btn(">", G_CALLBACK(on_fwd));
    GtkWidget *rel = btn("Reload", G_CALLBACK(on_reload));
    gtk_widget_set_tooltip_text(rel, "F5");
    entry = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(entry), "Address or search");
    g_signal_connect(entry, "activate", G_CALLBACK(on_entry), 0);
    img_b = btn("Pics", G_CALLBACK(on_img)); mob_b = btn("Phone", G_CALLBACK(on_mob));
    GtkWidget *zo = btn("-", G_CALLBACK(on_zout)), *zi = btn("+", G_CALLBACK(on_zin));
    zoom_l = gtk_label_new("");
    gtk_box_pack_start(GTK_BOX(bar), tabbox, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), plus, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), back_b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), fwd_b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), rel, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), entry, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(bar), img_b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), mob_b, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), zo, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), zoom_l, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(bar), zi, FALSE, FALSE, 0);
    gtk_box_pack_start(GTK_BOX(vb), bar, FALSE, FALSE, 0);
    progress = gtk_progress_bar_new();
    gtk_box_pack_start(GTK_BOX(vb), progress, FALSE, FALSE, 0);
    stack = gtk_stack_new();
    gtk_box_pack_start(GTK_BOX(vb), stack, TRUE, TRUE, 0);
    GtkWidget *foot = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_style_context_add_class(gtk_widget_get_style_context(foot), "foot");
    hints = gtk_label_new(0);
    GString *h = g_string_new(0);
    hint(h, "Ctrl+L", "Address"); hint(h, "Ctrl+T", "Tab"); hint(h, "Ctrl+I", "Pictures"); hint(h, "Ctrl+ -/+", "Zoom"); hint(h, "F10", "Menu");
    gtk_label_set_markup(GTK_LABEL(hints), h->str); g_string_free(h, TRUE);
    status = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(status), "dim");
    gtk_label_set_ellipsize(GTK_LABEL(status), PANGO_ELLIPSIZE_MIDDLE);
    gtk_box_pack_start(GTK_BOX(foot), hints, FALSE, FALSE, 0);
    gtk_box_pack_end(GTK_BOX(foot), status, TRUE, TRUE, 0);
    gtk_box_pack_start(GTK_BOX(vb), foot, FALSE, FALSE, 0);

    /* tabs from last time, or what was asked for */
    int restored = 0, want = 0;
    if (argc > 1) tab_new(0, argv[1], TRUE), restored = 1;
    else {
        char p[700]; snprintf(p, sizeof p, "%s/web-session", cfg_dir);
        FILE *f = fopen(p, "r");
        if (f) {
            char l[4096];
            while (fgets(l, sizeof l, f) && ntabs < MAXTABS) {
                l[strcspn(l, "\n")] = 0; char *u = l;
                if (*u == '*') { want = ntabs; u++; }
                tab_new(0, u, FALSE); restored = 1;
            }
            fclose(f);
        }
    }
    if (!restored) tab_new(0, 0, TRUE);
    gtk_widget_show_all(win);
    gtk_window_fullscreen(GTK_WINDOW(win));
    tab_switch(want < ntabs ? want : 0);
    if (!restored) gtk_widget_grab_focus(entry);
    gtk_main();
    return 0;
}
