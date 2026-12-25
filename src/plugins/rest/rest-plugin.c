/*
   The REST client of the editor: the plugin.

   Copyright (C) 2026
   Ilia Maslakov <il.smind@gmail.com>

   Written by:
   Ilia Maslakov <il.smind@gmail.com>, 2026

   This file is part of bluerig.

   bluerig is free software: you can redistribute it
   and/or modify it under the terms of the GNU General Public License as
   published by the Free Software Foundation, either version 3 of the License,
   or (at your option) any later version.

   bluerig is distributed in the hope that it will be useful,
   but WITHOUT ANY WARRANTY; without even the implied warranty of
   MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
   GNU General Public License for more details.

   You should have received a copy of the GNU General Public License
   along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/** \file
 *  \brief Source: the plugin of the REST client
 *
 *  A module the editor loads from its directory of plugins.  It makes the windows of the REST
 *  client: the request where the windows of the files are (rest-window.c) and the collections
 *  in the column at the right (a tree).  The response is the script's, in windows of the
 *  viewer in the row at the bottom.
 *  The menu Window opens them, brings them to the front, or closes them; bluerig -R opens them
 *  when it starts.  What a request is, how it is sent and where it is kept is the script rest's:
 *  the plugin shows what the script gives it and tells the script what the user does.
 *
 *  The service "rest-ui", a{sv}:
 *
 *    open          make the windows, or show them; the script hears "open" with the directory.
 *                  dir: the directory of the collections, else that of bluerig -R or the
 *                  current one; request false: the collections and the response without the
 *                  window of the request, for a file of GraphQL edited in the editor.
 *                  -> graphql: the editor was started by bluerig -L
 *    redraw        the screen drawn now, not at the next key: what a script has changed from a
 *                  signal is seen
 *    mark_lines    path, first, last: the lines of the operation of GraphQL of the cursor marked in
 *                  the gutter of the file, those marked before not; first 0: none, but the
 *                  gutter is there
 *    select_row    id: the cursor of the collections on that row, marked as the one shown
 *    set_schema    rows, a list of { id, parent, label, info, kind, icon, deprecated }; title:
 *                  the tree Schema of a server of GraphQL; what is open stays open
 *    schema_type   id: the cursor of the tree Schema on that type, its fields shown; jump: asked
 *                  by the user, from a field of that type too
 *    schema_unmark no field of the tree Schema marked any more
 *    show_schema   the window Schema in the column at the right, under the collections, in front
 *    variables     operation, text: the window of the variables of an operation of GraphQL, in
 *                  the row at the bottom; its text, when it is another.  show: made when it is
 *                  not there, else nothing is; front: in front, with the focus
 *    variables_offer  items, a list of { label, insert, detail, ask }: what may be written at
 *                  the cursor of the window of the variables, as a list there; one with ask is
 *                  not put in, the script hears "variables_ask" with it
 *    variables_complete  as Ctrl-Space in the window of the variables
 *    set_tree      rows, a list of { id, parent, label, method, in_file, open }; title.  A row
 *                  open is opened, whether it was before or not.  A row in_file
 *                  is of a file the editor edits, a definition of GraphQL: Enter on it is "file",
 *                  the window of the request stays where it is
 *    set_request   the request, as rest_window_set_request () takes it; params, headers and form
 *                  lists of { on, name, value }; unsaved: its file has it otherwise
 *    leave         -> answer: another request is about to be shown.  "clean", nothing to save; else
 *                  the user is asked: "save", to be done by the script, "discard", "cancel"
 *    modified      -> modified: whether the request has changes not in its file
 *    get_request   -> the request of the window, its pairs a(bss)
 *    set_body      window, name, text: the window of the viewer of the body of the response,
 *                  and the body; F4 there opens the text in a file of that name in the editor.
 *                  events: the same for the window of a subscription, beside that of the body;
 *                  F5 there is "disconnect", F8 "clear_events"
 *    busy          busy: a request sent, its response not come yet (TRUE), or come (FALSE); Send
 *                  is blocked meanwhile and a wheel turns on the frame of the request
 *    focused       -> focused: whether a window of the client has the focus
 *    copy          text: into the clipboard
 *    clipboard     -> text of the clipboard, empty when it is none or not UTF-8
 *    show_file     path, line, column: a line of a file in its window, the cursor on the column
 *                  (bytes into the line, from 1) when it is given
 *
 *  Signal "event", what and the rest by what: open (dir), close, send (request),
 *  save (request), env, tree (id), new (id), delete (id), file (id), curl (text: a command
 *  of curl pasted in the URL), graphql_window (id: collections, variables or schema, chosen
 *  in the menu Window and not open).
 *
 *  F4 in a field of several lines of the request puts its text in a file of a directory of its
 *  own and opens that file in the editor: the field is read only while the file is open, and
 *  takes the text again each time the file is saved.
 */

#include <config.h>

#include <errno.h>
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#include <glib/gstdio.h>  // g_mkdir ()

#include "lib/global.h"
#include "lib/event.h"
#include "lib/skin.h"
#include "lib/strutil.h"
#include "lib/tty/tty.h"
#include "lib/tty/key.h"  // add_select_channel ()
#include "lib/widget.h"
#include "lib/editor-plugin.h"
#include "lib/plugin-service.h"
#include "lib/mctree/mctree-model.h"
#include "lib/mctree/mctree-view.h"

#include "src/editor/editwidget.h"
#include "src/editor/editdock.h"
#include "src/editor/edittree.h"

#include "rest-window.h"
#include "rest-vars.h"

/*** global variables ****************************************************************************/

/*** file scope macro definitions ****************************************************************/

#define REST_SERVICE "rest-ui"

/* The width of the column of the collections, percent of the screen */
#define REST_TREE_SIZE 25

/*** file scope type declarations ****************************************************************/

/* A row of the collections: a file, a folder or a request (it has a method) */
typedef struct
{
    char *id;
    char *method;
    gboolean in_file;  // a definition of GraphQL, edited in its file
} rest_node_t;

/* A row of the tree Schema: what it is, and whether it is deprecated */
typedef struct
{
    char *id;
    char *kind;  // group, root, type, field, input, value, member, directive
    char *icon;  // the name of its mark in the skin; NULL for none
    gboolean deprecated;
    gboolean marked;  // a field, by Space: Enter, F2 and F3 take those marked
} rest_schema_node_t;

/* A field in the editor: its file, the field */
typedef struct
{
    char *path;
    int area;  // index of the field in the window of the request; -1: a text to be read
    gboolean attached;
} rest_edit_t;

/* A text F4 opens in the editor from its window of the viewer */
typedef struct
{
    const void *window;  // compared, never used
    char *name;
    char *text;
} rest_text_t;

typedef struct
{
    mc_editor_host_t *host;
    rest_window_t *request;  // NULL when it is not open
    edit_tree_t *tree;
    mctree_model_t *model;  // of the collections, the plugin's
    char *tree_title;
    GVariant *pending;   // a request given before the window is there
    char *tmp_dir;       // of the files of the fields in the editor, made the first time
    GPtrArray *edits;    // rest_edit_t
    rest_text_t body;    // of the response
    rest_text_t events;  // of a subscription of GraphQL
    guint body_seq;      // of the last text given: its file in the editor is its own
    guint edit_seq;
    // the wheel of a request that goes: a thread writes a tick to a pipe the loop of the editor
    // reads
    GThread *ticker;
    gint ticker_stop;
    int tick_pipe[2];
    char *shown_id;  // of the request in the window of the request: the cursor of the tree on it
    edit_tree_t *schema_tree;      // the window Schema; NULL when it is not open
    rest_vars_t *vars;             // the window of the variables; NULL when it is not open
    mctree_model_t *schema_model;  // its rows, kept when it is closed
    char *schema_title;
    gboolean graphql_kinds;        // the windows of GraphQL are in the menu Window
    mctree_node_t *schema_opened;  // the type opened for the cursor of the file, closed after it
    char *dir;                     // of the collections, given by open; NULL: that of bluerig -R
    int op_mark;      // the kind of mark of the lines of an operation of GraphQL; -1: none
    char *marked;     // the file with those marks
    gboolean gutter;  // asked for, for the marks to come
} rest_t;

/* The mark of the lines of the operation of GraphQL of the cursor: a bar in the gutter, U+2503 in
   a terminal of UTF-8 */
static const mc_ep_marker_kind_t rest_op_mark = {
    "rest.operation", "operation-char", "\xe2\x94\x83", "|", "operation", NULL, NULL, 1,
    "brightblue"
};

/*** forward declarations (file scope functions) *************************************************/

const mc_editor_plugin_t *mc_editor_plugin_register (void);
static void rest_tree_follow (rest_t *r);
static void rest_open (rest_t *r);

/*** file scope variables ************************************************************************/

/* --------------------------------------------------------------------------------------------- */
/*** file scope functions ************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* What changed from a signal of another plugin, not from a key: on the screen now, not at the
   next key */
static void
rest_redraw (rest_t *r)
{
    if (r->host->redraw != NULL)
        r->host->redraw (r->host);
    tty_refresh ();
}

/* --------------------------------------------------------------------------------------------- */

/* A tick: the wheel a step on */
static int
rest_tick_ready (int fd, void *data)
{
    rest_t *r = (rest_t *) data;
    char buf[64];

    while (read (fd, buf, sizeof (buf)) > 0)
        ;
    if (r->request != NULL && r->request->busy)
    {
        rest_window_tick (r->request);
        tty_refresh ();
    }
    return 0;
}

/* --------------------------------------------------------------------------------------------- */

/* An eighth of a second, written to the pipe; a full pipe has a tick waiting already */
static gpointer
rest_ticker (gpointer data)
{
    rest_t *r = (rest_t *) data;

    while (g_atomic_int_get (&r->ticker_stop) == 0)
    {
        ssize_t written;

        g_usleep (G_USEC_PER_SEC / 8);
        written = write (r->tick_pipe[1], "t", 1);
        (void) written;
    }
    return NULL;
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_ticker_start (rest_t *r)
{
    int i;

    if (r->ticker != NULL || pipe (r->tick_pipe) != 0)
        return;
    for (i = 0; i < 2; i++)
    {
        (void) fcntl (r->tick_pipe[i], F_SETFL, fcntl (r->tick_pipe[i], F_GETFL) | O_NONBLOCK);
        (void) fcntl (r->tick_pipe[i], F_SETFD, FD_CLOEXEC);
    }
    add_select_channel (r->tick_pipe[0], rest_tick_ready, r);
    g_atomic_int_set (&r->ticker_stop, 0);
    r->ticker = g_thread_new ("rest-ticker", rest_ticker, r);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_ticker_stop (rest_t *r)
{
    int i;

    if (r->ticker == NULL)
        return;
    g_atomic_int_set (&r->ticker_stop, 1);
    g_thread_join (r->ticker);
    r->ticker = NULL;
    delete_select_channel (r->tick_pipe[0]);
    for (i = 0; i < 2; i++)
    {
        close (r->tick_pipe[i]);
        r->tick_pipe[i] = -1;
    }
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_answer_empty (void)
{
    return g_variant_new_array (G_VARIANT_TYPE ("{sv}"), NULL, 0);
}

/* --------------------------------------------------------------------------------------------- */

/* Tell the script: "event", what, an id, a request */
static void
rest_emit (rest_t *r, const char *what, const char *id, GVariant *request)
{
    GVariantDict dict;

    g_variant_dict_init (&dict, NULL);
    g_variant_dict_insert (&dict, "what", "s", what);
    if (id != NULL)
        g_variant_dict_insert (&dict, "id", "s", id);
    if (request != NULL)
        g_variant_dict_insert_value (&dict, "request", request);
    r->host->service_emit (r->host, REST_SERVICE, "event", g_variant_dict_end (&dict));
}

/* --------------------------------------------------------------------------------------------- */

static char *
rest_dup_string (GVariant *dict, const char *key)
{
    const char *s = NULL;

    return g_variant_lookup (dict, key, "&s", &s) ? g_strdup (s) : NULL;
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_unbox (GVariant *v)
{
    return g_variant_is_of_type (v, G_VARIANT_TYPE_VARIANT) ? g_variant_get_variant (v)
                                                            : g_variant_ref (v);
}

/* --------------------------------------------------------------------------------------------- */

/* A pair as Lua gives it: { on, name, value }, or a list { on, name, value } */
static void
rest_add_pair (GVariantBuilder *b, GVariant *item)
{
    gboolean on = TRUE;
    const char *name = NULL, *value = NULL;

    if (g_variant_is_of_type (item, G_VARIANT_TYPE_VARDICT))
    {
        (void) g_variant_lookup (item, "on", "b", &on);
        (void) g_variant_lookup (item, "name", "&s", &name);
        (void) g_variant_lookup (item, "value", "&s", &value);
    }
    else if (g_variant_is_of_type (item, G_VARIANT_TYPE ("(bss)")))
        g_variant_get (item, "(b&s&s)", &on, &name, &value);
    else if (g_variant_is_container (item) && g_variant_n_children (item) >= 3)
    {
        GVariant *v[3];
        int i;

        for (i = 0; i < 3; i++)
        {
            GVariant *c = g_variant_get_child_value (item, (gsize) i);

            v[i] = rest_unbox (c);
            g_variant_unref (c);
        }
        if (g_variant_is_of_type (v[0], G_VARIANT_TYPE_BOOLEAN))
            on = g_variant_get_boolean (v[0]);
        if (g_variant_is_of_type (v[1], G_VARIANT_TYPE_STRING))
            name = g_variant_get_string (v[1], NULL);
        if (g_variant_is_of_type (v[2], G_VARIANT_TYPE_STRING))
            value = g_variant_get_string (v[2], NULL);
        g_variant_builder_add (b, "(bss)", on, name != NULL ? name : "",
                               value != NULL ? value : "");
        for (i = 0; i < 3; i++)
            g_variant_unref (v[i]);
        return;
    }
    if (name != NULL)
        g_variant_builder_add (b, "(bss)", on, name, value != NULL ? value : "");
}

/* --------------------------------------------------------------------------------------------- */

/* A list of pairs as the window takes it, a(bss), from what the script gives */
static GVariant *
rest_pairs_variant (GVariant *list)
{
    GVariantBuilder b;
    GVariantIter iter;
    GVariant *item;

    g_variant_builder_init (&b, G_VARIANT_TYPE ("a(bss)"));
    // an empty table of Lua comes as a{sv}
    if (list != NULL && g_variant_is_container (list)
        && !g_variant_is_of_type (list, G_VARIANT_TYPE_VARDICT))
    {
        g_variant_iter_init (&iter, list);
        while ((item = g_variant_iter_next_value (&iter)) != NULL)
        {
            GVariant *d = rest_unbox (item);

            rest_add_pair (&b, d);
            g_variant_unref (d);
            g_variant_unref (item);
        }
    }
    return g_variant_builder_end (&b);
}

/* --------------------------------------------------------------------------------------------- */

/* The request as the script gives it, its pairs as the window takes them */
static GVariant *
rest_request_variant (GVariant *args)
{
    GVariantDict dict;
    GVariantIter iter;
    const char *key;
    GVariant *value;

    g_variant_dict_init (&dict, NULL);
    g_variant_iter_init (&iter, args);
    while (g_variant_iter_next (&iter, "{&sv}", &key, &value))
    {
        if (strcmp (key, "params") == 0 || strcmp (key, "headers") == 0
            || strcmp (key, "form") == 0)
            g_variant_dict_insert_value (&dict, key, rest_pairs_variant (value));
        else
            g_variant_dict_insert_value (&dict, key, value);
        g_variant_unref (value);
    }
    return g_variant_ref_sink (g_variant_dict_end (&dict));
}

/* --------------------------------------------------------------------------------------------- */

static int
rest_method_color (const char *method)
{
    const char *fg = "white";

    if (method == NULL)
        return EDITOR_NORMAL_COLOR;
    // the operations and the fragments of GraphQL, by their first letters
    if (strcmp (method, "GET") == 0 || strcmp (method, "Q") == 0)
        fg = "brightgreen";
    else if (strcmp (method, "M") == 0)
        fg = "yellow";
    else if (strcmp (method, "S") == 0)
        fg = "brightmagenta";
    else if (strcmp (method, "F") == 0)
        fg = "lightgray";
    else if (strcmp (method, "POST") == 0)
        fg = "yellow";
    else if (strcmp (method, "PUT") == 0)
        fg = "brightcyan";
    else if (strcmp (method, "PATCH") == 0)
        fg = "brightmagenta";
    else if (strcmp (method, "DELETE") == 0)
        fg = "brightred";
    return mc_skin_color_on ("editor", "_default_", fg);
}

/* --------------------------------------------------------------------------------------------- */
/* The fields in the editor */
/* --------------------------------------------------------------------------------------------- */

static void
rest_edit_free (gpointer data)
{
    rest_edit_t *e = (rest_edit_t *) data;

    (void) unlink (e->path);
    {
        char *dir = g_path_get_dirname (e->path);

        (void) rmdir (dir);
        g_free (dir);
    }
    g_free (e->path);
    g_free (e);
}

/* --------------------------------------------------------------------------------------------- */

static rest_edit_t *
rest_edit_find (const rest_t *r, const char *path, guint *index)
{
    char *canon;
    rest_edit_t *found = NULL;
    guint i;

    if (path == NULL)
        return NULL;
    canon = g_canonicalize_filename (path, NULL);
    for (i = 0; found == NULL && i < r->edits->len; i++)
    {
        rest_edit_t *e = (rest_edit_t *) g_ptr_array_index (r->edits, i);

        if (strcmp (e->path, canon) == 0)
        {
            found = e;
            if (index != NULL)
                *index = i;
        }
    }
    g_free (canon);
    return found;
}

/* --------------------------------------------------------------------------------------------- */

/* A text in a file of the directory of the plugin, opened in the editor */
static void
rest_edit_open (rest_t *r, int area, const char *name, const char *text)
{
    rest_edit_t *e;
    char *path;
    GError *error = NULL;

    if (r->tmp_dir == NULL)
        r->tmp_dir = g_dir_make_tmp ("bluerig-rest-XXXXXX", &error);
    if (r->tmp_dir == NULL)
    {
        r->host->message (r->host, D_ERROR, _ ("REST client"), error->message);
        g_error_free (error);
        return;
    }
    if (area >= 0)
    {
        char *dir;
        guint i;

        for (i = 0; i < r->edits->len; i++)
        {
            e = g_ptr_array_index (r->edits, i);
            if (e->attached && e->area == area)
            {
                (void) r->host->open_file (r->host, e->path);
                return;
            }
        }
        dir = g_strdup_printf ("%s/field-%u", r->tmp_dir, ++r->edit_seq);
        (void) g_mkdir (dir, 0700);
        path = g_build_filename (dir, name, (char *) NULL);
        g_free (dir);
    }
    else
    {
        /* a response in a directory of its own: the window of the one before, open in the
           editor, keeps it, the editor would not read its file again */
        char *dir = g_strdup_printf ("%s/%u", r->tmp_dir, r->body_seq);

        (void) g_mkdir (dir, 0700);
        path = g_build_filename (dir, name, (char *) NULL);
        g_free (dir);
    }
    e = rest_edit_find (r, path, NULL);
    // open already: its window to the front, the text there kept
    if (e == NULL || area < 0)
    {
        if (!g_file_set_contents (path, text != NULL ? text : "", -1, &error))
        {
            r->host->message (r->host, D_ERROR, _ ("REST client"), error->message);
            g_error_free (error);
            if (area >= 0)
            {
                char *dir = g_path_get_dirname (path);

                (void) rmdir (dir);
                g_free (dir);
            }
            g_free (path);
            return;
        }
        if (e == NULL)
        {
            e = g_new0 (rest_edit_t, 1);
            e->path = g_strdup (path);
            e->area = area;
            e->attached = area >= 0;
            g_ptr_array_add (r->edits, e);
        }
    }
    if (area >= 0 && r->request != NULL)
        rest_window_lock_area (r->request, area, TRUE);
    if (!r->host->open_file (r->host, path) && area >= 0)
    {
        if (r->request != NULL)
            rest_window_lock_area (r->request, area, FALSE);
        g_ptr_array_remove (r->edits, e);
    }
    g_free (path);
}

/* --------------------------------------------------------------------------------------------- */

/* The file of a field saved in the editor: the field takes its text */
static void
rest_edit_saved (rest_t *r, const char *path)
{
    rest_edit_t *e = rest_edit_find (r, path, NULL);
    WTextArea *area;
    char *text = NULL;

    if (e == NULL || !e->attached || r->request == NULL)
        return;
    area = rest_window_area (r->request, e->area);
    if (area == NULL || !g_file_get_contents (e->path, &text, NULL, NULL))
        return;
    textarea_set_text (area, text);
    g_free (text);
    widget_draw (WIDGET (area));
    rest_window_update_modified (r->request);
}

/* --------------------------------------------------------------------------------------------- */
/* The windows */
/* --------------------------------------------------------------------------------------------- */

static void
rest_request_event (rest_window_t *rw, rest_event_t event, WTextArea *area, void *data)
{
    rest_t *r = (rest_t *) data;

    switch (event)
    {
    case REST_EVENT_SEND:
        rest_emit (r, "send", rw->id, rest_window_get_request (rw));
        break;
    case REST_EVENT_SAVE:
        rest_emit (r, "save", rw->id, rest_window_get_request (rw));
        break;
    case REST_EVENT_ENV:
        rest_emit (r, "env", NULL, NULL);
        break;
    case REST_EVENT_CURL:
    {
        GVariantDict dict;

        g_variant_dict_init (&dict, NULL);
        g_variant_dict_insert (&dict, "what", "s", "curl");
        g_variant_dict_insert (&dict, "text", "s", rw->pasted);
        r->host->service_emit (r->host, REST_SERVICE, "event", g_variant_dict_end (&dict));
        break;
    }
    case REST_EVENT_EDIT:
    {
        const int i = rest_window_area_index (rw, area);

        if (i >= 0)
        {
            char *text = textarea_get_text (area);

            rest_edit_open (r, i, rest_window_area_file (rw, i), text);
            g_free (text);
        }
        break;
    }
    default:
        break;
    }
}

/* --------------------------------------------------------------------------------------------- */

/* What to do with the changes of the request in the window: "clean" when it has none, else "save",
   "discard" or "cancel", as the user says */
static const char *
rest_ask_unsaved (rest_window_t *rw)
{
    char *text;
    int answer;

    if (rw == NULL || !rest_window_modified (rw))
        return "clean";
    text = g_strdup_printf (_ ("The request \"%s\" was changed.\nSave it?"),
                            rw->title != NULL ? rw->title : _ ("REST request"));
    answer =
        query_dialog (_ ("REST client"), text, D_NORMAL, 3, _ ("&Yes"), _ ("&No"), _ ("&Cancel"));
    g_free (text);
    return answer == 0 ? "save" : answer == 1 ? "discard" : "cancel";
}

/* --------------------------------------------------------------------------------------------- */

/* Whether the window of the request may go: its changes saved, or not wanted */
static gboolean
rest_request_leave (rest_window_t *rw, void *data)
{
    const char *answer = rest_ask_unsaved (rw);

    if (strcmp (answer, "save") != 0)
        return strcmp (answer, "cancel") != 0;
    // the script saves it, and shows it saved
    rest_emit ((rest_t *) data, "save", rw->id, rest_window_get_request (rw));
    return !rest_window_modified (rw);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_request_destroyed (rest_window_t *rw, void *data)
{
    rest_t *r = (rest_t *) data;

    if (r->request == rw)
    {
        guint i;

        for (i = 0; i < r->edits->len; i++)
        {
            rest_edit_t *e = g_ptr_array_index (r->edits, i);

            e->attached = FALSE;
        }
        r->request = NULL;
    }
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_node_free (gpointer data)
{
    rest_node_t *n = (rest_node_t *) data;

    g_free (n->id);
    g_free (n->method);
    g_free (n);
}

/* --------------------------------------------------------------------------------------------- */

/* A request: its method, then its name */
static void
rest_tree_row (edit_tree_t *tree, const mctree_node_t *node, GString *name, GString *info)
{
    const rest_node_t *n = (const rest_node_t *) node->data;

    (void) tree;
    (void) info;
    if (n != NULL && n->method != NULL)
        g_string_append_printf (name, "%-6s %s", n->method, node->key);
    else
        g_string_append (name, node->key);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_tree_colors (edit_tree_t *tree, const mctree_node_t *node, int *name, int *info)
{
    const rest_node_t *n = (const rest_node_t *) node->data;

    (void) tree;
    (void) info;
    if (n != NULL && n->method != NULL)
        *name = rest_method_color (n->method);
}

/* --------------------------------------------------------------------------------------------- */

/* Enter on a request: the script shows it in the window of the request */
static gboolean
rest_tree_activate (edit_tree_t *tree, mctree_node_t *node)
{
    rest_t *r = (rest_t *) tree->data;
    const rest_node_t *n = (const rest_node_t *) node->data;

    if (n == NULL || (n->method == NULL && !n->in_file))
        return FALSE;  // a file or a folder opens and closes
    if (n->in_file)
    {
        rest_emit (r, "file", n->id, NULL);
        return TRUE;
    }
    // the collections without the window of the request, opened for a file of GraphQL: the
    // window comes, then the request chosen goes into it
    if (r->request == NULL)
        rest_open (r);
    rest_emit (r, "tree", n->id, NULL);
    if (r->request != NULL)
        r->host->window_show (r->host, r->request);
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

/* Whether the cursor of the collections is on a file of GraphQL or on what is in it */
static gboolean
rest_tree_is_graphql (const rest_t *r)
{
    const mctree_node_t *node = mctree_view_current_node (r->tree->view);

    // the row of the file: under the root, which is not seen
    while (node != NULL && node->parent != NULL && node->parent->parent != NULL)
        node = node->parent;
    return node != NULL && node->key != NULL
        && (g_str_has_suffix (node->key, ".graphql") || g_str_has_suffix (node->key, ".gql"));
}

/* --------------------------------------------------------------------------------------------- */

static gboolean
rest_tree_key (edit_tree_t *tree, mctree_node_t *node, int key)
{
    rest_t *r = (rest_t *) tree->data;
    const rest_node_t *n = node != NULL ? (const rest_node_t *) node->data : NULL;

    switch (key)
    {
    case KEY_F (1):
        if (rest_tree_is_graphql (r))
            rest_graphql_help ();
        else
            rest_help ();
        return TRUE;
    case KEY_F (3):
    case KEY_IC:
        rest_emit (r, "new", n != NULL ? n->id : "", NULL);
        return TRUE;
    case KEY_F (4):
        if (n != NULL)
            rest_emit (r, "file", n->id, NULL);
        return TRUE;
    case KEY_F (6):
        rest_emit (r, "env", NULL, NULL);
        return TRUE;
    case KEY_F (7):
        rest_emit (r, "new_collection", NULL, NULL);
        return TRUE;
    case KEY_F (8):
    case KEY_DC:
        if (n != NULL && n->method != NULL)
            rest_emit (r, "delete", n->id, NULL);
        return TRUE;
    default:
        return FALSE;
    }
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_tree_buttonbar (edit_tree_t *tree, WButtonBar *bb)
{
    (void) tree;
    buttonbar_set_label (bb, 3, _ ("New"), NULL, NULL);
    buttonbar_set_label (bb, 4, _ ("Edit"), NULL, NULL);
    buttonbar_set_label (bb, 6, _ ("Env"), NULL, NULL);
    buttonbar_set_label (bb, 7, _ ("NewCol"), NULL, NULL);
    buttonbar_set_label (bb, 8, _ ("Delete"), NULL, NULL);
}

/* --------------------------------------------------------------------------------------------- */

/* The request in the window of the request is marked by a dot, wherever the cursor of the tree
   is: not by ">", which is the mark of a node that opens */
static const char *
rest_tree_leaf_mark (edit_tree_t *tree, const mctree_node_t *node)
{
    const rest_t *r = (const rest_t *) tree->data;
    const rest_node_t *n = (const rest_node_t *) node->data;

    if (n == NULL || r->shown_id == NULL || strcmp (n->id, r->shown_id) != 0)
        return NULL;
    // the bullet, U+2022, in a terminal of UTF-8
    return str_isutf8 (str_detect_termencoding ()) ? "\xe2\x80\xa2 " : "* ";
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_tree_closed (edit_tree_t *tree)
{
    rest_t *r = (rest_t *) tree->data;

    r->tree = NULL;
}

/* --------------------------------------------------------------------------------------------- */

static const edit_tree_ops_t rest_tree_ops = {
    .row = rest_tree_row,
    .leaf_mark = rest_tree_leaf_mark,
    .colors = rest_tree_colors,
    .activate = rest_tree_activate,
    .key = rest_tree_key,
    .buttonbar = rest_tree_buttonbar,
    .closed = rest_tree_closed,
};

/* --------------------------------------------------------------------------------------------- */

/* The directory of bluerig -L, NULL without it */
static const char *
rest_graphql_dir (const rest_t *r)
{
    return r->host->startup_option != NULL ? r->host->startup_option (r->host, "graphql") : NULL;
}

/* --------------------------------------------------------------------------------------------- */

/* Whether @dir is in the directory of bluerig -L, or is it */
static gboolean
rest_in_graphql_dir (const rest_t *r, const char *dir)
{
    const char *top = rest_graphql_dir (r);
    const size_t len = top != NULL ? strlen (top) : 0;

    return top != NULL && strncmp (dir, top, len) == 0
        && (dir[len] == '\0' || dir[len] == '/' || (len != 0 && top[len - 1] == '/'));
}

/* --------------------------------------------------------------------------------------------- */

/* The directory of the requests: that of bluerig -R, else the current one */
static char *
rest_dir (const rest_t *r)
{
    const char *dir = r->dir;

    if (dir == NULL && r->host->startup_option != NULL)
        dir = r->host->startup_option (r->host, "rest");

    return dir != NULL ? g_strdup (dir) : g_get_current_dir ();
}

/* --------------------------------------------------------------------------------------------- */

/* The windows, made the first time: the request where the files are (@with_request), the
   collections at the right; the script told */
static void
rest_open_windows (rest_t *r, gboolean with_request)
{
    mc_editor_host_t *host = r->host;
    gboolean made = FALSE;
    WRect area;
    // without the window of the request the file stays in front, with the focus
    void *front = with_request || host->window_current == NULL ? NULL : host->window_current (host);

    host->window_area (host, &area);
    if (r->request == NULL && with_request)
    {
        r->request = rest_window_new (&area);
        r->request->event = rest_request_event;
        r->request->leave = rest_request_leave;
        r->request->destroyed = rest_request_destroyed;
        r->request->data = r;
        host->window_add (host, r->request);
        if (r->pending != NULL)
        {
            rest_window_set_request (r->request, r->pending);
            g_variant_unref (r->pending);
            r->pending = NULL;
        }
        made = TRUE;
    }
    if (r->tree == NULL && host->window_dock_right != NULL)
    {
        r->tree = edit_tree_new (r->tree_title != NULL ? r->tree_title : _ ("Collections"),
                                 &rest_tree_ops, r);
        // the request in the window of the request is seen in the tree, the tree with the
        // focus or not
        r->tree->show_unfocused_cursor = TRUE;
        if (r->model != NULL)
            mctree_view_set_model (r->tree->view, r->model);
        rest_tree_follow (r);
        host->window_add (host, r->tree);
        host->window_dock_right (host, r->tree,
                                 CLAMP (area.cols * REST_TREE_SIZE / 100, 24, area.cols / 2));
        // the collections alone are made: the script is told as for the window of the request
        if (r->request == NULL)
            made = TRUE;
    }
    if (front != NULL)
        host->window_show (host, front);
    else if (r->request != NULL)
        host->window_show (host, r->request);
    // the URL first, once the window is on the screen and its group can give the focus
    if (made && r->request != NULL && with_request)
        widget_select (WIDGET (r->request->url));
    if (made)
    {
        char *dir = rest_dir (r);
        GVariantDict dict;

        g_variant_dict_init (&dict, NULL);
        g_variant_dict_insert (&dict, "what", "s", "open");
        g_variant_dict_insert (&dict, "dir", "s", dir);
        host->service_emit (host, REST_SERVICE, "event", g_variant_dict_end (&dict));
        g_free (dir);
    }
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_open (rest_t *r)
{
    rest_open_windows (r, TRUE);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_close (rest_t *r)
{
    mc_editor_host_t *host = r->host;

    if (r->request != NULL)
    {
        if (!rest_request_leave (r->request, r))
            return;
        r->request->leave = NULL;  // asked already
    }
    // the windows of the response are the script's
    rest_emit (r, "close", NULL, NULL);
    if (r->tree != NULL)
        (void) host->window_close (host, r->tree);
    if (r->schema_tree != NULL)
        (void) host->window_close (host, r->schema_tree);
    if (r->vars != NULL)
        (void) host->window_close (host, r->vars);
    if (r->request != NULL)
        (void) host->window_close (host, r->request);
}

/* --------------------------------------------------------------------------------------------- */

static mc_ep_window_state_t
rest_request_state (void *data)
{
    rest_t *r = (rest_t *) data;

    if (r->request == NULL)
        return MC_EP_WINDOW_CLOSED;
    return r->host->window_current (r->host) == (void *) r->request ? MC_EP_WINDOW_FOCUSED
                                                                    : MC_EP_WINDOW_OPEN;
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_request_show (void *data)
{
    rest_open ((rest_t *) data);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_request_close (void *data)
{
    rest_close ((rest_t *) data);
}

/* --------------------------------------------------------------------------------------------- */

static void *
rest_request_window (void *data)
{
    return ((rest_t *) data)->request;
}

/* --------------------------------------------------------------------------------------------- */

static const mc_ep_window_kind_t rest_request_kind = {
    .name = "rest.request",
    .label = N_ ("R&EST request"),
    .state = rest_request_state,
    .show = rest_request_show,
    .close = rest_request_close,
    .window = rest_request_window,
};

/* --------------------------------------------------------------------------------------------- */
/* The windows of GraphQL in the menu Window, from the first file of it on: the script opens them,
   it knows the file */
static mc_ep_window_state_t
rest_window_state (const rest_t *r, const void *window)
{
    if (window == NULL)
        return MC_EP_WINDOW_CLOSED;
    return r->host->window_current (r->host) == window ? MC_EP_WINDOW_FOCUSED : MC_EP_WINDOW_OPEN;
}

/* --------------------------------------------------------------------------------------------- */

/* The windows by the name the script has for them */
static void *
rest_window_of (const rest_t *r, const char *name)
{
    if (strcmp (name, "collections") == 0)
        return r->tree;
    return strcmp (name, "variables") == 0 ? (void *) r->vars : (void *) r->schema_tree;
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_window_show (rest_t *r, const char *name)
{
    if (rest_window_of (r, name) == NULL)
        rest_emit (r, "graphql_window", name, NULL);
    // it has not come: told why, or the schema is asked for first
    if (rest_window_of (r, name) != NULL)
        r->host->window_show (r->host, rest_window_of (r, name));
}

/* --------------------------------------------------------------------------------------------- */

#define REST_WINDOW_KIND(id, name_, label_)                                                        \
    static mc_ep_window_state_t rest_##id##_state (void *data)                                     \
    {                                                                                              \
        return rest_window_state ((rest_t *) data, rest_window_of ((rest_t *) data, name_));       \
    }                                                                                              \
    static void rest_##id##_show (void *data) { rest_window_show ((rest_t *) data, name_); }       \
    static void rest_##id##_close (void *data)                                                     \
    {                                                                                              \
        rest_t *r = (rest_t *) data;                                                               \
                                                                                                   \
        (void) r->host->window_close (r->host, rest_window_of (r, name_));                         \
    }                                                                                              \
    static void *rest_##id##_window (void *data)                                                   \
    {                                                                                              \
        return rest_window_of ((rest_t *) data, name_);                                            \
    }                                                                                              \
    static const mc_ep_window_kind_t rest_##id##_kind = {                                          \
        .name = "rest." name_,                                                                     \
        .label = label_,                                                                           \
        .state = rest_##id##_state,                                                                \
        .show = rest_##id##_show,                                                                  \
        .close = rest_##id##_close,                                                                \
        .window = rest_##id##_window,                                                              \
    };

REST_WINDOW_KIND (collections, "collections", N_ ("C&ollections"))
REST_WINDOW_KIND (variables, "variables", N_ ("Var&iables"))
REST_WINDOW_KIND (schema, "schema", N_ ("Sche&ma"))

/* --------------------------------------------------------------------------------------------- */

static void
rest_graphql_kinds (rest_t *r)
{
    if (r->graphql_kinds)
        return;
    r->graphql_kinds = TRUE;
    r->host->window_kind (r->host, &rest_collections_kind, r);
    r->host->window_kind (r->host, &rest_variables_kind, r);
    r->host->window_kind (r->host, &rest_schema_kind, r);
}

/* --------------------------------------------------------------------------------------------- */
/* The service */
/* --------------------------------------------------------------------------------------------- */

/* The cursor of the collections on the request shown, the tree with the focus or not, and the
   mark of the request shown moved there; a new request has none */
static void
rest_tree_follow (rest_t *r)
{
    guint i;

    if (r->tree == NULL || r->model == NULL)
        return;
    for (i = 0; r->shown_id != NULL && i < r->model->nodes->len; i++)
    {
        mctree_node_t *n = g_ptr_array_index (r->model->nodes, i);

        if (n->data != NULL && strcmp (((const rest_node_t *) n->data)->id, r->shown_id) == 0)
        {
            mctree_view_goto_node (r->tree->view, n);
            break;
        }
    }
    if (widget_get_state (WIDGET (r->tree), WST_VISIBLE))
        widget_draw (WIDGET (r->tree));
}

/* --------------------------------------------------------------------------------------------- */
/* The tree Schema */
/* --------------------------------------------------------------------------------------------- */

static void
rest_schema_node_free (gpointer data)
{
    rest_schema_node_t *n = (rest_schema_node_t *) data;

    g_free (n->id);
    g_free (n->kind);
    g_free (n->icon);
    g_free (n);
}

/* --------------------------------------------------------------------------------------------- */

/* The mark of a row by the section [graphql] of the skin, as the tree of the databases has those of
   [query]: "call-char", and its color "call"; empty when the skin has none */
static char *
rest_schema_glyph (const rest_schema_node_t *n)
{
    char *key, *glyph;

    if (n == NULL || n->icon == NULL)
        return g_strdup ("");
    key = g_strconcat (n->icon, "-char", (char *) NULL);
    glyph = mc_skin_get ("graphql", key, "");
    g_free (key);
    return glyph;
}

/* --------------------------------------------------------------------------------------------- */

/* A field marked has a star in place of its mark */
static void
rest_schema_icon (edit_tree_t *tree, const mctree_node_t *node, GString *icon, int *color)
{
    const rest_schema_node_t *n = (const rest_schema_node_t *) node->data;
    char *glyph, *fg;

    (void) tree;
    if (n == NULL)
        return;
    if (n->marked)
    {
        g_string_append_c (icon, '*');
        *color = mc_skin_color_on ("editor", "_default_", "yellow");
        return;
    }
    glyph = rest_schema_glyph (n);
    g_string_append (icon, glyph);
    g_free (glyph);
    fg = n->icon != NULL ? mc_skin_get ("graphql", n->icon, "") : NULL;
    if (fg != NULL && *fg != '\0')
        *color = mc_skin_color_on ("editor", "_default_", fg);
    g_free (fg);
}

/* --------------------------------------------------------------------------------------------- */

/* With no mark in the skin, a field with arguments tells of them after its name */
static void
rest_schema_row (edit_tree_t *tree, const mctree_node_t *node, GString *name, GString *info)
{
    const rest_schema_node_t *n = (const rest_schema_node_t *) node->data;

    (void) tree;
    g_string_append (name, node->key != NULL ? node->key : "");
    if (node->value != NULL)
        g_string_append (info, node->value);
    if (n != NULL && g_strcmp0 (n->icon, "call") == 0)
    {
        char *glyph = rest_schema_glyph (n);

        if (*glyph == '\0')
            g_string_append (name, "()");
        g_free (glyph);
    }
}

/* --------------------------------------------------------------------------------------------- */

/* The fields marked not marked any more, but those of @type; NULL: none stays */
static void
rest_schema_unmark (rest_t *r, const mctree_node_t *type)
{
    guint i;

    if (r->schema_model == NULL)
        return;
    for (i = 0; i < r->schema_model->nodes->len; i++)
    {
        const mctree_node_t *node = g_ptr_array_index (r->schema_model->nodes, i);

        if (node->data != NULL && (type == NULL || node->parent != type))
            ((rest_schema_node_t *) node->data)->marked = FALSE;
    }
}

/* --------------------------------------------------------------------------------------------- */

/* Tell the script of a key on the row @id, with the fields marked, in their order */
static void
rest_schema_emit (rest_t *r, const char *what, const char *id)
{
    GVariantDict dict;
    GVariantBuilder marked;
    guint i;

    g_variant_builder_init (&marked, G_VARIANT_TYPE_STRING_ARRAY);
    for (i = 0; i < r->schema_model->nodes->len; i++)
    {
        const mctree_node_t *node = g_ptr_array_index (r->schema_model->nodes, i);
        const rest_schema_node_t *n = (const rest_schema_node_t *) node->data;

        if (n != NULL && n->marked)
            g_variant_builder_add (&marked, "s", n->id);
    }
    g_variant_dict_init (&dict, NULL);
    g_variant_dict_insert (&dict, "what", "s", what);
    g_variant_dict_insert (&dict, "id", "s", id);
    g_variant_dict_insert_value (&dict, "marked", g_variant_builder_end (&marked));
    r->host->service_emit (r->host, REST_SERVICE, "event", g_variant_dict_end (&dict));
}

/* --------------------------------------------------------------------------------------------- */

static gboolean
rest_schema_any_marked (const rest_t *r)
{
    guint i;

    for (i = 0; i < r->schema_model->nodes->len; i++)
    {
        const mctree_node_t *node = g_ptr_array_index (r->schema_model->nodes, i);

        if (node->data != NULL && ((const rest_schema_node_t *) node->data)->marked)
            return TRUE;
    }
    return FALSE;
}

/* --------------------------------------------------------------------------------------------- */

/* The cursor of the tree on the type @id, that of the selection the cursor of the file is in, and
   its fields shown; on a field of it already, it stays.  The type opened before for the same is
   closed */
static void
rest_schema_follow (rest_t *r, const char *id, gboolean jump)
{
    mctree_node_t *type = NULL;
    const mctree_node_t *n;
    guint i;

    if (r->schema_tree == NULL || r->schema_model == NULL)
        return;
    for (i = 0; i < r->schema_model->nodes->len && type == NULL; i++)
    {
        mctree_node_t *node = g_ptr_array_index (r->schema_model->nodes, i);

        if (node->data != NULL && strcmp (((const rest_schema_node_t *) node->data)->id, id) == 0)
            type = node;
    }
    if (type == NULL)
        return;
    for (n = edit_tree_current (r->schema_tree); n != NULL && !jump; n = n->parent)
        if (n == type)
            return;
    // gone there by the user: what is open stays, to go back to
    if (jump)
        r->schema_opened = NULL;
    if (r->schema_opened != NULL && r->schema_opened != type)
    {
        r->schema_opened->expanded = FALSE;
        r->schema_opened = NULL;
    }
    if (!type->expanded)
    {
        type->expanded = TRUE;
        if (!jump)
            r->schema_opened = type;
    }
    mctree_view_goto_node (r->schema_tree->view, type);
    // the type at the top, its fields under it
    r->schema_tree->view->top =
        CLAMP ((int) mctree_view_row_count (r->schema_tree->view) - r->schema_tree->view->page_rows,
               0, r->schema_tree->view->cursor);
    if (widget_get_state (WIDGET (r->schema_tree), WST_VISIBLE))
        widget_draw (WIDGET (r->schema_tree));
}

/* --------------------------------------------------------------------------------------------- */

/* The names of the types and of the root types stand out, the deprecated are gray; the type of a
   field, at the right, in the color of types */
static void
rest_schema_colors (edit_tree_t *tree, const mctree_node_t *node, int *name, int *info)
{
    const rest_schema_node_t *n = (const rest_schema_node_t *) node->data;

    (void) tree;
    if (n == NULL)
        return;
    if (n->deprecated)
        *name = mc_skin_color_on ("editor", "_default_", "gray");
    else if (strcmp (n->kind, "root") == 0 || strcmp (n->kind, "group") == 0)
        *name = mc_skin_color_on ("editor", "_default_", "white");
    if (strcmp (n->kind, "link") == 0)
        *name = mc_skin_color_on ("editor", "_default_", "brightcyan");
    if (strcmp (n->kind, "field") == 0 || strcmp (n->kind, "input") == 0
        || strcmp (n->kind, "arg") == 0)
        *info = mc_skin_color_on ("editor", "_default_", "brightcyan");
}

/* --------------------------------------------------------------------------------------------- */

/* Enter with fields marked: the script puts those into the query; else on a field, that field; on
   a type, its fields; on another row, it opens and closes, as the arrows do */
static gboolean
rest_schema_activate (edit_tree_t *tree, mctree_node_t *node)
{
    rest_t *r = (rest_t *) tree->data;
    const rest_schema_node_t *n = (const rest_schema_node_t *) node->data;

    if (n == NULL)
        return FALSE;
    if (rest_schema_any_marked (r))
        rest_schema_emit (r, "schema_type", n->id);
    else if (strcmp (n->kind, "field") == 0)
        rest_emit (r, "schema_insert", n->id, NULL);
    else if (strcmp (n->kind, "type") == 0 || strcmp (n->kind, "root") == 0)
        rest_schema_emit (r, "schema_type", n->id);
    else if (strcmp (n->kind, "arg") == 0 || strcmp (n->kind, "link") == 0)
        rest_emit (r, "schema_goto", n->id, NULL);
    else
        return FALSE;
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

static gboolean
rest_schema_key (edit_tree_t *tree, mctree_node_t *node, int key)
{
    rest_t *r = (rest_t *) tree->data;
    const rest_schema_node_t *n = node != NULL ? (const rest_schema_node_t *) node->data : NULL;

    switch (key)
    {
    case KEY_F (1):
        rest_graphql_help ();
        return TRUE;
    case KEY_F (2):
        if (n != NULL)
            rest_schema_emit (r, "schema_fragment", n->id);
        return TRUE;
    case KEY_F (3):
        if (n != NULL)
            rest_schema_emit (r, "schema_query", n->id);
        return TRUE;
    case ' ':
    case KEY_IC:
        // a field marked or not, the cursor down; those marked are of one type
        if (n == NULL)
            return TRUE;
        if (strcmp (n->kind, "arg") == 0)
        {
            const char *dot = strrchr (n->id, '.');

            message (D_NORMAL, _ ("Schema"),
                     _ ("%s is an argument, not a field.\n"
                        "The fields to mark are in the type the field gives:\n"
                        "Enter on the row with the arrow goes there."),
                     dot != NULL ? dot + 1 : node->key);
            return TRUE;
        }
        // its fields are what is to be marked
        if (strcmp (n->kind, "link") == 0)
        {
            rest_emit (r, "schema_goto", n->id, NULL);
            return TRUE;
        }
        if (strcmp (n->kind, "field") != 0)
            return TRUE;
        rest_schema_unmark (r, node->parent);
        ((rest_schema_node_t *) node->data)->marked = !n->marked;
        mctree_view_move (tree->view, 1);
        widget_draw (WIDGET (tree));
        return TRUE;
    case KEY_F (4):
        if (n != NULL)
            rest_emit (r, "schema_sdl", n->id, NULL);
        return TRUE;
    case KEY_F (5):
        rest_emit (r, "schema_refresh", NULL, NULL);
        return TRUE;
    case KEY_F (7):
    {
        char *text = input_dialog (_ ("Find"), _ ("The name of a type or a field:"), "rest-schema",
                                   "", INPUT_COMPLETE_NONE);

        if (text != NULL && *text != '\0' && !mctree_view_search_model (tree->view, text))
            message (D_NORMAL, _ ("Find"), _ ("No %s in the schema"), text);
        g_free (text);
        widget_draw (WIDGET (tree));
        return TRUE;
    }
    default:
        return FALSE;
    }
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_schema_buttonbar (edit_tree_t *tree, WButtonBar *bb)
{
    (void) tree;
    buttonbar_set_label (bb, 2, _ ("Fragment"), NULL, NULL);
    buttonbar_set_label (bb, 3, _ ("Query"), NULL, NULL);
    buttonbar_set_label (bb, 4, _ ("SDL"), NULL, NULL);
    buttonbar_set_label (bb, 5, _ ("Refresh"), NULL, NULL);
    buttonbar_set_label (bb, 7, _ ("Find"), NULL, NULL);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_schema_closed (edit_tree_t *tree)
{
    rest_t *r = (rest_t *) tree->data;

    r->schema_tree = NULL;
}

/* --------------------------------------------------------------------------------------------- */

static const edit_tree_ops_t rest_schema_ops = {
    .row = rest_schema_row,
    .icon = rest_schema_icon,
    .colors = rest_schema_colors,
    .activate = rest_schema_activate,
    .key = rest_schema_key,
    .buttonbar = rest_schema_buttonbar,
    .closed = rest_schema_closed,
};

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_set_schema (rest_t *r, GVariant *args)
{
    GVariant *rows = g_variant_lookup_value (args, "rows", NULL);
    GHashTable *by_id = g_hash_table_new (g_str_hash, g_str_equal);
    GHashTable *open = NULL;
    char *title = rest_dup_string (args, "title");
    guint i;

    // what was open stays open; the roots are open the first time
    if (r->schema_model != NULL)
    {
        open = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
        for (i = 0; i < r->schema_model->nodes->len; i++)
        {
            const mctree_node_t *n = g_ptr_array_index (r->schema_model->nodes, i);

            if (n->expanded && n->data != NULL)
                g_hash_table_add (open, g_strdup (((const rest_schema_node_t *) n->data)->id));
        }
    }
    if (r->schema_tree != NULL)
        mctree_view_set_model (r->schema_tree->view, NULL);
    if (r->schema_model != NULL)
        mctree_model_free (r->schema_model);
    r->schema_opened = NULL;
    r->schema_model = mctree_model_new (G_MAXSIZE);
    (void) mctree_model_add_node (r->schema_model, NULL, MCTREE_NODE_ROOT, "", NULL);
    r->schema_model->root->expanded = TRUE;

    if (rows != NULL && g_variant_is_container (rows)
        && !g_variant_is_of_type (rows, G_VARIANT_TYPE_VARDICT))
    {
        GVariantIter iter;
        GVariant *item;

        g_variant_iter_init (&iter, rows);
        while ((item = g_variant_iter_next_value (&iter)) != NULL)
        {
            GVariant *d = rest_unbox (item);

            if (g_variant_is_of_type (d, G_VARIANT_TYPE_VARDICT))
            {
                char *id = rest_dup_string (d, "id");
                char *parent = rest_dup_string (d, "parent");
                char *label = rest_dup_string (d, "label");
                char *info = rest_dup_string (d, "info");
                char *kind = rest_dup_string (d, "kind");
                gboolean deprecated = FALSE;

                (void) g_variant_lookup (d, "deprecated", "b", &deprecated);
                if (id != NULL && label != NULL)
                {
                    mctree_node_t *p = parent != NULL && *parent != '\0'
                        ? g_hash_table_lookup (by_id, parent)
                        : NULL;
                    mctree_node_t *node = mctree_model_add_node (
                        r->schema_model, p != NULL ? p : r->schema_model->root, MCTREE_NODE_OBJECT,
                        label, info != NULL && *info != '\0' ? info : NULL);
                    rest_schema_node_t *n = g_new0 (rest_schema_node_t, 1);

                    n->id = g_strdup (id);
                    n->kind = g_strdup (kind != NULL ? kind : "");
                    n->icon = rest_dup_string (d, "icon");
                    n->deprecated = deprecated;
                    mctree_node_set_data (node, n, rest_schema_node_free);
                    node->expanded = open != NULL ? g_hash_table_contains (open, id)
                                                  : g_strcmp0 (kind, "root") == 0;
                    g_hash_table_insert (by_id, n->id, node);
                }
                g_free (id);
                g_free (parent);
                g_free (label);
                g_free (info);
                g_free (kind);
            }
            g_variant_unref (d);
            g_variant_unref (item);
        }
    }
    if (rows != NULL)
        g_variant_unref (rows);
    g_hash_table_destroy (by_id);
    if (open != NULL)
        g_hash_table_destroy (open);
    if (title != NULL)
    {
        g_free (r->schema_title);
        r->schema_title = title;
    }
    if (r->schema_tree != NULL)
    {
        edit_tree_set_model (r->schema_tree, r->schema_model);
        if (r->schema_title != NULL)
            edit_tree_set_title (r->schema_tree, r->schema_title);
        edit_tree_rebuild (r->schema_tree);
    }
    return rest_answer_empty ();
}

/* --------------------------------------------------------------------------------------------- */

/* The window of the variables tells the script: what, the text and, to complete, the offset */
static void
rest_vars_emit (rest_t *r, const char *what, const char *text, gsize offset)
{
    GVariantDict dict;

    g_variant_dict_init (&dict, NULL);
    g_variant_dict_insert (&dict, "what", "s", what);
    if (text != NULL)
        g_variant_dict_insert (&dict, "text", "s", text);
    g_variant_dict_insert (&dict, "offset", "x", (gint64) offset);
    r->host->service_emit (r->host, REST_SERVICE, "event", g_variant_dict_end (&dict));
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_vars_changed (rest_vars_t *vars, const char *text, void *data)
{
    (void) vars;
    rest_vars_emit ((rest_t *) data, "variables_changed", text, 0);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_vars_complete (rest_vars_t *vars, const char *text, gsize offset, gboolean asked, void *data)
{
    (void) vars;
    // by a character typed, what stands in the way of typing on is not offered
    rest_vars_emit ((rest_t *) data, asked ? "variables_asked" : "variables_complete", text,
                    offset);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_vars_ask_server (rest_vars_t *vars, const char *ask, void *data)
{
    (void) vars;
    rest_vars_emit ((rest_t *) data, "variables_ask", ask, 0);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_vars_run (rest_vars_t *vars, void *data)
{
    (void) vars;
    rest_vars_emit ((rest_t *) data, "variables_run", NULL, 0);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_vars_destroyed (rest_vars_t *vars, void *data)
{
    rest_t *r = (rest_t *) data;

    (void) vars;
    r->vars = NULL;
}

/* --------------------------------------------------------------------------------------------- */

/* The window of the variables, made the first time in the row at the bottom; its title and text */
static GVariant *
rest_show_vars (rest_t *r, GVariant *args)
{
    mc_editor_host_t *host = r->host;
    const char *operation = NULL, *text = NULL;
    gboolean show = FALSE, front_too = FALSE;

    rest_graphql_kinds (r);
    (void) g_variant_lookup (args, "front", "b", &front_too);
    (void) g_variant_lookup (args, "operation", "&s", &operation);
    (void) g_variant_lookup (args, "text", "&s", &text);
    (void) g_variant_lookup (args, "show", "b", &show);
    // closed by the user, it does not come back with the next operation
    if (r->vars == NULL && show && host->window_dock_bottom != NULL)
    {
        WRect area;
        void *front = host->window_current != NULL ? host->window_current (host) : NULL;

        host->window_area (host, &area);
        area.lines = CLAMP (area.lines * 25 / 100, 5, 12);
        r->vars = rest_vars_new (&area);
        r->vars->changed = rest_vars_changed;
        r->vars->complete = rest_vars_complete;
        r->vars->ask = rest_vars_ask_server;
        r->vars->run = rest_vars_run;
        r->vars->destroyed = rest_vars_destroyed;
        r->vars->data = r;
        host->window_add (host, r->vars);
        host->window_dock_bottom (host, r->vars, area.lines);
        {
            GPtrArray *first = g_ptr_array_new ();

            // what is sent before what comes: the first of the tabs there
            g_ptr_array_add (first, r->vars);
            edit_dock_order (EDIT_DOCK_BOTTOM, first);
            g_ptr_array_free (first, TRUE);
            edit_dock_arrange (DIALOG (host->host_data));
        }
        // the file stays in front, with the focus
        if (front != NULL)
            host->window_show (host, front);
    }
    if (r->vars != NULL)
    {
        rest_vars_set (r->vars, operation, text != NULL ? text : "");
        if (front_too)
            host->window_show (host, r->vars);
    }
    return rest_answer_empty ();
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_vars_offers (rest_t *r, GVariant *args)
{
    GVariant *items = g_variant_lookup_value (args, "items", NULL);
    GArray *offers = g_array_new (FALSE, TRUE, sizeof (rest_vars_offer_t));
    guint i;

    if (items != NULL && g_variant_is_container (items)
        && !g_variant_is_of_type (items, G_VARIANT_TYPE_VARDICT))
    {
        GVariantIter iter;
        GVariant *item;

        g_variant_iter_init (&iter, items);
        while ((item = g_variant_iter_next_value (&iter)) != NULL)
        {
            GVariant *d = rest_unbox (item);
            rest_vars_offer_t o = { NULL, NULL, NULL, NULL };

            if (g_variant_is_of_type (d, G_VARIANT_TYPE_VARDICT))
            {
                o.label = rest_dup_string (d, "label");
                o.insert = rest_dup_string (d, "insert");
                o.detail = rest_dup_string (d, "detail");
                o.ask = rest_dup_string (d, "ask");
            }
            if (o.label != NULL)
                g_array_append_val (offers, o);
            else
            {
                g_free (o.insert);
                g_free (o.detail);
                g_free (o.ask);
            }
            g_variant_unref (d);
            g_variant_unref (item);
        }
    }
    if (items != NULL)
        g_variant_unref (items);
    if (r->vars != NULL)
        rest_vars_offer (r->vars, (rest_vars_offer_t *) (void *) offers->data, offers->len);
    for (i = 0; i < offers->len; i++)
    {
        rest_vars_offer_t *o = &g_array_index (offers, rest_vars_offer_t, i);

        g_free (o->label);
        g_free (o->insert);
        g_free (o->detail);
        g_free (o->ask);
    }
    g_array_free (offers, TRUE);
    return rest_answer_empty ();
}

/* --------------------------------------------------------------------------------------------- */

/* The window Schema, made the first time, under the collections in the column at the right */
static void
rest_show_schema (rest_t *r)
{
    mc_editor_host_t *host = r->host;

    if (r->schema_tree == NULL && host->window_dock_right != NULL)
    {
        WRect area;

        host->window_area (host, &area);
        r->schema_tree = edit_tree_new (r->schema_title != NULL ? r->schema_title : _ ("Schema"),
                                        &rest_schema_ops, r);
        // where the cursor of the file is, seen from the file
        r->schema_tree->show_unfocused_cursor = TRUE;
        if (r->schema_model != NULL)
        {
            edit_tree_set_model (r->schema_tree, r->schema_model);
            edit_tree_rebuild (r->schema_tree);
        }
        host->window_add (host, r->schema_tree);
        host->window_dock_right (host, r->schema_tree,
                                 CLAMP (area.cols * REST_TREE_SIZE / 100, 24, area.cols / 2));
    }
    if (r->schema_tree != NULL)
        host->window_show (host, r->schema_tree);
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_set_request (rest_t *r, GVariant *args)
{
    GVariant *request = rest_request_variant (args);
    char *id = rest_dup_string (request, "id");

    // The displayed fields are replaced. Existing editor windows keep their own text.
    {
        guint i;

        for (i = 0; i < r->edits->len; i++)
        {
            rest_edit_t *e = g_ptr_array_index (r->edits, i);

            if (e->attached)
            {
                if (r->request != NULL)
                    rest_window_lock_area (r->request, e->area, FALSE);
                e->attached = FALSE;
            }
        }
    }
    g_free (r->shown_id);
    r->shown_id = id;
    rest_tree_follow (r);

    if (r->request != NULL)
    {
        rest_window_set_request (r->request, request);
        g_variant_unref (request);
    }
    else
    {
        if (r->pending != NULL)
            g_variant_unref (r->pending);
        r->pending = request;
    }
    return rest_answer_empty ();
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_get_request (rest_t *r)
{
    GVariantDict dict;

    if (r->request != NULL)
        return rest_window_get_request (r->request);
    g_variant_dict_init (&dict, NULL);
    return g_variant_dict_end (&dict);
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_set_tree (rest_t *r, GVariant *args)
{
    GVariant *rows = g_variant_lookup_value (args, "rows", NULL);
    GHashTable *by_id = g_hash_table_new (g_str_hash, g_str_equal);
    GHashTable *open = NULL;
    GVariantIter iter;
    GVariant *item;
    char *title = rest_dup_string (args, "title");

    // what was open stays open
    if (r->model != NULL)
    {
        guint i;

        open = g_hash_table_new_full (g_str_hash, g_str_equal, g_free, NULL);
        for (i = 0; i < r->model->nodes->len; i++)
        {
            const mctree_node_t *n = g_ptr_array_index (r->model->nodes, i);

            if (n->expanded && n->data != NULL)
                g_hash_table_add (open, g_strdup (((const rest_node_t *) n->data)->id));
        }
    }
    if (r->tree != NULL)
        mctree_view_set_model (r->tree->view, NULL);
    if (r->model != NULL)
        mctree_model_free (r->model);
    r->model = mctree_model_new (G_MAXSIZE);
    (void) mctree_model_add_node (r->model, NULL, MCTREE_NODE_ROOT, "", NULL);

    if (rows != NULL && g_variant_is_container (rows)
        && !g_variant_is_of_type (rows, G_VARIANT_TYPE_VARDICT))
    {
        g_variant_iter_init (&iter, rows);
        while ((item = g_variant_iter_next_value (&iter)) != NULL)
        {
            GVariant *d = rest_unbox (item);
            char *id = NULL, *parent = NULL, *label = NULL, *method = NULL;
            gboolean in_file = FALSE;
            gboolean opened = FALSE;

            if (g_variant_is_of_type (d, G_VARIANT_TYPE_VARDICT))
            {
                id = rest_dup_string (d, "id");
                parent = rest_dup_string (d, "parent");
                label = rest_dup_string (d, "label");
                method = rest_dup_string (d, "method");
                (void) g_variant_lookup (d, "in_file", "b", &in_file);
                (void) g_variant_lookup (d, "open", "b", &opened);
            }
            if (id != NULL && label != NULL)
            {
                mctree_node_t *p =
                    parent != NULL && *parent != '\0' ? g_hash_table_lookup (by_id, parent) : NULL;
                mctree_node_t *node = mctree_model_add_node (
                    r->model, p != NULL ? p : r->model->root,
                    (method != NULL && *method != '\0') || in_file ? MCTREE_NODE_SCALAR
                                                                   : MCTREE_NODE_OBJECT,
                    label, NULL);
                rest_node_t *n = g_new0 (rest_node_t, 1);

                n->id = g_strdup (id);
                n->method = method != NULL && *method != '\0' ? g_strdup (method) : NULL;
                n->in_file = in_file;
                mctree_node_set_data (node, n, rest_node_free);
                node->expanded = opened || open == NULL || g_hash_table_contains (open, id);
                g_hash_table_insert (by_id, n->id, node);
            }
            g_free (id);
            g_free (parent);
            g_free (label);
            g_free (method);
            g_variant_unref (d);
            g_variant_unref (item);
        }
    }
    if (rows != NULL)
        g_variant_unref (rows);
    g_hash_table_destroy (by_id);
    if (open != NULL)
        g_hash_table_destroy (open);
    r->model->root->expanded = TRUE;

    if (title != NULL)
    {
        g_free (r->tree_title);
        r->tree_title = title;
    }
    if (r->tree != NULL)
    {
        mctree_view_set_model (r->tree->view, r->model);
        if (r->tree_title != NULL)
            edit_tree_set_title (r->tree, r->tree_title);
        edit_tree_rebuild (r->tree);
        rest_tree_follow (r);
    }
    return rest_answer_empty ();
}

/* --------------------------------------------------------------------------------------------- */

/* The lines of the operation of GraphQL of the cursor, marked in the gutter of its file */
static void
rest_gutter_on (void *data)
{
    rest_t *r = (rest_t *) data;

    // the lines marked since stay
    if (r->marked == NULL)
        r->host->clear_markers (r->host, NULL, r->op_mark);
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_mark_lines (rest_t *r, GVariant *args)
{
    const char *path = NULL;
    gint64 first = 0, last = 0;
    long line;

    if (r->op_mark < 0 || r->host->set_marker == NULL || r->host->clear_markers == NULL)
        return rest_answer_empty ();
    (void) g_variant_lookup (args, "path", "&s", &path);
    (void) g_variant_lookup (args, "first", "x", &first);
    (void) g_variant_lookup (args, "last", "x", &last);
    if (r->marked != NULL)
    {
        r->host->clear_markers (r->host, r->marked, r->op_mark);
        g_free (r->marked);
        r->marked = NULL;
    }
    if (path == NULL)
        return rest_answer_empty ();
    if (first <= 0 || last < first)
    {
        // the first mark turns the gutter on and moves the text: at the opening of the file, with a
        // mark gone at once, and not under the mouse of the user
        if (!r->gutter && r->host->call_later != NULL)
        {
            r->host->set_marker (r->host, path, 1, r->op_mark, TRUE);
            r->host->call_later (r->host, rest_gutter_on, r);
        }
        r->gutter = TRUE;
        return rest_answer_empty ();
    }
    r->gutter = TRUE;
    for (line = (long) first; line <= (long) last; line++)
        r->host->set_marker (r->host, path, line, r->op_mark, TRUE);
    r->marked = g_strdup (path);
    return rest_answer_empty ();
}

/* --------------------------------------------------------------------------------------------- */

static GVariant *
rest_call (void *data, const char *method, GVariant *args, GError **error)
{
    rest_t *r = (rest_t *) data;

    if (strcmp (method, "open") == 0)
    {
        const char *dir = NULL;
        gboolean with_request = TRUE;

        if (args != NULL && g_variant_lookup (args, "dir", "&s", &dir))
        {
            g_free (r->dir);
            // a file in a directory of that of bluerig -L: the collections are those of the whole
            r->dir = g_strdup (rest_in_graphql_dir (r, dir) ? rest_graphql_dir (r) : dir);
        }
        if (args != NULL)
            (void) g_variant_lookup (args, "request", "b", &with_request);
        if (!with_request)
            rest_graphql_kinds (r);
        rest_open_windows (r, with_request);
        {
            GVariantDict dict;

            g_variant_dict_init (&dict, NULL);
            g_variant_dict_insert (&dict, "graphql", "b", rest_graphql_dir (r) != NULL);
            return g_variant_dict_end (&dict);
        }
    }
    if (args != NULL && strcmp (method, "mark_lines") == 0)
        return rest_mark_lines (r, args);
    if (args != NULL && strcmp (method, "set_schema") == 0)
        return rest_set_schema (r, args);
    if (args != NULL && strcmp (method, "variables") == 0)
        return rest_show_vars (r, args);
    if (strcmp (method, "variables_complete") == 0)
    {
        if (r->vars != NULL)
            rest_vars_complete_now (r->vars);
        return rest_answer_empty ();
    }
    if (args != NULL && strcmp (method, "variables_offer") == 0)
        return rest_vars_offers (r, args);
    if (args != NULL && strcmp (method, "schema_type") == 0)
    {
        const char *id = NULL;

        if (g_variant_lookup (args, "id", "&s", &id))
        {
            gboolean jump = FALSE;

            (void) g_variant_lookup (args, "jump", "b", &jump);
            rest_schema_follow (r, id, jump);
        }
        return rest_answer_empty ();
    }
    if (strcmp (method, "schema_unmark") == 0)
    {
        rest_schema_unmark (r, NULL);
        if (r->schema_tree != NULL)
            widget_draw (WIDGET (r->schema_tree));
        return rest_answer_empty ();
    }
    if (strcmp (method, "show_schema") == 0)
    {
        rest_show_schema (r);
        return rest_answer_empty ();
    }
    if (args != NULL && strcmp (method, "select_row") == 0)
    {
        const char *id = NULL;

        if (g_variant_lookup (args, "id", "&s", &id))
        {
            g_free (r->shown_id);
            r->shown_id = g_strdup (id);
            rest_tree_follow (r);
        }
        return rest_answer_empty ();
    }
    if (args != NULL && strcmp (method, "busy") == 0)
    {
        gboolean busy = FALSE;

        (void) g_variant_lookup (args, "busy", "b", &busy);
        if (r->request != NULL)
            rest_window_set_busy (r->request, busy);
        if (busy)
            rest_ticker_start (r);
        else
            rest_ticker_stop (r);
        rest_redraw (r);
        return rest_answer_empty ();
    }
    if (strcmp (method, "redraw") == 0)
    {
        rest_redraw (r);
        return rest_answer_empty ();
    }
    if (strcmp (method, "focused") == 0)
    {
        void *window = r->host->window_current (r->host);
        GVariantDict dict;

        g_variant_dict_init (&dict, NULL);
        g_variant_dict_insert (
            &dict, "focused", "b",
            window != NULL && (window == (void *) r->request || window == (void *) r->tree));
        return g_variant_dict_end (&dict);
    }
    if (args != NULL && strcmp (method, "copy") == 0)
    {
        char *text = rest_dup_string (args, "text");
        ev_clipboard_private_text_to_file_t event_data = { text, FALSE };

        if (text != NULL)
            mc_event_raise (MCEVENT_GROUP_CORE, "clipboard_private_text_to_file", &event_data);
        g_free (text);
        if (!event_data.ret)
        {
            g_set_error_literal (error, MC_SERVICE_ERROR, MC_SERVICE_ERROR_FAILED,
                                 "Could not write the private clipboard file");
            return NULL;
        }
        mc_event_raise (MCEVENT_GROUP_CORE, "clipboard_file_to_ext_clip", NULL);
        return rest_answer_empty ();
    }
    if (strcmp (method, "clipboard") == 0)
    {
        char *text = rest_clipboard_text ();
        GVariantDict dict;

        g_variant_dict_init (&dict, NULL);
        g_variant_dict_insert (&dict, "text", "s",
                               text != NULL && g_utf8_validate (text, -1, NULL) ? text : "");
        g_free (text);
        return g_variant_dict_end (&dict);
    }
    if (strcmp (method, "leave") == 0 || strcmp (method, "modified") == 0)
    {
        GVariantDict dict;

        g_variant_dict_init (&dict, NULL);
        if (*method == 'l')
            g_variant_dict_insert (&dict, "answer", "s", rest_ask_unsaved (r->request));
        else
            g_variant_dict_insert (&dict, "modified", "b",
                                   r->request != NULL && rest_window_modified (r->request));
        return g_variant_dict_end (&dict);
    }
    if (strcmp (method, "get_request") == 0)
        return rest_get_request (r);
    if (args != NULL && strcmp (method, "show_file") == 0)
    {
        const char *path = NULL;
        gint64 line = 1;
        gint64 column = 0;

        if (g_variant_lookup (args, "path", "&s", &path))
        {
            (void) g_variant_lookup (args, "line", "x", &line);
            (void) g_variant_lookup (args, "column", "x", &column);
            // a column, bytes into the line from 1, where the host can put the cursor on it
            if (column > 0 && r->host->show_location_at != NULL)
                (void) r->host->show_location_at (r->host, path, (long) MAX (line, 1),
                                                  (long) column - 1, 0);
            else if (r->host->show_location != NULL)
                (void) r->host->show_location (r->host, path, (long) MAX (line, 1));
        }
        return rest_answer_empty ();
    }
    if (args != NULL && strcmp (method, "set_tree") == 0)
        return rest_set_tree (r, args);
    if (args != NULL && strcmp (method, "set_request") == 0)
        return rest_set_request (r, args);
    if (args != NULL && strcmp (method, "set_body") == 0)
    {
        guint64 window = 0;
        gint64 number = 0;
        gboolean events = FALSE;
        rest_text_t *t;

        (void) g_variant_lookup (args, "events", "b", &events);
        t = events ? &r->events : &r->body;
        // as the viewer gives it, or a number of Lua
        if (!g_variant_lookup (args, "window", "t", &window)
            && g_variant_lookup (args, "window", "x", &number))
            window = (guint64) number;
        t->window = (const void *) (gsize) window;
        g_free (t->name);
        g_free (t->text);
        t->name = rest_dup_string (args, "name");
        t->text = rest_dup_string (args, "text");
        r->body_seq++;
        // a name of a file, not a path
        if (t->name != NULL && strchr (t->name, '/') != NULL)
        {
            g_free (t->name);
            t->name = NULL;
        }
        return rest_answer_empty ();
    }
    g_set_error (error, MC_SERVICE_ERROR, MC_SERVICE_ERROR_METHOD, "rest-ui has no method %s",
                 method);
    return NULL;
}

/* --------------------------------------------------------------------------------------------- */
/* The plugin */
/* --------------------------------------------------------------------------------------------- */

/* bluerig -R: the windows once the editor is up */
static void
rest_startup (void *data)
{
    rest_t *r = (rest_t *) data;
    GList *l;
    GPtrArray *empty = g_ptr_array_new ();
    guint i;

    rest_open (r);
    /* the empty window the editor starts with when it is given no file: it would come to the
       front, over the window of the request, as the focus goes to another window */
    for (l = GROUP (r->host->host_data)->widgets; l != NULL; l = g_list_next (l))
        if (edit_widget_is_editor (CONST_WIDGET (l->data)) && EDIT (l->data)->filename == NULL
            && !EDIT (l->data)->modified)
            g_ptr_array_add (empty, l->data);
    for (i = 0; i < empty->len; i++)
        (void) r->host->window_close (r->host, g_ptr_array_index (empty, i));
    g_ptr_array_free (empty, TRUE);
    if (r->request != NULL)
        r->host->window_show (r->host, r->request);
}

/* --------------------------------------------------------------------------------------------- */

static gboolean
rest_plugin_ok_to_quit (void *plugin_data)
{
    rest_t *r = (rest_t *) plugin_data;

    return r->request == NULL || rest_request_leave (r->request, r);
}

/* --------------------------------------------------------------------------------------------- */

static void *
rest_plugin_open (mc_editor_host_t *host, void *editor_dialog)
{
    rest_t *r;
    GError *error = NULL;

    (void) editor_dialog;
    if (host->window_kind == NULL || host->window_add == NULL || host->window_close == NULL
        || host->service_register == NULL || host->service_emit == NULL)
        return NULL;
    r = g_new0 (rest_t, 1);
    r->host = host;
    r->edits = g_ptr_array_new_with_free_func (rest_edit_free);
    r->tick_pipe[0] = r->tick_pipe[1] = -1;
    r->op_mark = host->marker_kind != NULL ? host->marker_kind (host, &rest_op_mark) : -1;
    if (!host->service_register (host, REST_SERVICE, rest_call, r, &error))
    {
        g_error_free (error);
        g_ptr_array_free (r->edits, TRUE);
        g_free (r);
        return NULL;
    }
    host->window_kind (host, &rest_request_kind, r);
    if (host->startup_option != NULL && host->startup_option (host, "rest") != NULL
        && host->call_later != NULL)
        host->call_later (host, rest_startup, r);
    return r;
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_plugin_close (void *plugin_data)
{
    rest_t *r = (rest_t *) plugin_data;

    // the editor has destroyed the windows before
    rest_ticker_stop (r);
    r->host->service_unregister (r->host, REST_SERVICE);
    if (r->model != NULL)
        mctree_model_free (r->model);
    if (r->schema_model != NULL)
        mctree_model_free (r->schema_model);
    g_free (r->schema_title);
    if (r->pending != NULL)
        g_variant_unref (r->pending);
    g_ptr_array_free (r->edits, TRUE);
    if (r->tmp_dir != NULL)
        (void) rmdir (r->tmp_dir);
    g_free (r->tmp_dir);
    g_free (r->tree_title);
    g_free (r->body.name);
    g_free (r->body.text);
    g_free (r->events.name);
    g_free (r->events.text);
    g_free (r->shown_id);
    g_free (r->dir);
    g_free (r->marked);
    g_free (r);
}

/* --------------------------------------------------------------------------------------------- */

static mc_ep_result_t
rest_plugin_event (void *plugin_data, void *edit, int event_id, void *payload)
{
    (void) edit;
    if (event_id == MC_EP_EVENT_FILE_SAVED && payload != NULL)
        rest_edit_saved ((rest_t *) plugin_data, (const char *) payload);
    // not taken: a definition or the uses of a name, offered to the plugins, are for the others
    return MC_EPR_NOT_SUPPORTED;
}

/* --------------------------------------------------------------------------------------------- */

/* F4 in the window of the body of the response, or of the events: the text in the editor, to be
   read there */
static mc_ep_result_t
rest_plugin_key (void *plugin_data, int key, void *edit)
{
    rest_t *r = (rest_t *) plugin_data;
    const void *window = r->host->window_current (r->host);
    const rest_text_t *t = window == r->events.window ? &r->events : &r->body;

    // F1 in a window of the client is its help: the editor takes F1 before the windows do
    if (edit == NULL && key == KEY_F (1) && window != NULL)
    {
        if (window == (void *) r->schema_tree || window == (void *) r->vars
            || window == r->events.window
            || (window == (void *) r->tree && rest_tree_is_graphql (r))
            || (window == r->body.window && r->request == NULL))
        {
            rest_graphql_help ();
            return MC_EPR_OK;
        }
        if (window == (void *) r->request || window == (void *) r->tree || window == r->body.window)
        {
            rest_help ();
            return MC_EPR_OK;
        }
    }
    // F5 there closes the socket: the script does
    if (edit == NULL && key == KEY_F (5) && window != NULL && window == r->events.window)
    {
        rest_emit (r, "disconnect", NULL, NULL);
        return MC_EPR_OK;
    }
    if (edit == NULL && key == KEY_F (8) && window != NULL && window == r->events.window)
    {
        rest_emit (r, "clear_events", NULL, NULL);
        return MC_EPR_OK;
    }
    if (edit != NULL || key != KEY_F (4) || t->window == NULL || t->name == NULL || *t->name == '\0'
        || window != t->window)
        return MC_EPR_NOT_SUPPORTED;
    rest_edit_open (r, -1, t->name, t->text);
    return MC_EPR_OK;
}

/* --------------------------------------------------------------------------------------------- */

/* The window of the file of a field closed: the field is the user's again */
static mc_ep_result_t
rest_plugin_file_close (void *plugin_data, void *edit)
{
    rest_t *r = (rest_t *) plugin_data;
    char *path;
    rest_edit_t *e;
    guint i = 0;

    if (r->edits->len == 0 || r->host->get_current_file == NULL)
        return MC_EPR_OK;
    path = r->host->get_current_file (r->host, edit);
    e = rest_edit_find (r, path, &i);
    if (e != NULL)
    {
        if (e->attached && r->request != NULL)
            rest_window_lock_area (r->request, e->area, FALSE);
        g_ptr_array_remove_index (r->edits, i);
    }
    g_free (path);
    return MC_EPR_OK;
}

/* --------------------------------------------------------------------------------------------- */

static const mc_editor_plugin_t rest_plugin = {
    .api_version = MC_EDITOR_PLUGIN_API_VERSION,
    .name = "rest",
    .display_name = N_ ("REST client"),
    .flags = MC_EPF_NONE,
    .open = rest_plugin_open,
    .close = rest_plugin_close,
    .handle_key = rest_plugin_key,
    .handle_event = rest_plugin_event,
    .on_file_close = rest_plugin_file_close,
    .ok_to_quit = rest_plugin_ok_to_quit,
    .help_file = REST_HELP_FILE,
    .help_node = "rest-client",
    .summary = N_ ("The windows of the REST client: the request and the collections"),
};

/* --------------------------------------------------------------------------------------------- */
/*** public functions ****************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* The entry of the module, which the editor calls when it loads it */
const mc_editor_plugin_t *
mc_editor_plugin_register (void)
{
    return &rest_plugin;
}

/* --------------------------------------------------------------------------------------------- */
