/*
   The REST client on the screen: the script rest, its windows and a service "http" of the test

   Copyright (C) 2026
   Ilia Maslakov <il.smind@gmail.com>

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

#define TEST_SUITE_NAME "/screen/rest_client"

#include "tests/mctest.h"

#include "tests/screen/editor.h"
#include "tests/screen/lua.h"

#include "lib/plugin-service.h"

#include "src/editor/editdock.h"
#include "src/editor/edittree.h"
#include "src/editor/editwidget.h"  // struct WEdit

#include "src/plugins/rest/rest-window.h"

/* the windows of the REST client, a module of its own in bluerig, built into the test */
const mc_editor_plugin_t *mc_editor_plugin_register (void);

/* --------------------------------------------------------------------------------------------- */
/* The service "http": each request answered with 200 and its URL */
/* --------------------------------------------------------------------------------------------- */

static GPtrArray *sent = NULL;  // the URLs
static char *body = NULL;
static int finished = 0;           // the requests told to be finished
static char *sent_body = NULL;     // the body of the last request
static char *sent_headers = NULL;  // its headers, "Name: value\n" each
static const char *reply = "{}";   // the body of the responses

static GVariant *
http_call (void *data, const char *method, GVariant *args, GError **error)
{
    GVariantDict d;

    (void) data;
    g_variant_dict_init (&d, NULL);
    if (strcmp (method, "open_session") == 0)
        g_variant_dict_insert (&d, "session", "s", "test");
    else if (strcmp (method, "file_hash") == 0)
    {
        GVariant *bytes = g_variant_lookup_value (args, "data", NULL);
        char *sum = g_compute_checksum_for_data (G_CHECKSUM_SHA256, g_variant_get_data (bytes),
                                                 g_variant_get_size (bytes));

        g_variant_dict_insert (&d, "sha256", "s", sum);
        g_free (sum);
        g_variant_unref (bytes);
    }
    else if (strcmp (method, "start") == 0)
    {
        const char *url = NULL;

        GVariant *v;

        ck_assert (g_variant_lookup (args, "url", "&s", &url));
        g_ptr_array_add (sent, g_strdup (url));
        g_free (sent_body);
        sent_body = NULL;
        v = g_variant_lookup_value (args, "body", NULL);
        if (v != NULL && g_variant_is_of_type (v, G_VARIANT_TYPE_STRING))
            sent_body = g_variant_dup_string (v, NULL);
        else if (v != NULL && g_variant_is_of_type (v, G_VARIANT_TYPE_BYTESTRING))
            sent_body = g_strndup (g_variant_get_data (v), g_variant_get_size (v));
        if (v != NULL)
            g_variant_unref (v);
        g_free (sent_headers);
        sent_headers = NULL;
        v = g_variant_lookup_value (args, "headers", NULL);
        if (v != NULL)
        {
            GString *out = g_string_new ("");
            gsize i;

            for (i = 0; i < g_variant_n_children (v); i++)
            {
                GVariant *h = g_variant_get_child_value (v, i);
                const char *name = NULL, *value = NULL;

                // a list of Lua comes as variants of dictionaries
                if (g_variant_is_of_type (h, G_VARIANT_TYPE_VARIANT))
                {
                    GVariant *inner = g_variant_get_variant (h);

                    g_variant_unref (h);
                    h = inner;
                }

                (void) g_variant_lookup (h, "name", "&s", &name);
                (void) g_variant_lookup (h, "value", "&s", &value);
                g_string_append_printf (out, "%s: %s\n", name, value);
                g_variant_unref (h);
            }
            sent_headers = g_string_free (out, FALSE);
            g_variant_unref (v);
        }
        g_variant_dict_insert (&d, "id", "x", (gint64) sent->len);
    }
    else if (strcmp (method, "result") == 0)
    {
        g_free (body);
        body = g_strdup (reply);
        g_variant_dict_insert (&d, "state", "s", "complete");
        g_variant_dict_insert (&d, "status", "x", (gint64) 200);
        g_variant_dict_insert (&d, "total_ms", "x", (gint64) 1);
        g_variant_dict_insert (&d, "body_size", "x", (gint64) strlen (body));
    }
    else if (strcmp (method, "read_body") == 0)
    {
        g_variant_dict_insert (&d, "data", "s", body);
        g_variant_dict_insert (&d, "eof", "b", TRUE);
    }
    else if (strcmp (method, "release") != 0 && strcmp (method, "close_session") != 0)
    {
        // no hooks, no secrets beside the file
        g_variant_dict_clear (&d);
        g_set_error (error, MC_SERVICE_ERROR, MC_SERVICE_ERROR_METHOD, "missing");
        return NULL;
    }
    return g_variant_dict_end (&d);
}

/* --------------------------------------------------------------------------------------------- */

/* The requests sent get their responses, and those the responses send */
static void
respond (void)
{
    while (finished < (int) sent->len)
    {
        finished++;
        mc_service_emit ("http", "finished",
                         g_variant_new_parsed ("{'id': <%x>}", (gint64) finished));
        idle ();
    }
}

/* --------------------------------------------------------------------------------------------- */

static const char requests[] = "### First\n"
                               "GET http://h/one\n"
                               "\n"
                               "### Second\n"
                               "GET http://h/two\n";

static const char scripted[] = "### First\n"
                               "# @pre {%\n"
                               "# req.url = req.url .. '?pre=1'\n"
                               "# %}\n"
                               "# @post {%\n"
                               "# ctx.set('token', 'abc')\n"
                               "# ctx.check(res.status == 200, 'post ran')\n"
                               "# %}\n"
                               "GET http://h/one\n"
                               "\n"
                               "### Second\n"
                               "# @pre {%\n"
                               "# req.url = req.url .. '&pre=2'\n"
                               "# %}\n"
                               "GET http://h/two?t={{token}}\n";

static void
setup (void)
{
    GError *error = NULL;

    editor_setup ("api");
    lua_shipped ();
    sent = g_ptr_array_new_with_free_func (g_free);
    finished = 0;
    ck_assert (mc_service_register ("http", http_call, NULL, &error));
    (void) mc_editor_plugin_add (mc_editor_plugin_register ());
    lua_load ();
}

/* --------------------------------------------------------------------------------------------- */

static void
teardown (void)
{
    editor_teardown ();
    mc_runtime_plugins_shutdown ();
    mc_service_unregister ("http");
    g_ptr_array_free (sent, TRUE);
    g_free (body);
    body = NULL;
    g_free (sent_body);
    sent_body = NULL;
    g_free (sent_headers);
    sent_headers = NULL;
    reply = "{}";
}

/* --------------------------------------------------------------------------------------------- */

/* bluerig -R on a file of two requests, the first in the window; its tree has the focus */
static rest_window_t *
client (void)
{
    GList *l;

    put ("a.http", requests);
    edit_set_startup_option ("rest", top);
    editor_start ();
    events_publish_runtime_startup ();
    idle ();
    ck_shown ("[First]");
    ck_shown ("http://h/one");
    for (l = GROUP (dlg)->widgets; l != NULL; l = g_list_next (l))
        if (edit_window_is_window (CONST_WIDGET (l->data))
            && EDIT_WINDOW (l->data)->klass->min_cols == 72)
            return (rest_window_t *) l->data;
    ck_abort_msg ("no window of a request");
    return NULL;
}

/* --------------------------------------------------------------------------------------------- */

static void
ck_file (const char *expected)
{
    char *path = g_build_filename (top, "a.http", (char *) NULL);
    char *text = NULL;

    ck_assert (g_file_get_contents (path, &text, NULL, NULL));
    ck_assert_str_eq (text, expected);
    g_free (text);
    g_free (path);
}

/* --------------------------------------------------------------------------------------------- */

/* The first request changed; Enter on the second in the collections */
static void
change_and_go (rest_window_t *rw)
{
    WEditWindow *tree = NULL;
    GList *l;

    widget_select (WIDGET (rw));
    widget_select (WIDGET (rw->url));
    key (KEY_END);
    type ("X");
    ck_shown ("[* First]");
    for (l = GROUP (dlg)->widgets; l != NULL; l = g_list_next (l))
        if (edit_window_is_window (CONST_WIDGET (l->data)) && l->data != (void *) rw
            && !edit_widget_is_editor (CONST_WIDGET (l->data)))
            tree = EDIT_WINDOW (l->data);
    ck_assert_ptr_nonnull (tree);
    widget_select (WIDGET (tree));
    key (KEY_DOWN);
    key ('\n');
}

/* --------------------------------------------------------------------------------------------- */
/*** tests ***************************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* a request as it was is left with no question; typed and taken back, it is as it was */
START_TEST (test_clean)
{
    rest_window_t *rw = client ();

    widget_select (WIDGET (rw->url));
    key (KEY_END);
    type ("X");
    ck_shown ("[* First]");
    key (KEY_BACKSPACE);
    ck_shown ("[First]");
    ck_assert (!rest_window_modified (rw));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_save)
{
    rest_window_t *rw = client ();

    answer ("The request \"First\" was changed.", T_ENTER);
    change_and_go (rw);
    ck_assert (answered ());
    ck_shown ("[Second]");
    ck_file ("### First\nGET http://h/oneX\n\n### Second\nGET http://h/two\n");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_discard)
{
    rest_window_t *rw = client ();

    answer ("The request \"First\" was changed.", "\t" T_ENTER);
    change_and_go (rw);
    ck_assert (answered ());
    ck_shown ("[Second]");
    ck_file (requests);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_stay)
{
    rest_window_t *rw = client ();

    answer ("The request \"First\" was changed.", T_F10);
    change_and_go (rw);
    ck_assert (answered ());
    ck_shown ("[* First]");
    ck_assert_str_eq (input_get_ctext (rw->url), "http://h/oneX");
    ck_file (requests);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the window closed and the editor quit ask too */
START_TEST (test_close)
{
    rest_window_t *rw = client ();

    widget_select (WIDGET (rw->url));
    key (KEY_END);
    type ("X");
    answer ("The request \"First\" was changed.", T_F10);
    ck_assert (!edit_plugins_ok_to_quit (dlg));
    ck_assert (answered ());
    answer ("The request \"First\" was changed.", T_F10);
    ck_assert (!EDIT_WINDOW (rw)->klass->close (EDIT_WINDOW (rw)));
    ck_assert (answered ());
    answer ("The request \"First\" was changed.", T_ENTER);
    ck_assert (EDIT_WINDOW (rw)->klass->close (EDIT_WINDOW (rw)));
    ck_assert (answered ());
    ck_file ("### First\nGET http://h/oneX\n\n### Second\nGET http://h/two\n");
    ck_assert (edit_plugins_ok_to_quit (dlg));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The requests of a file opened in the editor run: the menu HTTP */
static void
run_requests (void)
{
    const char *error = NULL;
    edit_arg_t *arg;
    char *path;

    put ("a.http", scripted);
    editor_start ();
    events_publish_runtime_startup ();
    path = g_build_filename (top, "a.http", (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    g_free (path);
    idle ();
    ck_assert_msg (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:run-requests", &error),
                   "%s", error != NULL ? error : "");
    idle ();
}

/* --------------------------------------------------------------------------------------------- */

/* the scripts of the requests run in a run, asked about once */
START_TEST (test_run_scripts)
{
    answer ("The scripts of 2 requests", "t");
    run_requests ();
    ck_assert (answered ());
    ck_assert_int_eq (sent->len, 1);
    // the viewer, a module, is not in the test
    answer ("No window for the response", T_ENTER);
    answer ("No window for the response", T_ENTER);
    respond ();
    ck_assert (answered ());
    ck_assert_int_eq (sent->len, 2);
    ck_assert_str_eq (g_ptr_array_index (sent, 0), "http://h/one?pre=1");
    ck_assert_str_eq (g_ptr_array_index (sent, 1), "http://h/two?t=abc&pre=2");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the scripts not trusted: nothing is sent */
START_TEST (test_run_not_trusted)
{
    answer ("The scripts of 2 requests", T_ENTER);
    answer ("not trusted: nothing was sent", T_ENTER);
    run_requests ();
    ck_assert (answered ());
    ck_assert_int_eq (sent->len, 0);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

static const char shop[] =
    "# @endpoint http://h/graphql\n"
    "# @header X-Trace: 1\n"
    "\n"
    "query Orders($first: Int) { orders(first: $first) { ...OrderFields } }\n"
    "# @post {%\n"
    "# %}\n";

/* A .graphql file in the editor, an action of rest on it */
static void
graphql_action (const char *name, const char *text, const char *action)
{
    const char *error = NULL;
    edit_arg_t *arg;
    char *path;

    put (name, text);
    editor_start ();
    events_publish_runtime_startup ();
    path = g_build_filename (top, name, (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    g_free (path);
    idle ();
    ck_assert_msg (mc_runtime_plugins_invoke_action ("lua", "editor", action, &error), "%s",
                   error != NULL ? error : "");
    idle ();
}

/* --------------------------------------------------------------------------------------------- */

/* F5 in a .graphql file: the operation, the fragment of the file beside it */
START_TEST (test_graphql_send)
{
    put ("fragments.gql",
         "fragment OrderFields on Order { id ...Money }\n"
         "fragment Money on Order { total }\n");
    graphql_action ("shop.graphql", shop, "rest:send-request");
    ck_assert_int_eq (sent->len, 1);
    ck_assert_str_eq (g_ptr_array_index (sent, 0), "http://h/graphql");
    ck_assert_str_eq (sent_headers, "X-Trace: 1\nContent-Type: application/json\n");
    ck_assert_str_eq (sent_body,
                      "{\"query\": \"query Orders($first: Int) { orders(first: $first) { "
                      "...OrderFields } }\\nfragment Money on Order { total }\\n"
                      "fragment OrderFields on Order { id ...Money }\", "
                      "\"operationName\": \"Orders\"}");
    // the response goes to the tabs of the client, opened with the file; the viewer, a
    // module, is not in the test
    reply = "{\"data\": null, \"errors\": [{\"message\": \"Cannot query field\", "
            "\"locations\": [{\"line\": 1, \"column\": 30}]}]}";
    respond ();
    ck_shown ("Collections");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* nothing goes when a fragment is missing, and the user is told why */
START_TEST (test_graphql_missing_fragment)
{
    answer ("No fragment OrderFields (of Orders)", T_ENTER);
    graphql_action ("shop.graphql", shop, "rest:send-request");
    ck_assert (answered ());
    ck_assert_int_eq (sent->len, 0);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* a line of a block that is no comment: the file does not read, and the line is named */
START_TEST (test_graphql_block_line)
{
    answer ("Line 3: a line of the block @pre is a comment", T_ENTER);
    graphql_action ("bad.graphql", "query Q { a }\n# @pre {%\n{}\n# %}\n", "rest:send-request");
    ck_assert (answered ());
    ck_assert_int_eq (sent->len, 0);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The text of a file of the test, "" for none */
static char *
text_of (const char *rel)
{
    char *path = g_build_filename (top, rel, (char *) NULL);
    char *text = NULL;

    if (!g_file_get_contents (path, &text, NULL, NULL))
        text = g_strdup ("");
    g_free (path);
    return text;
}

#define ck_file_text(rel, expected)                                                                \
    do                                                                                             \
    {                                                                                              \
        char *got_ = text_of (rel);                                                                \
                                                                                                   \
        ck_assert_str_eq (got_, expected);                                                         \
        g_free (got_);                                                                             \
    }                                                                                              \
    while (0)

/* --------------------------------------------------------------------------------------------- */

/* The tree of the collections, its focus taken */
static WEditWindow *
collections (void)
{
    GList *l;

    for (l = GROUP (dlg)->widgets; l != NULL; l = g_list_next (l))
        if (edit_window_is_window (CONST_WIDGET (l->data))
            && !edit_widget_is_editor (CONST_WIDGET (l->data))
            && EDIT_WINDOW (l->data)->klass->min_cols != 72)
        {
            widget_select (WIDGET (l->data));
            return EDIT_WINDOW (l->data);
        }
    ck_abort_msg ("no tree of the collections");
    return NULL;
}

/* --------------------------------------------------------------------------------------------- */

/* the definitions of a .graphql file in the collections: Enter on one is its place in the file,
   F8 takes it out of the file, with its blocks */
START_TEST (test_graphql_tree)
{
    char *path, *text = NULL;

    put ("shop.graphql",
         "# @endpoint http://h/graphql\n"
         "\n"
         "query Orders { orders { ...Fields } }\n"
         "# @pre {%\n"
         "# x ()\n"
         "# %}\n"
         "\n"
         "fragment Fields on Order { id }\n");
    (void) client ();
    ck_shown ("Q      Orders");
    ck_shown ("F      Fields");
    // the last row, the fragment: Enter opens the file there
    (void) collections ();
    key (KEY_END);
    key ('\n');
    idle ();
    ck_shown ("shop.graphql");
    ck_shown (" 8/9 ");

    // the operation, a row up, taken out with its block
    (void) collections ();
    key (KEY_END);
    key (KEY_UP);
    answer ("Delete the query Orders?", "y");
    key (KEY_F (8));
    ck_assert (answered ());
    path = g_build_filename (top, "shop.graphql", (char *) NULL);
    ck_assert (g_file_get_contents (path, &text, NULL, NULL));
    ck_assert_str_eq (text,
                      "# @endpoint http://h/graphql\n"
                      "\n"
                      "fragment Fields on Order { id }\n");
    ck_assert (!shown ("Q      Orders"));
    g_free (text);
    g_free (path);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* a .graphql file opened: the collections of its directory at the right, the file where the
   window of the request would be; the cursor in an operation marks its lines and its row */
START_TEST (test_graphql_layout)
{
    const char *error = NULL;
    edit_arg_t *arg;
    char *path;

    put ("a.http", requests);
    put ("shop.graphql",
         "# @endpoint http://h/graphql\n"
         "\n"
         "query Orders { a }\n"
         "# @pre {%\n"
         "# x ()\n"
         "# %}\n"
         "\n"
         "query Other { b }\n");
    edit_options.line_state = TRUE;
    editor_start ();
    events_publish_runtime_startup ();
    path = g_build_filename (top, "shop.graphql", (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    idle ();
    ck_shown ("Collections");
    ck_shown ("Q      Orders");
    ck_shown ("GET    First");
    // the file in front, no window of the request
    ck_shown ("query Orders { a }");
    ck_assert (!shown ("[ Send ]"));

    // the cursor down to the operation: its lines and only they are marked
    key (KEY_DOWN);
    key (KEY_DOWN);
    idle ();
    ck_shown ("||     3  query Orders");
    ck_shown ("||     6  # %}");
    ck_assert (!shown ("||     8  query Other"));
    ck_shown ("\xe2\x80\xa2 Q      Orders");
    // the other operation
    key (KEY_DOWN);
    key (KEY_DOWN);
    key (KEY_DOWN);
    key (KEY_DOWN);
    key (KEY_DOWN);
    idle ();
    ck_shown ("||     8  query Other");
    ck_assert (!shown ("||     3  query Orders"));
    ck_shown ("\xe2\x80\xa2 Q      Other");
    (void) error;
    g_free (path);
    edit_options.line_state = FALSE;
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The window of a title among those of the editor, with the focus */
static WEditWindow *
window_titled (const char *start)
{
    GList *l;

    for (l = GROUP (dlg)->widgets; l != NULL; l = g_list_next (l))
        if (edit_window_is_window (CONST_WIDGET (l->data))
            && !edit_widget_is_editor (CONST_WIDGET (l->data)))
        {
            WEditWindow *win = EDIT_WINDOW (l->data);
            char *title = win->klass->get_title != NULL ? win->klass->get_title (win) : NULL;
            const gboolean found = title != NULL && g_str_has_prefix (title, start);

            g_free (title);
            if (found)
            {
                widget_select (WIDGET (win));
                return win;
            }
        }
    ck_abort_msg ("no window %s", start);
    return NULL;
}

/* --------------------------------------------------------------------------------------------- */

/* the environment chosen, with its values, at the end of the collections */
START_TEST (test_graphql_environment)
{
    put ("http-client.env.json",
         "{\"dev\": {\"base\": \"http://h\"}, \"prod\": {\"base\": \"http://p\"}}");
    answer ("HTTP environment", T_DOWN " " T_ENTER);
    graphql_action ("shop.graphql", shop, "rest:graphql-environment");
    ck_assert (answered ());
    ck_shown ("Environment dev");
    ck_shown ("base  http://h");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The window of the menu Window by its name in the layouts */
static const mc_ep_window_kind_t *
window_kind (const char *name, void **data)
{
    const mc_ep_window_kind_t *kind;
    guint i;

    for (i = 0; (kind = edit_window_kind_at (dlg, i, data)) != NULL; i++)
        if (g_strcmp0 (kind->name, name) == 0)
            return kind;
    return NULL;
}

/* --------------------------------------------------------------------------------------------- */

/* the windows of GraphQL in the menu Window, from the first file of it on; one closed stays so
   till it is chosen there again */
START_TEST (test_graphql_windows)
{
    const mc_ep_window_kind_t *kind;
    edit_arg_t *arg;
    void *data = NULL;
    char *path;

    put ("w.graphql", "query A { a }\n\nquery B { b }\n");
    editor_start ();
    events_publish_runtime_startup ();
    ck_assert_ptr_null (window_kind ("rest.collections", &data));
    path = g_build_filename (top, "w.graphql", (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    g_free (path);
    idle ();

    kind = window_kind ("rest.collections", &data);
    ck_assert_ptr_nonnull (kind);
    kind->close (data);
    idle ();
    ck_assert (!shown ("[Collections]"));
    kind->show (data);
    idle ();
    ck_shown ("[Collections]");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* A click of the left button at a place of the screen */
static void
click (int y, int x)
{
    Gpm_Event event = { 0 };

    event.buttons = GPM_B_LEFT;
    event.x = x + 1;
    event.y = y + 1;
    event.type = GPM_DOWN | GPM_SINGLE;
    (void) WIDGET (dlg)->mouse_handler (WIDGET (dlg), &event);
    event.type = GPM_UP | GPM_SINGLE;
    (void) WIDGET (dlg)->mouse_handler (WIDGET (dlg), &event);
    idle ();
}

/* --------------------------------------------------------------------------------------------- */

/* the collections show the definitions as they are typed, saved or not */
START_TEST (test_graphql_tree_typed)
{
    graphql_action ("t.graphql", "query A { a }\n", "rest:graphql-collections");
    ck_shown ("Q      A ");
    key (KEY_DOWN);
    type ("query Bee { b }");
    idle ();
    ck_shown ("Q      A ");
    ck_shown ("Q      Bee ");
    ck_file_text ("t.graphql", "query A { a }\n");
    // Enter goes to it in the editor, where the disk has none
    (void) window_titled ("Collections");
    key (KEY_END);
    key ('\n');
    idle ();
    ck_shown ("query Bee { b }");
    ck_shown (" 2/2 ");
    // and it is not written over from there
    (void) window_titled ("Collections");
    key (KEY_END);
    answer ("not saved", T_ENTER);
    key (KEY_F (8));
    idle ();
    ck_assert (answered ());
    ck_shown ("Q      Bee ");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The service "viewer", a module not in the tests: the text of the window History alone */
static char *history_text = NULL;
static gint64 history_id = 0;

static GVariant *
viewer_call (void *data, const char *method, GVariant *args, GError **error)
{
    static gint64 last = 100;
    const char *title = NULL, *text = NULL;
    GVariantDict d;
    gint64 id = 0;

    (void) data;
    (void) error;
    g_variant_dict_init (&d, NULL);
    (void) g_variant_lookup (args, "text", "&s", &text);
    if (strcmp (method, "open") == 0)
    {
        id = ++last;
        (void) g_variant_lookup (args, "title", "&s", &title);
        if (g_strcmp0 (title, "History") == 0)
            history_id = id;
        g_variant_dict_insert (&d, "id", "x", id);
    }
    else
        (void) g_variant_lookup (args, "id", "x", &id);
    if (text != NULL && id == history_id)
    {
        g_free (history_text);
        history_text = g_strdup (text);
    }
    return g_variant_dict_end (&d);
}

/* --------------------------------------------------------------------------------------------- */

/* the history has the operations by their names, and their outcome; Enter on one goes to it */
START_TEST (test_graphql_history)
{
    GVariantDict d;
    GError *error = NULL;

    ck_assert (mc_service_register ("viewer", viewer_call, NULL, &error));
    graphql_action (
        "i.graphql",
        "# @endpoint http://h/graphql\nquery Orders($first: Int) { a }\nquery B { b }\n",
        "rest:graphql-collections");
    key (KEY_DOWN);
    idle ();
    reply = "{\"errors\": [{\"message\": \"no\"}]}";
    key (KEY_F (5));
    idle ();
    respond ();
    ck_assert_ptr_nonnull (history_text);
    ck_assert_ptr_nonnull (strstr (history_text, "ERRORS     Orders "));
    // the cursor in the other operation
    click (4, 10);
    ck_shown (" 3/4 ");
    g_variant_dict_init (&d, NULL);
    g_variant_dict_insert (&d, "id", "x", history_id);
    g_variant_dict_insert (&d, "line", "x", (gint64) 0);
    mc_service_emit ("viewer", "activate", g_variant_dict_end (&d));
    idle ();
    ck_shown (" 2/4 ");
    // the menu of a script works from a window that is no file too: the operation run
    (void) collections ();
    {
        int i;

        ck_assert (!edit_widget_is_editor (CONST_WIDGET (GROUP (dlg)->current->data)));
        key (KEY_F (9));
        for (i = 0; i < 14 && !shown ("Run operation"); i++)
            key (i == 0 ? KEY_DOWN : KEY_RIGHT);
        ck_shown ("Run operation");
        key ('\n');
    }
    idle ();
    ck_assert_int_eq (sent->len, 2);
    ck_assert_ptr_nonnull (strstr (sent_body, "\"operationName\": \"Orders\""));
    mc_service_unregister ("viewer");
    g_clear_pointer (&history_text, g_free);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* a definition or the uses of a name asked of the plugins: left for the language server */
START_TEST (test_offers_left)
{
    const mc_editor_plugin_t *rest;

    editor_start ();
    rest = mc_editor_plugin_find_by_name ("rest");
    ck_assert_ptr_nonnull (rest);
    ck_assert_int_ne (rest->handle_event (NULL, NULL, MC_EP_EVENT_CTRL_CLICK, NULL), MC_EPR_OK);
    ck_assert_int_ne (rest->handle_event (NULL, NULL, MC_EP_EVENT_REFERENCES, NULL), MC_EPR_OK);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* F7 in the collections: a new file of GraphQL, in the tree and in the editor; a name taken is
   refused, and the file stays */
START_TEST (test_graphql_new_collection)
{
    const char *error = NULL;

    graphql_action ("a.graphql", "query A { a }\n", "rest:graphql-collections");
    (void) collections ();
    answer ("Its name, that of a file .graphql", "shop" T_ENTER);
    key (KEY_F (7));
    idle ();
    ck_assert (answered ());
    ck_file_text ("shop.graphql",
                  "# @endpoint http://localhost:4000/graphql\n\n"
                  "query Example {\n  __typename\n}\n");
    ck_shown ("Q      Example");
    ck_shown ("query Example {");

    put ("b.graphql", "query B { b }\n");
    answer ("Its name, that of a file .graphql", "b" T_ENTER);
    answer ("b.graphql is there already", T_ENTER);
    ck_assert (
        mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-new-collection", &error));
    idle ();
    ck_assert (answered ());
    ck_file_text ("b.graphql", "query B { b }\n");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The first click in an operation turns the gutter on for its marks: the text moves from under the
   mouse, and the click marks nothing for that */
START_TEST (test_graphql_first_click)
{
    const WEdit *edit;
    int y, x;

    graphql_action ("c.graphql", "# @endpoint http://h/graphql\nquery First { a }\n",
                    "rest:graphql-collections");
    ck_assert (screen_find ("query First", &y, &x));
    click (y, x + 3);
    ck_shown ("||     2  query First");
    ck_assert (edit_widget_is_editor (CONST_WIDGET (GROUP (dlg)->current->data)));
    edit = EDIT (GROUP (dlg)->current->data);
    ck_assert_int_eq (edit->mark1, edit->mark2);
    ck_assert_int_eq (edit->curs_col, 3);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

int
main (void)
{
    TCase *tc_core;

    tc_core = tcase_create ("Core");
    tcase_set_timeout (tc_core, 60);
    tcase_add_checked_fixture (tc_core, setup, teardown);
    tcase_add_test (tc_core, test_clean);
    tcase_add_test (tc_core, test_save);
    tcase_add_test (tc_core, test_discard);
    tcase_add_test (tc_core, test_stay);
    tcase_add_test (tc_core, test_close);
    tcase_add_test (tc_core, test_run_scripts);
    tcase_add_test (tc_core, test_run_not_trusted);
    tcase_add_test (tc_core, test_graphql_send);
    tcase_add_test (tc_core, test_graphql_missing_fragment);
    tcase_add_test (tc_core, test_graphql_block_line);
    tcase_add_test (tc_core, test_graphql_tree);
    tcase_add_test (tc_core, test_graphql_layout);
    tcase_add_test (tc_core, test_graphql_environment);
    tcase_add_test (tc_core, test_graphql_windows);
    tcase_add_test (tc_core, test_graphql_tree_typed);
    tcase_add_test (tc_core, test_graphql_history);
    tcase_add_test (tc_core, test_offers_left);
    tcase_add_test (tc_core, test_graphql_first_click);
    tcase_add_test (tc_core, test_graphql_new_collection);

    return mctest_run_all (tc_core);
}
