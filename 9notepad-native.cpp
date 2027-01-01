// 9notepad-native — Terminal9 native plugin (ABI v1).
//
// Widget contract: a Terminal9 pane (VTE) on top — all 9* commands work —
// and a mousepad-style text editor below. Menus live in the host chrome
// (host->add_menu) and every menu item is also a `9pad` command the pane
// can issue over $NOTEPAD_SOCKET.
//
// Build: see Makefile (gtk+-3.0 + vte-2.91 only — no gtksourceview dep).

#include <gtk/gtk.h>
#include <vte/vte.h>
#include <gio/gio.h>
#include <gio/gunixsocketaddress.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <cmath>
#include <string>
#include <vector>
#include <deque>
#include <cstring>
#include <cstdlib>
#include <unistd.h>

#include "terminal9-native-plugin.h"
#include "terminal9-window-controls.h"

namespace {

struct UndoOp {
    bool insert;        // true = this op inserted `text` at `offset`
    gint offset;
    std::string text;
};

struct App {
    const Terminal9NativeHostV1 *host = nullptr;
    GtkWidget *window = nullptr;
    GtkWidget *view = nullptr;          // GtkTextView
    GtkTextBuffer *buffer = nullptr;
    GtkWidget *vte = nullptr;
    GtkWidget *paned = nullptr;         // pane/editor split (rollup target)
    GtkWidget *status = nullptr;        // status label
    GtkWidget *search_bar = nullptr;
    GtkWidget *search_entry = nullptr;
    gchar *filename = nullptr;          // absolute path or NULL
    gboolean dirty = FALSE;
    gboolean private_mode = FALSE;
    gboolean suppress_dirty = FALSE;
    gboolean undo_guard = FALSE;
    std::deque<UndoOp> undo_stack, redo_stack;
    gchar *socket_path = nullptr;
    GSocketService *service = nullptr;
    gdouble zoom = 1.0;
    PangoFontDescription *font = nullptr;
    GCancellable *cancellable = nullptr;
};

App *g_app = nullptr;

// ----------------------------------------------------------------- theme ---
// Terminal9's stock palette (same constants clientweb uses): pane fg/bg and
// the dark chrome for the widget area.
static void set_vte_palette(App *a) {
    GdkRGBA fg, bg;
    gdk_rgba_parse(&fg, "#f8e45c");
    gdk_rgba_parse(&bg, "#15811c");
    if (a->private_mode) {
        static const char *colors[] = {
            "#000000", "#cc0000", "#ff69b4", "#c4a000",
            "#3465a4", "#75507b", "#06989a", "#d3d7cf",
            "#555753", "#ef2929", "#ff69b4", "#fce94f",
            "#729fcf", "#ad7fa8", "#34e2e2", "#eeeeec"};
        GdkRGBA palette[G_N_ELEMENTS(colors)];
        for (gsize i = 0; i < G_N_ELEMENTS(colors); ++i)
            gdk_rgba_parse(&palette[i], colors[i]);
        vte_terminal_set_colors(VTE_TERMINAL(a->vte), &fg, &bg,
                                palette, G_N_ELEMENTS(palette));
    } else {
        vte_terminal_set_colors(VTE_TERMINAL(a->vte), &fg, &bg,
                                nullptr, 0);
    }
}

static void install_theme(App *a) {
    static gboolean done = FALSE;
    if (done) return;
    static const char *css =
        "paned.t9np { background-color: #202830; }"
        "paned.t9np > separator { background-color: #58636c;"
        " min-height: 4px; }"
        "menubar.t9np { background-color: #202830; color: #f6f3ec; }"
        "menubar.t9np > menuitem, menubar.t9np > menuitem label {"
        " color: #f6f3ec; background-color: #202830; padding: 4px 10px; }"
        "menubar.t9np > menuitem:hover {"
        " color: #ffffff; background-color: #405462; }"
        "menu.t9np-menu { background-color: #202830; color: #f6f3ec;"
        " border: 1px solid #58636c; }"
        "menu.t9np-menu menuitem, menu.t9np-menu menuitem label {"
        " color: #f6f3ec; background-color: #202830;"
        " min-height: 26px; padding: 4px 10px; }"
        "menu.t9np-menu menuitem:hover {"
        " color: #ffffff; background-color: #405462; }"
        "menu.t9np-menu separator { background-color: #58636c;"
        " min-height: 1px; }"
        "textview.t9np text { background-color: #202830; color: #f6f3ec;"
        " caret-color: #f6f3ec; }"
        "textview.t9np text selection {"
        " color: #ffffff; background-color: #405462; }"
        "label.t9np { color: #8a929b; background-color: #202830; }"
        "searchbar.t9np { background-color: #202830; color: #f6f3ec; }"
        "searchbar.t9np entry { background-color: #161b20;"
        " color: #f6f3ec; caret-color: #f6f3ec; }"
        "scrolledwindow.t9np { background-color: #202830; }";
    GtkCssProvider *provider = gtk_css_provider_new();
    if (gtk_css_provider_load_from_data(provider, css, -1, nullptr)) {
        gtk_style_context_add_provider_for_screen(
            gdk_screen_get_default(), GTK_STYLE_PROVIDER(provider),
            GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
        done = TRUE;
    }
    g_object_unref(provider);
}

// ---------------------------------------------------------------- editor ---

static void update_title(App *a) {
    const gchar *base = a->filename
        ? (strrchr(a->filename, '/') ? strrchr(a->filename, '/') + 1
                                     : a->filename)
        : "Untitled";
    g_autofree gchar *title = g_strdup_printf(
        "%s%s — 9Notepad", a->dirty ? "•" : "", base);
    if (a->host->set_window_title)
        a->host->set_window_title(a->window, title);
}

static void update_status(App *a) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_mark(
        a->buffer, &it, gtk_text_buffer_get_insert(a->buffer));
    const gchar *base = a->filename ? a->filename : "(untitled)";
    g_autofree gchar *msg = g_strdup_printf(
        "%s   Ln %d, Col %d   %s%s", base,
        gtk_text_iter_get_line(&it) + 1,
        gtk_text_iter_get_line_offset(&it) + 1,
        a->dirty ? "modified" : "saved",
        a->private_mode ? "   private" : "");
    gtk_label_set_text(GTK_LABEL(a->status), msg);
}

static void mark_dirty(App *a) {
    if (!a->dirty) {
        a->dirty = TRUE;
        update_title(a);
    }
    update_status(a);
}

static void on_insert_text(GtkTextBuffer *, GtkTextIter *loc,
                           gchar *text, gint len, App *a) {
    if (a->undo_guard) return;
    UndoOp op{true, gtk_text_iter_get_offset(loc),
              std::string(text, len > 0 ? len : 0)};
    a->undo_stack.push_back(op);
    if (a->undo_stack.size() > 500) a->undo_stack.pop_front();
    a->redo_stack.clear();
}

static void on_delete_range(GtkTextBuffer *, GtkTextIter *start,
                            GtkTextIter *end, App *a) {
    if (a->undo_guard) return;
    g_autofree gchar *text =
        gtk_text_buffer_get_text(a->buffer, start, end, FALSE);
    UndoOp op{false, gtk_text_iter_get_offset(start), text};
    a->undo_stack.push_back(op);
    if (a->undo_stack.size() > 500) a->undo_stack.pop_front();
    a->redo_stack.clear();
}

static void insert_at(App *a, gint offset, const std::string &text) {
    GtkTextIter it;
    gtk_text_buffer_get_iter_at_offset(a->buffer, &it, offset);
    a->undo_guard = TRUE;
    gtk_text_buffer_insert(a->buffer, &it, text.c_str(), -1);
    a->undo_guard = FALSE;
}

static void delete_range(App *a, gint offset, gint len) {
    GtkTextIter s, e;
    gtk_text_buffer_get_iter_at_offset(a->buffer, &s, offset);
    gtk_text_buffer_get_iter_at_offset(a->buffer, &e, offset + len);
    a->undo_guard = TRUE;
    gtk_text_buffer_delete(a->buffer, &s, &e);
    a->undo_guard = FALSE;
}

static void do_undo(App *a) {
    if (a->undo_stack.empty()) return;
    UndoOp op = a->undo_stack.back();
    a->undo_stack.pop_back();
    if (op.insert)
        delete_range(a, op.offset, (gint)op.text.size());
    else
        insert_at(a, op.offset, op.text);
    a->redo_stack.push_back(op);
    mark_dirty(a);
}

static void do_redo(App *a) {
    if (a->redo_stack.empty()) return;
    UndoOp op = a->redo_stack.back();
    a->redo_stack.pop_back();
    if (op.insert)
        insert_at(a, op.offset, op.text);
    else
        delete_range(a, op.offset, (gint)op.text.size());
    a->undo_stack.push_back(op);
    mark_dirty(a);
}

static void load_file(App *a, const gchar *path) {
    gchar *contents = nullptr;
    gsize len = 0;
    if (!g_file_get_contents(path, &contents, &len, nullptr)) {
        if (a->host->show_message)
            a->host->show_message(a->window, "9Notepad",
                "Could not open the file.");
        return;
    }
    a->suppress_dirty = TRUE;
    a->undo_guard = TRUE;
    gtk_text_buffer_set_text(a->buffer, contents, (gint)len);
    a->undo_guard = FALSE;
    a->suppress_dirty = FALSE;
    a->undo_stack.clear();
    a->redo_stack.clear();
    g_free(contents);
    g_free(a->filename);
    a->filename = g_strdup(path);
    a->dirty = FALSE;
    update_title(a);
    update_status(a);
}

static void save_file(App *a, const gchar *path, gboolean quiet) {
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(a->buffer, &s, &e);
    g_autofree gchar *text =
        gtk_text_buffer_get_text(a->buffer, &s, &e, FALSE);
    GError *err = nullptr;
    if (!g_file_set_contents(path, text, -1, &err)) {
        if (a->host->show_message && !quiet)
            a->host->show_message(a->window, "9Notepad",
                err ? err->message : "Save failed.");
        g_clear_error(&err);
        return;
    }
    g_free(a->filename);
    a->filename = g_strdup(path);
    a->dirty = FALSE;
    update_title(a);
    update_status(a);
}

static void new_buffer(App *a) {
    a->suppress_dirty = TRUE;
    a->undo_guard = TRUE;
    gtk_text_buffer_set_text(a->buffer, "", 0);
    a->undo_guard = FALSE;
    a->suppress_dirty = FALSE;
    a->undo_stack.clear();
    a->redo_stack.clear();
    g_free(a->filename);
    a->filename = nullptr;
    a->dirty = FALSE;
    update_title(a);
    update_status(a);
}

static gchar *run_open_dialog(App *a, gboolean save) {
    GtkWidget *d = gtk_file_chooser_dialog_new(
        save ? "Save As" : "Open", GTK_WINDOW(a->window),
        save ? GTK_FILE_CHOOSER_ACTION_SAVE
             : GTK_FILE_CHOOSER_ACTION_OPEN,
        "_Cancel", GTK_RESPONSE_CANCEL,
        save ? "_Save" : "_Open", GTK_RESPONSE_ACCEPT, nullptr);
    if (save)
        gtk_file_chooser_set_do_overwrite_confirmation(
            GTK_FILE_CHOOSER(d), TRUE);
    gchar *path = nullptr;
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_ACCEPT)
        path = gtk_file_chooser_get_filename(GTK_FILE_CHOOSER(d));
    gtk_widget_destroy(d);
    return path;
}

// ---------------------------------------------------------------- search ---

static gboolean find_text(App *a, const gchar *needle, gboolean forward) {
    if (!needle || !*needle) return FALSE;
    GtkTextIter cursor, match_start, match_end;
    gtk_text_buffer_get_iter_at_mark(
        a->buffer, &cursor, gtk_text_buffer_get_insert(a->buffer));
    gboolean hit = forward
        ? gtk_text_iter_forward_search(&cursor, needle,
              GTK_TEXT_SEARCH_TEXT_ONLY, &match_start, &match_end, nullptr)
        : gtk_text_iter_backward_search(&cursor, needle,
              GTK_TEXT_SEARCH_TEXT_ONLY, &match_start, &match_end, nullptr);
    if (!hit) {  // wrap around
        forward ? gtk_text_buffer_get_start_iter(a->buffer, &cursor)
                : gtk_text_buffer_get_end_iter(a->buffer, &cursor);
        hit = forward
            ? gtk_text_iter_forward_search(&cursor, needle,
                  GTK_TEXT_SEARCH_TEXT_ONLY, &match_start, &match_end,
                  nullptr)
            : gtk_text_iter_backward_search(&cursor, needle,
                  GTK_TEXT_SEARCH_TEXT_ONLY, &match_start, &match_end,
                  nullptr);
    }
    if (!hit) return FALSE;
    gtk_text_buffer_select_range(a->buffer, &match_start, &match_end);
    gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(a->view), &match_start,
                                 0.1, FALSE, 0.5, 0.5);
    return TRUE;
}

static void on_search_changed(GtkSearchEntry *e, App *a) {
    find_text(a, gtk_entry_get_text(GTK_ENTRY(e)), TRUE);
}

static void toggle_search(App *a) {
    gboolean on = !gtk_search_bar_get_search_mode(
        GTK_SEARCH_BAR(a->search_bar));
    gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(a->search_bar), on);
    if (on) {
        gtk_widget_grab_focus(a->search_entry);
        // seed with the current selection
        GtkTextIter s, e;
        if (gtk_text_buffer_get_selection_bounds(a->buffer, &s, &e)) {
            g_autofree gchar *sel =
                gtk_text_buffer_get_text(a->buffer, &s, &e, FALSE);
            if (sel && !strchr(sel, '\n') && strlen(sel) < 200)
                gtk_entry_set_text(GTK_ENTRY(a->search_entry), sel);
        }
    }
}

static gint replace_all(App *a, const gchar *old, const gchar *rep) {
    if (!old || !*old) return 0;
    GtkTextIter it, ms, me;
    gtk_text_buffer_get_start_iter(a->buffer, &it);
    gint n = 0;
    a->undo_guard = TRUE;
    while (gtk_text_iter_forward_search(&it, old,
               GTK_TEXT_SEARCH_TEXT_ONLY, &ms, &me, nullptr)) {
        gtk_text_buffer_delete(a->buffer, &ms, &me);
        gtk_text_buffer_insert(a->buffer, &ms, rep, -1);
        it = ms;
        gtk_text_iter_forward_chars(&it, g_utf8_strlen(rep, -1));
        n++;
    }
    a->undo_guard = FALSE;
    return n;
}

static void replace_dialog(App *a) {
    GtkWidget *d = gtk_dialog_new_with_buttons(
        "Replace", GTK_WINDOW(a->window), GTK_DIALOG_MODAL,
        "_Close", GTK_RESPONSE_CLOSE, nullptr);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *find_e = gtk_entry_new();
    GtkWidget *rep_e = gtk_entry_new();
    gtk_entry_set_placeholder_text(GTK_ENTRY(find_e), "Find");
    gtk_entry_set_placeholder_text(GTK_ENTRY(rep_e), "Replace with");
    gtk_box_pack_start(GTK_BOX(box), find_e, FALSE, FALSE, 6);
    gtk_box_pack_start(GTK_BOX(box), rep_e, FALSE, FALSE, 6);
    gtk_widget_show_all(d);
    gtk_dialog_add_button(GTK_DIALOG(d), "Replace _All",
                          GTK_RESPONSE_APPLY);
    gtk_dialog_add_button(GTK_DIALOG(d), "_Replace Next",
                          GTK_RESPONSE_OK);
    for (;;) {
        gint r = gtk_dialog_run(GTK_DIALOG(d));
        const gchar *old = gtk_entry_get_text(GTK_ENTRY(find_e));
        const gchar *rep = gtk_entry_get_text(GTK_ENTRY(rep_e));
        if (r == GTK_RESPONSE_APPLY) {
            replace_all(a, old, rep);
            continue;
        }
        if (r == GTK_RESPONSE_OK) {
            // replace the selected match, then jump to the next
            GtkTextIter s, e;
            if (old && *old &&
                gtk_text_buffer_get_selection_bounds(a->buffer, &s, &e)) {
                g_autofree gchar *sel =
                    gtk_text_buffer_get_text(a->buffer, &s, &e, FALSE);
                if (sel && g_strcmp0(sel, old) == 0) {
                    a->undo_guard = TRUE;
                    gtk_text_buffer_delete(a->buffer, &s, &e);
                    gtk_text_buffer_insert(a->buffer, &s, rep, -1);
                    a->undo_guard = FALSE;
                }
            }
            find_text(a, old, TRUE);
            continue;
        }
        break;
    }
    gtk_widget_destroy(d);
}

// ----------------------------------------------------------------- print ---

struct PrintCtx {
    std::string text;
    double page_h = 0;
};

static void on_print_begin(GtkPrintOperation *, GtkPrintContext *ctx,
                           PrintCtx *job) {
    PangoLayout *layout = gtk_print_context_create_pango_layout(ctx);
    pango_layout_set_width(
        layout, (int)(gtk_print_context_get_width(ctx) * PANGO_SCALE));
    pango_layout_set_text(layout, job->text.c_str(), -1);
    int h;
    pango_layout_get_pixel_size(layout, nullptr, &h);
    job->page_h = gtk_print_context_get_height(ctx);
    gint n = MAX(1, (gint)ceil(h / job->page_h));
    gtk_print_operation_set_n_pages(
        reinterpret_cast<GtkPrintOperation *>(
            g_object_get_data(G_OBJECT(ctx), "__op")), n);
    g_object_unref(layout);
}

static void on_draw_page(GtkPrintOperation *, GtkPrintContext *ctx,
                         gint page, PrintCtx *job) {
    cairo_t *cr = gtk_print_context_get_cairo_context(ctx);
    cairo_set_source_rgb(cr, 0, 0, 0);
    PangoLayout *layout = gtk_print_context_create_pango_layout(ctx);
    pango_layout_set_width(
        layout, (int)(gtk_print_context_get_width(ctx) * PANGO_SCALE));
    pango_layout_set_text(layout, job->text.c_str(), -1);
    cairo_translate(cr, 0, -page * job->page_h);
    pango_cairo_show_layout(cr, layout);
    g_object_unref(layout);
}

static void do_print(App *a) {
    GtkTextIter s, e;
    gtk_text_buffer_get_bounds(a->buffer, &s, &e);
    g_autofree gchar *text =
        gtk_text_buffer_get_text(a->buffer, &s, &e, FALSE);
    auto *job = new PrintCtx{text ? text : ""};
    GtkPrintOperation *op = gtk_print_operation_new();
    g_object_set_data_full(G_OBJECT(op), "__job", job,
                           [](gpointer p) {
                               delete static_cast<PrintCtx *>(p);
                           });
    gtk_print_operation_set_job_name(op,
        a->filename ? a->filename : "9Notepad document");
    gtk_print_operation_set_unit(op, GTK_UNIT_PIXEL);
    // begin-print needs the op for n_pages — stash it on each context
    g_signal_connect(op, "begin-print",
        G_CALLBACK(+[](GtkPrintOperation *op_, GtkPrintContext *ctx,
                       PrintCtx *job_) {
            g_object_set_data(G_OBJECT(ctx), "__op", op_);
            on_print_begin(op_, ctx, job_);
        }), job);
    g_signal_connect(op, "draw-page", G_CALLBACK(on_draw_page), job);
    gtk_print_operation_run(op, GTK_PRINT_OPERATION_ACTION_PRINT_DIALOG,
                            GTK_WINDOW(a->window), nullptr);
    g_object_unref(op);
}

static void goto_line_dialog(App *a) {
    GtkWidget *d = gtk_dialog_new_with_buttons(
        "Go to Line", GTK_WINDOW(a->window), GTK_DIALOG_MODAL,
        "_Cancel", GTK_RESPONSE_CANCEL, "_Go", GTK_RESPONSE_OK, nullptr);
    GtkWidget *box = gtk_dialog_get_content_area(GTK_DIALOG(d));
    GtkWidget *e = gtk_entry_new();
    gtk_entry_set_input_purpose(GTK_ENTRY(e), GTK_INPUT_PURPOSE_DIGITS);
    gtk_entry_set_activates_default(GTK_ENTRY(e), TRUE);
    gtk_dialog_set_default_response(GTK_DIALOG(d), GTK_RESPONSE_OK);
    gtk_box_pack_start(GTK_BOX(box), e, FALSE, FALSE, 6);
    gtk_widget_show_all(d);
    if (gtk_dialog_run(GTK_DIALOG(d)) == GTK_RESPONSE_OK) {
        gint line = atoi(gtk_entry_get_text(GTK_ENTRY(e)));
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(a->buffer, &it, line - 1);
        gtk_text_buffer_place_cursor(a->buffer, &it);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(a->view), &it,
                                     0.1, TRUE, 0.0, 0.5);
    }
    gtk_widget_destroy(d);
}

// --------------------------------------------------------------- actions ---

static void apply_font(App *a) {
    GtkCssProvider *css = gtk_css_provider_new();
    g_autofree gchar *rule = g_strdup_printf(
        "textview text { font: %dpx monospace; }",
        (int)(12 * a->zoom));
    gtk_css_provider_load_from_data(css, rule, -1, nullptr);
    gtk_style_context_add_provider(
        gtk_widget_get_style_context(a->view),
        GTK_STYLE_PROVIDER(css),
        GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);
}

static void about_dialog(App *a) {
    GtkWidget *d = gtk_message_dialog_new(
        GTK_WINDOW(a->window), GTK_DIALOG_MODAL,
        GTK_MESSAGE_INFO, GTK_BUTTONS_CLOSE,
        "9Notepad — Terminal9 text-editor pane");
    gtk_message_dialog_format_secondary_text(
        GTK_MESSAGE_DIALOG(d),
        "Terminal9 pane on top, editor below.\n"
        "Every menu item is a pane command: 9pad <command>\n"
        "Run `9pad help` in the pane for the list.");
    gtk_dialog_run(GTK_DIALOG(d));
    gtk_widget_destroy(d);
}

// Command dispatch shared by menus and the control socket. Returns a
// reply string for socket callers; menus ignore it.
static std::string dispatch(App *a, const std::string &line) {
    std::string cmd = line, arg;
    auto sp = line.find(' ');
    if (sp != std::string::npos) {
        cmd = line.substr(0, sp);
        arg = line.substr(sp + 1);
    }
    GtkClipboard *cb = gtk_clipboard_get(GDK_SELECTION_CLIPBOARD);

    if (cmd == "status") {
        g_autofree gchar *m = g_strdup_printf(
            "%s (%s%s)", a->filename ? a->filename : "untitled",
            a->dirty ? "modified" : "saved",
            a->private_mode ? ", private" : "");
        return m;
    }
    if (cmd == "path")
        return a->filename ? a->filename : "";
    if (cmd == "new")     { new_buffer(a); return "OK"; }
    if (cmd == "open") {
        if (arg.empty()) {
            gchar *p = run_open_dialog(a, FALSE);
            if (p) { load_file(a, p); g_free(p); }
        } else load_file(a, arg.c_str());
        return "OK";
    }
    if (cmd == "save") {
        if (a->filename) save_file(a, a->filename, FALSE);
        else {
            gchar *p = run_open_dialog(a, TRUE);
            if (p) { save_file(a, p, FALSE); g_free(p); }
        }
        return "OK";
    }
    if (cmd == "saveas") {
        if (!arg.empty()) save_file(a, arg.c_str(), FALSE);
        else {
            gchar *p = run_open_dialog(a, TRUE);
            if (p) { save_file(a, p, FALSE); g_free(p); }
        }
        return "OK";
    }
    if (cmd == "reload") {
        if (a->filename) load_file(a, a->filename);
        return "OK";
    }
    if (cmd == "print") { do_print(a); return "OK"; }
    if (cmd == "close") {
        if (a->host->close_window) a->host->close_window(a->window);
        return "OK";
    }
    if (cmd == "undo")  { do_undo(a); return "OK"; }
    if (cmd == "redo")  { do_redo(a); return "OK"; }
    if (cmd == "cut")   { gtk_text_buffer_cut_clipboard(a->buffer, cb, TRUE);
                          return "OK"; }
    if (cmd == "copy")  { gtk_text_buffer_copy_clipboard(a->buffer, cb);
                          return "OK"; }
    if (cmd == "paste") { gtk_text_buffer_paste_clipboard(a->buffer, cb,
                          nullptr, TRUE); return "OK"; }
    if (cmd == "selectall") {
        GtkTextIter s, e;
        gtk_text_buffer_get_bounds(a->buffer, &s, &e);
        gtk_text_buffer_select_range(a->buffer, &s, &e);
        return "OK";
    }
    if (cmd == "insert") {
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_mark(
            a->buffer, &it, gtk_text_buffer_get_insert(a->buffer));
        gtk_text_buffer_insert(a->buffer, &it, arg.c_str(), -1);
        return "OK";
    }
    if (cmd == "search") { toggle_search(a); return "OK"; }
    if (cmd == "find") {
        gtk_search_bar_set_search_mode(GTK_SEARCH_BAR(a->search_bar), TRUE);
        gtk_entry_set_text(GTK_ENTRY(a->search_entry), arg.c_str());
        return find_text(a, arg.c_str(), TRUE) ? "OK" : "not found";
    }
    if (cmd == "findnext")
        return find_text(a, gtk_entry_get_text(
            GTK_ENTRY(a->search_entry)), TRUE) ? "OK" : "not found";
    if (cmd == "findprev")
        return find_text(a, gtk_entry_get_text(
            GTK_ENTRY(a->search_entry)), FALSE) ? "OK" : "not found";
    if (cmd == "replace") {
        auto p = arg.find(' ');
        if (p == std::string::npos) return "ERR usage: replace <old> <new>";
        gint n = replace_all(a, arg.substr(0, p).c_str(),
                             arg.substr(p + 1).c_str());
        return "replaced " + std::to_string(n);
    }
    if (cmd == "goto") {
        GtkTextIter it;
        gtk_text_buffer_get_iter_at_line(a->buffer, &it, atoi(arg.c_str()) - 1);
        gtk_text_buffer_place_cursor(a->buffer, &it);
        gtk_text_view_scroll_to_iter(GTK_TEXT_VIEW(a->view), &it,
                                     0.1, TRUE, 0.0, 0.5);
        return "OK";
    }
    if (cmd == "wrap") {
        GtkWrapMode m;
        if (arg == "toggle")
            m = gtk_text_view_get_wrap_mode(GTK_TEXT_VIEW(a->view))
                    == GTK_WRAP_NONE
                ? GTK_WRAP_WORD_CHAR : GTK_WRAP_NONE;
        else
            m = (arg == "off") ? GTK_WRAP_NONE : GTK_WRAP_WORD_CHAR;
        gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(a->view), m);
        return "OK";
    }
    if (cmd == "readonly") {
        gboolean ro;
        if (arg == "toggle")
            ro = gtk_text_view_get_editable(GTK_TEXT_VIEW(a->view));
        else
            ro = arg == "on";
        gtk_text_view_set_editable(GTK_TEXT_VIEW(a->view), !ro);
        return "OK";
    }
    if (cmd == "replacedlg") { replace_dialog(a); return "OK"; }
    if (cmd == "gotodlg")    { goto_line_dialog(a); return "OK"; }
    if (cmd == "zoom") {
        if (arg == "in")  a->zoom *= 1.15;
        else if (arg == "out")   a->zoom /= 1.15;
        else a->zoom = 1.0;
        apply_font(a);
        return "OK";
    }
    if (cmd == "about") { about_dialog(a); return "OK"; }
    if (cmd == "help")
        return "new open save saveas reload print close undo redo cut copy "
               "paste selectall insert find findnext findprev replace "
               "goto wrap readonly zoom status path about";
    return "ERR unknown command (try: help)";
}

// -------------------------------------------------------- control socket ---

static gboolean on_socket_incoming(GSocketService *, GSocketConnection *conn,
                                   GObject *, App *a) {
    GInputStream *in = g_io_stream_get_input_stream(G_IO_STREAM(conn));
    GOutputStream *out = g_io_stream_get_output_stream(G_IO_STREAM(conn));
    char buf[8192];
    gssize n = g_input_stream_read(in, buf, sizeof buf - 1,
                                   a->cancellable, nullptr);
    if (n > 0) {
        buf[n] = 0;
        std::string reply = dispatch(a, g_strchomp(buf)) + "\n";
        g_output_stream_write(out, reply.data(), reply.size(),
                              a->cancellable, nullptr);
    }
    return FALSE;  // drop the connection — one command per connect
}

static void start_socket(App *a) {
    const gchar *run = g_get_user_runtime_dir();
    g_autofree gchar *dir = g_build_filename(
        run && *run ? run : "/tmp", "terminal9", nullptr);
    g_mkdir_with_parents(dir, 0700);
    a->socket_path = g_strdup_printf("%s/9notepad-%ld.sock", dir,
                                     (long)getpid());
    a->service = g_socket_service_new();
    g_autoptr(GSocketAddress) addr = G_SOCKET_ADDRESS(
        g_unix_socket_address_new(a->socket_path));
    GError *err = nullptr;
    g_socket_listener_add_address(G_SOCKET_LISTENER(a->service), addr,
        G_SOCKET_TYPE_STREAM, G_SOCKET_PROTOCOL_DEFAULT,
        nullptr, nullptr, &err);
    if (err) { g_clear_error(&err); return; }
    g_signal_connect(a->service, "incoming",
                     G_CALLBACK(on_socket_incoming), a);
    g_chmod(a->socket_path, 0600);
}

// ------------------------------------------------------------ pane spawn ---

// Same contract a regular pane gets: when the broker is installed we run
// the network launcher and hand it a lease pipe on fd 3 — the broker
// releases the pane's lease when it dies (mirrors clientweb-app.cpp).
// Fall back to a direct shell when the broker socket is absent.
static void spawn_pane(App *a) {
    gchar **envv = g_get_environ();
    if (a->socket_path)
        envv = g_environ_setenv(envv, "NOTEPAD_SOCKET",
                                a->socket_path, TRUE);
    envv = g_environ_setenv(envv, "NOTEPAD_WINDOW", "1", TRUE);
    {
        char self_id[32];
        g_snprintf(self_id, sizeof self_id, "%ld", (long)getpid());
        envv = g_environ_setenv(envv, "TERM9_OWNER", self_id, TRUE);
    }
    // Same defaults a regular pane carries (mirrors clientweb-app.cpp):
    // the handoff cgroup leaf so the gate join knows where we started,
    // the history binary that drives the encrypted-history unlock prompt,
    // and the resource root the bashrc probes.
    {
        gchar *cg = nullptr;
        if (g_file_get_contents("/proc/self/cgroup", &cg, nullptr, nullptr)
                && cg) {
            const gchar *leaf = strrchr(cg, '/');
            leaf = leaf ? leaf + 1 : cg;
            g_autofree gchar *clean = g_strchomp(g_strdup(leaf));
            if (*clean)
                envv = g_environ_setenv(envv, "TERMINAL9_PANE_HANDOFF",
                                        clean, TRUE);
            g_free(cg);
        }
    }
    {
        const gchar *hist_bin = g_environ_getenv(envv, "TERMINAL9_BIN");
        g_autofree gchar *self = g_file_read_link("/proc/self/exe", nullptr);
        g_autofree gchar *base =
            self ? g_path_get_basename(self) : nullptr;
        g_autofree gchar *local =
            g_build_filename(g_get_home_dir(), ".local/bin/terminal9",
                             nullptr);
        if (!hist_bin || !*hist_bin) {
            if (base && g_str_has_prefix(base, "terminal9"))
                hist_bin = self;
            else if (g_file_test("/usr/bin/terminal9",
                                 G_FILE_TEST_IS_EXECUTABLE))
                hist_bin = "/usr/bin/terminal9";
            else if (g_file_test(local, G_FILE_TEST_IS_EXECUTABLE))
                hist_bin = local;
        }
        if (hist_bin && *hist_bin) {
            envv = g_environ_setenv(envv, "TERMINAL9_HISTORY_BIN",
                                    hist_bin, TRUE);
            envv = g_environ_setenv(envv, "TERMINAL9_BIN",
                                    hist_bin, TRUE);
        }
    }
    envv = g_environ_setenv(envv, "TERMINAL9_NATIVE_PLUGIN_SUPPORTED",
                            "1", TRUE);
    const gchar *resource_root =
        g_environ_getenv(envv, "TERMINAL9_RESOURCE_ROOT");
    if (!resource_root &&
        g_file_test("/usr/share/terminal9/terminal9.bashrc",
                    G_FILE_TEST_EXISTS)) {
        resource_root = "/usr/share/terminal9";
        envv = g_environ_setenv(envv, "TERMINAL9_RESOURCE_ROOT",
                                resource_root, TRUE);
    }
    /* set -u scripts like 9help expand $TERMINAL9_SOURCE_ROOT unguarded —
     * the host only sets it for build-tree launches, so give installed
     * panes a harmless value (the resource root dir also carries plugins). */
    if (!g_environ_getenv(envv, "TERMINAL9_SOURCE_ROOT"))
        envv = g_environ_setenv(envv, "TERMINAL9_SOURCE_ROOT",
                                resource_root ? resource_root : "", TRUE);

    const gchar *rc = "/usr/share/terminal9/terminal9.bashrc";
    gboolean have_rc = g_file_test(rc, G_FILE_TEST_EXISTS);
    const gchar *shell = g_getenv("SHELL") ? g_getenv("SHELL") : "/bin/bash";
    const gchar *launcher = g_getenv("TERMINAL9_LAUNCHER");
    if (!launcher || !*launcher) {
        if (g_file_test("/usr/libexec/terminal9-network/launch",
                        G_FILE_TEST_IS_EXECUTABLE))
            launcher = "/usr/libexec/terminal9-network/launch";
        else if (g_file_test("/usr/lib/terminal9/launch",
                             G_FILE_TEST_IS_EXECUTABLE))
            launcher = "/usr/lib/terminal9/launch";
    }
    gboolean wrapped =
        launcher &&
        g_file_test(launcher, G_FILE_TEST_IS_REGULAR) &&
        g_file_test("/run/terminal9-network/control", G_FILE_TEST_EXISTS);

    /* A real pane also carries the resolved launchers so `terminal9 pane`
     * and ram-session commands work. */
    if (launcher)
        envv = g_environ_setenv(envv, "TERMINAL9_LAUNCHER", launcher, TRUE);
    if (!g_environ_getenv(envv, "TERMINAL9_RAM_LAUNCHER") &&
        g_file_test("/usr/libexec/terminal9-network/ram-session",
                    G_FILE_TEST_EXISTS))
        envv = g_environ_setenv(envv, "TERMINAL9_RAM_LAUNCHER",
                                "/usr/libexec/terminal9-network/ram-session",
                                TRUE);

    gchar *argv_net[8];
    gint ni = 0;
    argv_net[ni++] = const_cast<gchar *>("/usr/bin/python3");
    argv_net[ni++] = const_cast<gchar *>("-I");
    argv_net[ni++] = const_cast<gchar *>(launcher);
    argv_net[ni++] = const_cast<gchar *>(shell);
    if (have_rc) {
        argv_net[ni++] = const_cast<gchar *>("--rcfile");
        argv_net[ni++] = const_cast<gchar *>(rc);
    }
    argv_net[ni++] = const_cast<gchar *>("-i");
    argv_net[ni] = nullptr;

    gchar *argv_sh[5];
    gint si = 0;
    argv_sh[si++] = const_cast<gchar *>(shell);
    if (have_rc) {
        argv_sh[si++] = const_cast<gchar *>("--rcfile");
        argv_sh[si++] = const_cast<gchar *>(rc);
    }
    argv_sh[si++] = const_cast<gchar *>("-i");
    argv_sh[si] = nullptr;

    gchar **use_argv = argv_sh;
    int fd3_src = -1;
    int lease[2];
    if (wrapped && pipe2(lease, O_CLOEXEC) == 0) {
        int lease_child = fcntl(lease[0], F_DUPFD_CLOEXEC, 0);
        if (lease_child >= 0) {
            use_argv = argv_net;
            fd3_src = lease_child;
            int *keep = g_new(int, 2);
            keep[0] = lease[0];
            keep[1] = lease[1];
            g_signal_connect(a->vte, "destroy",
                G_CALLBACK(+[](GtkWidget *, gpointer data) {
                    int *lf = static_cast<int *>(data);
                    close(lf[0]);
                    close(lf[1]);
                    g_free(lf);
                }), keep);
        } else {
            close(lease[0]);
            close(lease[1]);
        }
    }

    if (fd3_src >= 0) {
        int fds[1] = {fd3_src};
        int map_fds[1] = {3};
        vte_terminal_spawn_with_fds_async(
            VTE_TERMINAL(a->vte), VTE_PTY_DEFAULT, g_get_home_dir(),
            use_argv, envv, fds, 1, map_fds, 1,
            G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, -1,
            nullptr, nullptr, nullptr);
    } else {
        vte_terminal_spawn_async(
            VTE_TERMINAL(a->vte), VTE_PTY_DEFAULT, g_get_home_dir(),
            use_argv, envv, G_SPAWN_DEFAULT, nullptr, nullptr, nullptr, -1,
            nullptr, nullptr, nullptr);
    }
    g_strfreev(envv);
}

// ----------------------------------------------------------------- menus ---

static void menu_cmd(GtkMenuItem *, gpointer p) {
    auto *pack = static_cast<std::pair<App *, std::string *> *>(p);
    dispatch(pack->first, *pack->second);
}

static GtkWidget *item(App *a, GtkWidget *menu, const gchar *label,
                       const gchar *cmd, const gchar *accel = nullptr) {
    GtkWidget *mi = gtk_menu_item_new_with_mnemonic(label);
    auto *pack = new std::pair<App *, std::string *>(a, new std::string(cmd));
    g_signal_connect_data(mi, "activate", G_CALLBACK(menu_cmd), pack,
        [](gpointer p, GClosure *) {
            auto *q = static_cast<std::pair<App *, std::string *> *>(p);
            delete q->second; delete q;
        }, (GConnectFlags)0);
    gtk_menu_shell_append(GTK_MENU_SHELL(menu), mi);
    if (accel && a->host->add_accelerator)
        a->host->add_accelerator(a->window, mi, accel);
    return mi;
}

// The editor's own menubar — packed inside the widget directly above the
// editor; terminal9's regular menu stays at the very top of the window.
static GtkWidget *build_menubar(App *a) {
    GtkWidget *bar = gtk_menu_bar_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(bar), "t9np");
    auto top = [a, bar](const gchar *label) {
        GtkWidget *mi = gtk_menu_item_new_with_mnemonic(label);
        GtkWidget *menu = gtk_menu_new();
        gtk_style_context_add_class(gtk_widget_get_style_context(menu),
                                    "t9np-menu");
        gtk_menu_item_set_submenu(GTK_MENU_ITEM(mi), menu);
        gtk_menu_shell_append(GTK_MENU_SHELL(bar), mi);
        return menu;
    };
    GtkWidget *file   = top("_File");
    GtkWidget *edit   = top("_Edit");
    GtkWidget *doc    = top("_Document");
    GtkWidget *search = top("_Search");
    GtkWidget *help   = top("_Help");

    item(a, file, "_New",          "new",     "<Ctrl>n");
    item(a, file, "_Open…",        "open",    "<Ctrl>o");
    item(a, file, "_Save",         "save",    "<Ctrl>s");
    item(a, file, "Save _As…",     "saveas",  "<Ctrl><Shift>s");
    item(a, file, "_Reload",       "reload");
    gtk_menu_shell_append(GTK_MENU_SHELL(file),
                          gtk_separator_menu_item_new());
    item(a, file, "_Print…",       "print",   "<Ctrl>p");
    gtk_menu_shell_append(GTK_MENU_SHELL(file),
                          gtk_separator_menu_item_new());
    item(a, file, "_Close Window", "close",   "<Ctrl>w");

    item(a, edit, "_Undo", "undo", "<Ctrl>z");
    item(a, edit, "_Redo", "redo", "<Ctrl><Shift>z");
    gtk_menu_shell_append(GTK_MENU_SHELL(edit),
                          gtk_separator_menu_item_new());
    item(a, edit, "Cu_t",        "cut",       "<Ctrl>x");
    item(a, edit, "_Copy",       "copy",      "<Ctrl>c");
    item(a, edit, "_Paste",      "paste",     "<Ctrl>v");
    gtk_menu_shell_append(GTK_MENU_SHELL(edit),
                          gtk_separator_menu_item_new());
    item(a, edit, "Select _All", "selectall", "<Ctrl>a");

    item(a, doc, "_Word Wrap",     "wrap toggle");
    item(a, doc, "_Read Only",     "readonly toggle");
    gtk_menu_shell_append(GTK_MENU_SHELL(doc),
                          gtk_separator_menu_item_new());
    item(a, doc, "Zoom _In",     "zoom in",    "<Ctrl>plus");
    item(a, doc, "Zoom _Out",    "zoom out",   "<Ctrl>minus");
    item(a, doc, "_Normal Size", "zoom reset", "<Ctrl>0");

    item(a, search, "_Find…",         "search",   "<Ctrl>f");
    item(a, search, "Find _Next",     "findnext", "F3");
    item(a, search, "Find _Previous", "findprev", "<Shift>F3");
    item(a, search, "_Replace…",      "replacedlg", "<Ctrl>h");
    item(a, search, "_Go to Line…",   "gotodlg",  "<Ctrl>l");

    item(a, help, "_About", "about", "F1");
    return bar;
}

// --------------------------------------------------------------- widget ---

static void on_buffer_changed(GtkTextBuffer *, App *a) {
    if (a->suppress_dirty) { update_status(a); return; }
    mark_dirty(a);
}

static gboolean on_window_key(GtkWidget *, GdkEventKey *e, gpointer d)
{
    App *self = static_cast<App *>(d);
    const int sc = t9_shortcut_for_event(e);
    const bool in_vte = gtk_widget_has_focus(self->vte);
    switch (sc) {
    case T9_SC_QUIT_WINDOW:
    case T9_SC_CLOSE_PANE:      // single-pane window: both close it
        if (self->host->close_window)
            self->host->close_window(self->window);
        return TRUE;
    case T9_SC_NEW_TAB:         // a "tab" here is a fresh buffer
        dispatch(self, "new");
        return TRUE;
    case T9_SC_NEW_WINDOW: {    // same env -> another notepad window
        const gchar *bin = g_getenv("TERMINAL9_BIN");
        if (!bin || !*bin || !g_file_test(bin, G_FILE_TEST_IS_EXECUTABLE))
            bin = "/usr/bin/terminal9";
        gchar *argv2[] = {const_cast<gchar *>(bin), nullptr};
        g_spawn_async(nullptr, argv2, nullptr, G_SPAWN_DEFAULT,
                      nullptr, nullptr, nullptr, nullptr);
        return TRUE;
    }
    case T9_SC_COPY:
        if (in_vte)
            vte_terminal_copy_clipboard(VTE_TERMINAL(self->vte));
        else
            dispatch(self, "copy");
        return TRUE;
    case T9_SC_PASTE:
        if (in_vte)
            vte_terminal_paste_clipboard(VTE_TERMINAL(self->vte));
        else
            dispatch(self, "paste");
        return TRUE;
    case T9_SC_FOCUS_PANES:     // Alt+arrows swap pane <-> editor
        gtk_widget_grab_focus(in_vte ? self->view : self->vte);
        return TRUE;
    case T9_SC_ZOOM_IN:
    case T9_SC_ZOOM_OUT:
    case T9_SC_ZOOM_RESET:
        if (in_vte) {
            gdouble s = vte_terminal_get_font_scale(VTE_TERMINAL(self->vte));
            if (s <= 0) s = 1.0;
            if (sc == T9_SC_ZOOM_IN) s *= 1.1;
            else if (sc == T9_SC_ZOOM_OUT) s /= 1.1;
            else s = 1.0;
            vte_terminal_set_font_scale(VTE_TERMINAL(self->vte), s);
        } else {
            dispatch(self, sc == T9_SC_ZOOM_IN ? "zoom in"
                           : sc == T9_SC_ZOOM_OUT ? "zoom out" : "zoom reset");
        }
        return TRUE;
    case T9_SC_FULLSCREEN: {
        GdkWindow *gw = gtk_widget_get_window(self->window);
        if (gw && (gdk_window_get_state(gw) & GDK_WINDOW_STATE_FULLSCREEN))
            gtk_window_unfullscreen(GTK_WINDOW(self->window));
        else
            gtk_window_fullscreen(GTK_WINDOW(self->window));
        return TRUE;
    }
    case T9_SC_ROLLUP:          // collapse to just the window chrome
        if (self->paned)
            gtk_widget_set_visible(self->paned,
                !gtk_widget_get_visible(self->paned));
        return TRUE;
    default:
        return FALSE;           // splits/prefs/select/close-* n/a
    }
}

static GtkWidget *create_widget(const Terminal9NativeHostV1 *host,
                                GtkWidget *window,
                                const gchar *initial_target,
                                gboolean private_mode,
                                gpointer *instance_data,
                                GError **) {
    App *a = new App();
    g_app = a;
    *instance_data = a;
    a->host = host;
    a->window = window;
    a->private_mode = private_mode;
    a->cancellable = g_cancellable_new();
    a->zoom = 1.0;

    GtkWidget *paned = gtk_paned_new(GTK_ORIENTATION_VERTICAL);
    a->paned = paned;
    gtk_style_context_add_class(gtk_widget_get_style_context(paned),
                                "t9np");

    // top: the terminal9 pane
    a->vte = vte_terminal_new();
    set_vte_palette(a);
    install_theme(a);
    gtk_paned_pack1(GTK_PANED(paned), a->vte, TRUE, FALSE);
    // Pane shell `exit` ends the window — same contract clientweb has
    // (close_tab -> destroy the owner window for the last tab).
    g_signal_connect(a->vte, "child-exited",
        G_CALLBACK(+[](VteTerminal *, gint, gpointer d) {
            App *self = static_cast<App *>(d);
            if (self->host->close_window)
                self->host->close_window(self->window);
        }), a);

    // Terminal9 window keys — the host skips its own handler on
    // TERMINAL9_WINDOW_PLUGIN windows, so this window dispatches the same
    // (rebindable) set itself; user overrides in shortcuts.conf apply.
    // Connect on our own root widget (clientweb pattern): the handler sits
    // in the child->toplevel propagation path. Also connect directly on the
    // VTE — its class handler consumes accelerator-looking keys (returns
    // TRUE) before they can bubble up, so the widget-level hook must run
    // first (key-press-event is RUN_LAST: instance handlers precede the
    // class default). Returning TRUE on a matched key stops it reaching
    // the pty.
    g_signal_connect(paned, "key-press-event",
                     G_CALLBACK(on_window_key), a);
    g_signal_connect(a->vte, "key-press-event",
                     G_CALLBACK(on_window_key), a);

    // bottom: editor menubar + search bar + editor + status
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);

    GtkWidget *menubar = build_menubar(a);
    gtk_box_pack_start(GTK_BOX(box), menubar, FALSE, FALSE, 0);

    a->search_bar = gtk_search_bar_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(a->search_bar),
                                "t9np");
    a->search_entry = gtk_search_entry_new();
    g_signal_connect(a->search_entry, "search-changed",
                     G_CALLBACK(on_search_changed), a);
    g_signal_connect(a->search_entry, "next-match",
        G_CALLBACK(+[](GtkEntry *e, App *a) {
            find_text(a, gtk_entry_get_text(e), TRUE); }), a);
    g_signal_connect(a->search_entry, "previous-match",
        G_CALLBACK(+[](GtkEntry *e, App *a) {
            find_text(a, gtk_entry_get_text(e), FALSE); }), a);
    g_signal_connect(a->search_entry, "stop-search",
        G_CALLBACK(+[](GtkEntry *, App *a) {
            gtk_search_bar_set_search_mode(
                GTK_SEARCH_BAR(a->search_bar), FALSE);
            gtk_widget_grab_focus(a->view); }), a);
    gtk_container_add(GTK_CONTAINER(a->search_bar), a->search_entry);
    gtk_search_bar_connect_entry(GTK_SEARCH_BAR(a->search_bar),
                                 GTK_ENTRY(a->search_entry));
    gtk_box_pack_start(GTK_BOX(box), a->search_bar, FALSE, FALSE, 0);

    GtkWidget *scroll = gtk_scrolled_window_new(nullptr, nullptr);
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),
        GTK_POLICY_AUTOMATIC, GTK_POLICY_AUTOMATIC);
    a->view = gtk_text_view_new();
    gtk_style_context_add_class(gtk_widget_get_style_context(a->view),
                                "t9np");
    gtk_style_context_add_class(gtk_widget_get_style_context(scroll),
                                "t9np");
    a->buffer = gtk_text_view_get_buffer(GTK_TEXT_VIEW(a->view));
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(a->view),
                              GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(a->view), TRUE);
    gtk_container_add(GTK_CONTAINER(scroll), a->view);
    gtk_box_pack_start(GTK_BOX(box), scroll, TRUE, TRUE, 0);

    a->status = gtk_label_new("");
    gtk_style_context_add_class(gtk_widget_get_style_context(a->status),
                                "t9np");
    gtk_label_set_xalign(GTK_LABEL(a->status), 0.0);
    gtk_widget_set_margin_start(a->status, 6);
    gtk_box_pack_end(GTK_BOX(box), a->status, FALSE, FALSE, 0);

    gtk_paned_pack2(GTK_PANED(paned), box, TRUE, FALSE);
    gtk_paned_set_position(GTK_PANED(paned), 300);

    g_signal_connect(a->buffer, "insert-text",
                     G_CALLBACK(on_insert_text), a);
    g_signal_connect(a->buffer, "delete-range",
                     G_CALLBACK(on_delete_range), a);
    g_signal_connect(a->buffer, "changed",
                     G_CALLBACK(on_buffer_changed), a);
    g_signal_connect_swapped(a->buffer, "mark-set",
        G_CALLBACK(update_status), a);

    start_socket(a);
    spawn_pane(a);

    if (initial_target && *initial_target) {
        g_autofree gchar *abs =
            g_path_is_absolute(initial_target)
                ? g_strdup(initial_target)
                : g_build_filename(g_get_current_dir(),
                                   initial_target, nullptr);
        if (g_file_test(abs, G_FILE_TEST_EXISTS))
            load_file(a, abs);
        else {
            g_free(a->filename);
            a->filename = g_strdup(abs);  // new file at that path
        }
    }
    update_title(a);
    update_status(a);
    gtk_widget_show_all(paned);
    return paned;
}

static void destroy_widget(GtkWidget *, gpointer instance_data) {
    App *a = static_cast<App *>(instance_data);
    if (!a) return;
    // autosave an unnamed dirty buffer into the plugin data dir
    if (a->dirty && !a->filename && !a->private_mode &&
        a->host->get_plugin_data_dir) {
        g_autofree gchar *dir =
            a->host->get_plugin_data_dir("9notepad");
        g_mkdir_with_parents(dir, 0700);
        g_autofree gchar *p = g_build_filename(dir, "scratch.txt", nullptr);
        save_file(a, p, TRUE);
    }
    if (a->cancellable) {
        g_cancellable_cancel(a->cancellable);
        g_object_unref(a->cancellable);
    }
    if (a->service) {
        g_socket_service_stop(a->service);
        g_socket_listener_close(G_SOCKET_LISTENER(a->service));
        g_object_unref(a->service);
    }
    if (a->socket_path) {
        g_unlink(a->socket_path);
        g_free(a->socket_path);
    }
    g_free(a->filename);
    if (g_app == a) g_app = nullptr;
    delete a;
}

const Terminal9NativePluginV1 g_plugin = {
    TERMINAL9_NATIVE_PLUGIN_ABI_VERSION,
    sizeof(Terminal9NativePluginV1),
    "9notepad",
    "9Notepad",
    create_widget,
    destroy_widget,
};

}  // namespace

extern "C" const Terminal9NativePluginV1 *
terminal9_native_plugin_init_v1(const Terminal9NativeHostV1 *) {
    return &g_plugin;
}
