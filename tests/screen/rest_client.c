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

#include <glib/gstdio.h>

#include "lib/event.h"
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
static int finished = 0;                // the requests told to be finished
static char *sent_body = NULL;          // the body of the last request
static char *sent_headers = NULL;       // its headers, "Name: value\n" each
static const char *reply = "{}";        // the body of the responses
static GPtrArray *said = NULL;          // the texts sent by a WebSocket
static const char *heard = NULL;        // the text it has to give, once
static int cancels = 0;                 // the requests cancelled
static const char *state = "complete";  // of the results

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
        g_variant_dict_insert (&d, "state", "s", state);
        g_variant_dict_insert (&d, "status", "x", (gint64) 200);
        g_variant_dict_insert (&d, "total_ms", "x", (gint64) 1);
        g_variant_dict_insert (&d, "body_size", "x", (gint64) strlen (body));
    }
    else if (strcmp (method, "receive") == 0)
    {
        const char *texts[] = { heard, NULL };

        g_variant_dict_insert (&d, "opened", "b", TRUE);
        g_variant_dict_insert_value (&d, "messages", g_variant_new_strv (texts, -1));
        g_variant_dict_insert (&d, "dropped", "x", (gint64) 0);
        heard = NULL;
    }
    else if (strcmp (method, "send") == 0)
    {
        const char *text = NULL;

        ck_assert (g_variant_lookup (args, "text", "&s", &text));
        g_ptr_array_add (said, g_strdup (text));
    }
    else if (strcmp (method, "cancel") == 0)
    {
        cancels++;
        g_variant_dict_insert (&d, "accepted", "b", TRUE);
    }
    else if (strcmp (method, "write_private") == 0)
    {
        const char *path = NULL, *text = NULL;

        ck_assert (g_variant_lookup (args, "path", "&s", &path));
        ck_assert (g_variant_lookup (args, "data", "&s", &text));
        ck_assert (g_file_set_contents (path, text, -1, NULL));
        (void) g_chmod (path, 0600);
        g_variant_dict_insert (&d, "written", "b", TRUE);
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
/* The service "lsp": a request asked gets the id 7, notifications are taken */
/* --------------------------------------------------------------------------------------------- */

static char *lsp_asked = NULL;   // the method of the last request
static char *lsp_params = NULL;  // its parameters, as g_variant_print () has them

static GVariant *
lsp_call (void *data, const char *method, GVariant *args, GError **error)
{
    GVariantDict d;

    (void) data;
    (void) error;
    g_variant_dict_init (&d, NULL);
    if (strcmp (method, "request") == 0)
    {
        const char *name = NULL;

        (void) g_variant_lookup (args, "method", "&s", &name);
        g_free (lsp_asked);
        lsp_asked = g_strdup (name);
        g_free (lsp_params);
        lsp_params = g_variant_print (args, FALSE);
        g_variant_dict_insert (&d, "id", "t", (guint64) 7);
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
    said = g_ptr_array_new_with_free_func (g_free);
    heard = NULL;
    cancels = 0;
    state = "complete";
    finished = 0;
    ck_assert (mc_service_register ("http", http_call, NULL, &error));
    ck_assert (mc_service_register ("lsp", lsp_call, NULL, &error));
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
    mc_service_unregister ("lsp");
    g_free (lsp_asked);
    lsp_asked = NULL;
    g_ptr_array_free (sent, TRUE);
    g_ptr_array_free (said, TRUE);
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

/* The variables of its operation, in the file beside it */
static const char shop_var[] = "{\n  \"Orders\": { \"first\": 5 }\n}\n";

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

/* F5 in a .graphql file: the operation, the fragment of the file beside it, its variables */
START_TEST (test_graphql_send)
{
    put ("fragments.gql",
         "fragment OrderFields on Order { id ...Money }\n"
         "fragment Money on Order { total }\n");
    put ("shop.graphql.var", shop_var);
    graphql_action ("shop.graphql", shop, "rest:send-request");
    ck_assert_int_eq (sent->len, 1);
    ck_assert_str_eq (g_ptr_array_index (sent, 0), "http://h/graphql");
    ck_assert_str_eq (sent_headers, "X-Trace: 1\nContent-Type: application/json\n");
    ck_assert_str_eq (sent_body,
                      "{\"query\": \"query Orders($first: Int) { orders(first: $first) { "
                      "...OrderFields } }\\nfragment Money on Order { total }\\n"
                      "fragment OrderFields on Order { id ...Money }\", "
                      "\"operationName\": \"Orders\", \"variables\": { \"first\": 5 }}");
    // the response goes to the tabs of the client, opened with the file; the viewer, a
    // module, is not in the test
    reply = "{\"data\": null, \"errors\": [{\"message\": \"Cannot query field\", "
            "\"locations\": [{\"line\": 1, \"column\": 30}]}]}";
    respond ();
    ck_shown ("Collections");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The WebSocket has opened, or @text has come by it */
static void
hear (const char *text)
{
    heard = text;
    mc_service_emit ("http", "message", g_variant_new_parsed ("{'id': <%x>}", (gint64) sent->len));
    idle ();
}

/* --------------------------------------------------------------------------------------------- */

/* F5 on a subscription: a socket at the address of the subscriptions, the headers in the
   handshake and in the first text, the query once the server lets it in; F5 again closes it, and
   the next F5 opens another.  A query goes as ever meanwhile */
START_TEST (test_graphql_subscription)
{
    const char *error = NULL;

    graphql_action ("live.graphql",
                    "# @endpoint https://h/graphql\n# @header X-Trace: 1\n"
                    "subscription Orders { orderCreated { id } }\n"
                    "query Q { a }\n",
                    "rest:graphql-collections");
    key (KEY_DOWN);
    key (KEY_DOWN);
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (sent->len, 1);
    ck_assert_str_eq (g_ptr_array_index (sent, 0), "wss://h/graphql");
    ck_assert_str_eq (sent_headers, "X-Trace: 1\nSec-WebSocket-Protocol: graphql-transport-ws\n");
    ck_assert_ptr_null (sent_body);
    ck_assert_int_eq (said->len, 0);

    hear (NULL);
    ck_assert_int_eq (said->len, 1);
    ck_assert_str_eq (g_ptr_array_index (said, 0),
                      "{\"type\": \"connection_init\", \"payload\": {\"X-Trace\": \"1\", "
                      "\"headers\": {\"X-Trace\": \"1\"}}}");
    hear ("{\"type\":\"connection_ack\"}");
    ck_assert_int_eq (said->len, 2);
    ck_assert_str_eq (g_ptr_array_index (said, 1),
                      "{\"id\": \"1\", \"type\": \"subscribe\", \"payload\": {\"query\": "
                      "\"subscription Orders { orderCreated { id } }\", "
                      "\"operationName\": \"Orders\"}}");
    hear ("{\"type\":\"ping\"}");
    ck_assert_int_eq (said->len, 3);
    // the values of an event are offered in the variables
    hear ("{\"id\":\"1\",\"type\":\"next\",\"payload\":{\"data\":{\"orderCreated\":{\"id\":17}}}}");
    ck_assert_str_eq (lsp_asked, "gqlls/responseValues");
    ck_assert_ptr_nonnull (strstr (lsp_params, "orderCreated"));

    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (cancels, 1);
    ck_assert_int_eq (sent->len, 1);
    state = "cancelled";
    respond ();

    // a query beside the next one: neither ends the other
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (sent->len, 2);
    key (KEY_DOWN);
    idle ();
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (cancels, 1);
    ck_assert_int_eq (sent->len, 3);
    ck_assert_str_eq (g_ptr_array_index (sent, 2), "https://h/graphql");
    // the query has its response, the subscription is closed by F5 on it
    state = "complete";
    finished = 2;
    respond ();
    key (KEY_UP);
    idle ();
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (cancels, 2);
    ck_assert_int_eq (sent->len, 3);
    state = "cancelled";
    mc_service_emit ("http", "finished", g_variant_new_parsed ("{'id': <%x>}", (gint64) 2));
    idle ();

    // the server ends the next one: the socket is closed from here
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (sent->len, 4);
    hear ("{\"type\":\"connection_ack\"}");
    hear ("{\"id\":\"1\",\"type\":\"complete\"}");
    ck_assert_int_eq (cancels, 3);
    respond ();
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* Two subscriptions at once: F5 on one opens or closes it alone */
START_TEST (test_graphql_two_subscriptions)
{
    const char *error = NULL;
    int i;

    graphql_action ("two.graphql",
                    "# @endpoint http://h/graphql\nsubscription A { a }\nsubscription B { b }\n",
                    "rest:graphql-collections");
    for (i = 0; i < 2; i++)
    {
        key (KEY_DOWN);
        idle ();
        ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
        idle ();
    }
    ck_assert_int_eq (sent->len, 2);
    ck_assert_int_eq (cancels, 0);
    // the first closed, the second goes on: F5 on it closes it too, and opens nothing
    key (KEY_UP);
    idle ();
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (cancels, 1);
    key (KEY_DOWN);
    idle ();
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:send-request", &error));
    idle ();
    ck_assert_int_eq (cancels, 2);
    ck_assert_int_eq (sent->len, 2);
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

/* The file of the help asked for by F1 in a window with this title; the help itself is not shown */
static char *help_page = NULL;

static gboolean
help_asked (const gchar *group, const gchar *event, gpointer init, gpointer data)
{
    (void) group;
    (void) event;
    (void) init;
    g_free (help_page);
    help_page = g_strdup (((const ev_help_t *) data)->filename);
    return FALSE;
}

static void
ck_help_of (const char *title, const char *file)
{
    ck_assert (mc_event_add (MCEVENT_GROUP_CORE, "help", help_asked, NULL, NULL));
    g_clear_pointer (&help_page, g_free);
    (void) window_titled (title);
    key (KEY_F (1));
    // that of the client, not of the editor
    ck_assert_str_eq (help_page != NULL ? help_page : "none", file);
    g_clear_pointer (&help_page, g_free);
    mc_event_del (MCEVENT_GROUP_CORE, "help", help_asked, NULL);
}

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
    // the page of the help by the row: of a file of http, of one of GraphQL
    ck_help_of ("Collections", "graphql.md");
    key (KEY_HOME);
    ck_help_of ("Collections", "rest.md");
    (void) error;
    g_free (path);
    edit_options.line_state = FALSE;
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* GraphQL > Variables: the block made after the operation of the cursor, the cursor in it; asked
   again, the cursor goes to the block there is */
START_TEST (test_graphql_variables)
{
    // GraphQL > Variables: an empty entry of the operation in the file of variables, the file of
    // queries as it was
    graphql_action ("v.graphql", "query Q { a }\n\nquery R { b }\n", "rest:graphql-variables");
    ck_shown ("|query Q  ");
    ck_file_text ("v.graphql.var", "{\n  \"Q\": {}\n}\n");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* An open subscription is closed by F5 in the window of its variables and by the menu too, and not
   opened once more */
START_TEST (test_graphql_subscription_closed)
{
    const char *error = NULL;

    graphql_action ("live.graphql", "# @endpoint http://h/graphql\nsubscription A { a }\n",
                    "rest:graphql-collections");
    key (KEY_DOWN);
    idle ();
    (void) window_titled ("Variables");
    key (KEY_F (5));
    idle ();
    ck_assert_int_eq (sent->len, 1);
    ck_assert_int_eq (cancels, 0);
    (void) window_titled ("Variables");
    key (KEY_F (5));
    idle ();
    ck_assert_int_eq (sent->len, 1);
    ck_assert_int_eq (cancels, 1);
    state = "cancelled";
    respond ();

    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-run", &error));
    idle ();
    ck_assert_int_eq (sent->len, 2);
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-run", &error));
    idle ();
    ck_assert_int_eq (sent->len, 2);
    ck_assert_int_eq (cancels, 2);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* What gqlls answers the last request; @moved: that of the cursor of the file, moved for it */
static void
lsp_answer (const char *json, gboolean moved)
{
    GVariantDict dict;

    if (moved)
    {
        GList *l;

        // the file in front
        for (l = g_list_last (GROUP (dlg)->widgets); l != NULL; l = g_list_previous (l))
            if (edit_widget_is_editor (CONST_WIDGET (l->data)))
            {
                widget_select (WIDGET (l->data));
                break;
            }
        idle ();
        key (KEY_DOWN);
        idle ();
        ck_assert_str_eq (lsp_asked, "gqlls/typeAt");
    }
    g_variant_dict_init (&dict, NULL);
    g_variant_dict_insert (&dict, "id", "t", (guint64) 7);
    g_variant_dict_insert (&dict, "json", "s", json);
    mc_service_emit ("lsp", "response", g_variant_dict_end (&dict));
    idle ();
}

/* --------------------------------------------------------------------------------------------- */

static const char introspection[] =
    "{\"data\": {\"__schema\": {\"queryType\": {\"name\": \"Query\"}, \"mutationType\": null, "
    "\"subscriptionType\": null, \"types\": ["
    "{\"kind\": \"OBJECT\", \"name\": \"Query\", \"fields\": [{\"name\": \"orders\", \"args\": ["
    "{\"name\": \"first\", \"type\": {\"kind\": \"SCALAR\", \"name\": \"ID\", \"ofType\": null}, "
    "\"defaultValue\": \"10\"}], "
    "\"type\": {\"kind\": \"LIST\", \"name\": null, \"ofType\": {\"kind\": \"OBJECT\", "
    "\"name\": \"Order\", \"ofType\": null}}, \"isDeprecated\": false}]},"
    "{\"kind\": \"OBJECT\", \"name\": \"Order\", \"description\": \"An order\", \"fields\": "
    "[{\"name\": \"id\", \"args\": [], \"type\": {\"kind\": \"SCALAR\", \"name\": \"ID\", "
    "\"ofType\": null}, \"isDeprecated\": false}, {\"name\": \"total\", \"args\": [], "
    "\"type\": {\"kind\": \"SCALAR\", \"name\": \"ID\", \"ofType\": null}, "
    "\"isDeprecated\": false}]},"
    "{\"kind\": \"SCALAR\", \"name\": \"ID\"},"
    "{\"kind\": \"OBJECT\", \"name\": \"__Type\", \"fields\": []}"
    "], \"directives\": []}}}";

/* GraphQL > Schema with none kept: asked, read from the server, kept in the cache with the
   configuration of the language server, shown in the window Schema; Enter on a field puts it into
   the file */
START_TEST (test_graphql_schema)
{
    char *cache = g_build_filename (home, "cache", (char *) NULL);
    char *found = NULL;
    GDir *d;
    const char *name;
    char *root;

    g_setenv ("XDG_CACHE_HOME", cache, TRUE);
    answer ("Update schema", T_ENTER);
    graphql_action ("shop.graphql", shop, "rest:graphql-schema");
    ck_assert (answered ());
    ck_assert_int_eq (sent->len, 1);
    ck_assert_str_eq (g_ptr_array_index (sent, 0), "http://h/graphql");
    ck_assert (strstr (sent_body, "IntrospectionQuery") != NULL);
    ck_assert (strstr (sent_body, "specifiedByURL") != NULL);
    reply = introspection;
    respond ();
    ck_shown ("Schema (3)");
    // when it was read, in the status line
    ck_shown ("schema ");
    ck_shown ("Query");
    ck_shown ("orders");
    ck_shown ("[Order]");
    ck_assert (!shown ("__Type"));

    // kept: the JSON as it came, the configuration of the language server beside it
    root = g_build_filename (cache, "bluerig", "graphql", (char *) NULL);
    d = g_dir_open (root, 0, NULL);
    ck_assert_ptr_nonnull (d);
    while ((name = g_dir_read_name (d)) != NULL)
        if (strlen (name) == 16)
            found = g_build_filename (root, name, ".graphqlrc.yml", (char *) NULL);
    g_dir_close (d);
    ck_assert_ptr_nonnull (found);
    {
        char *text = NULL;

        ck_assert (g_file_get_contents (found, &text, NULL, NULL));
        ck_assert (strstr (text, "schema: ") != NULL);
        ck_assert (strstr (text, "/**/*.{graphql,gql}") != NULL);
        g_free (text);
    }

    // Enter on the field: it goes into the file at the cursor, braces for a type of fields
    key (KEY_DOWN);
    key ('\n');
    idle ();
    ck_shown ("orders {  }# @endpoint");

    // Enter on a type, its fields put in by gqlls: the request, its edits applied
    (void) window_titled ("Schema");
    key (KEY_HOME);
    key ('\n');
    idle ();
    ck_assert_str_eq (lsp_asked, "gqlls/typeEdit");
    {
        GVariantDict dict;

        g_variant_dict_init (&dict, NULL);
        g_variant_dict_insert (&dict, "id", "t", (guint64) 7);
        g_variant_dict_insert (&dict, "json", "s",
                               "{\"edits\": [{\"from\": 0, \"to\": 0, \"text\": \"TYPED \"}]}");
        mc_service_emit ("lsp", "response", g_variant_dict_end (&dict));
        idle ();
    }
    ck_shown ("TYPED orders {  }# @endpoint");
    // F2 and F3: a fragment, a query; F4 the SDL
    (void) window_titled ("Schema");
    g_free (lsp_asked);
    lsp_asked = NULL;
    key (KEY_F (3));
    idle ();
    ck_assert_str_eq (lsp_asked, "gqlls/typeEdit");
    ck_assert_ptr_null (strstr (lsp_params, "'fields':"));
    // on a type, of whatever gives it; on a field of the root, of that field
    ck_assert_ptr_null (strstr (lsp_params, "'field':"));
    key (KEY_HOME);
    key (KEY_DOWN);
    key (KEY_F (3));
    idle ();
    ck_assert_ptr_nonnull (strstr (lsp_params, "'root': <'Query'>"));
    ck_assert_ptr_nonnull (strstr (lsp_params, "'field': <'orders'>"));

    // the cursor of the file in a selection of Order: the tree goes to it, its fields shown
    ck_assert (!shown ("total"));
    lsp_answer ("{\"type\": \"Order\"}", TRUE);
    ck_shown ("total");
    // Space marks a field, the cursor down; Enter puts in those marked
    (void) window_titled ("Schema");
    key (KEY_DOWN);
    key (' ');
    key (' ');
    ck_shown ("* id");
    ck_shown ("* total");
    key ('\n');
    idle ();
    ck_assert_str_eq (lsp_asked, "gqlls/typeEdit");
    ck_assert_ptr_nonnull (strstr (lsp_params, "'type': <'Order'>"));
    ck_assert_ptr_nonnull (strstr (lsp_params, "'fields':"));
    ck_assert_ptr_nonnull (strstr (lsp_params, "'id'"));
    ck_assert_ptr_nonnull (strstr (lsp_params, "'total'"));
    // refused: the marks stay; done: they go
    lsp_answer ("{\"edits\": []}", FALSE);
    ck_shown ("* id");
    (void) window_titled ("Schema");
    key ('\n');
    idle ();
    lsp_answer ("{\"edits\": [{\"from\": 0, \"to\": 0, \"text\": \"MARKED \"}]}", FALSE);
    ck_shown ("MARKED TYPED");
    ck_assert (!shown ("* id"));

    // a field opens to its arguments and to the type it gives; Enter on that goes there
    (void) window_titled ("Schema");
    key (KEY_HOME);
    key (KEY_DOWN);
    ck_shown ("orders()");
    ck_assert (!shown ("first: 10"));
    key (KEY_RIGHT);
    ck_shown ("first: 10");
    ck_shown ("\xe2\x86\x92 Order");
    // an argument is no field to be marked: told so
    key (KEY_DOWN);
    answer ("first is an argument", T_ENTER);
    key (' ');
    ck_assert (answered ());
    ck_assert (!shown ("* first"));
    key (KEY_UP);
    // marked, open or not
    key (' ');
    ck_shown ("* orders");
    key (KEY_UP);
    key (' ');
    ck_assert (!shown ("* orders"));
    key (KEY_DOWN);
    key ('\n');
    idle ();
    key (KEY_DOWN);
    key (' ');
    ck_shown ("* id");
    ck_help_of ("Schema", "graphql.md");

    g_unsetenv ("XDG_CACHE_HOME");
    g_free (found);
    g_free (root);
    g_free (cache);
}
END_TEST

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

/* the window of the variables: those of the operation of the cursor; typed there, they go into the
   block of the operation in the file; F5 there sends it */
START_TEST (test_graphql_variables_window)
{
    edit_arg_t *arg;
    char *path;

    put ("v.graphql",
         "# @endpoint http://h/graphql\n"
         "\n"
         "query Orders($first: Int) { orders(first: $first) { id } }\n"
         "\n"
         "query Other { b }\n");
    put ("v.graphql.var", "{\n  \"Orders\": { \"first\": 5 }\n}\n");
    editor_start ();
    events_publish_runtime_startup ();
    path = g_build_filename (top, "v.graphql", (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    g_free (path);
    idle ();
    ck_shown ("Variables");
    // the cursor into the first operation: its variables
    key (KEY_DOWN);
    key (KEY_DOWN);
    idle ();
    ck_shown ("|query Orders  ");
    ck_shown ("{ \"first\": 5 }");
    // into the other: none
    key (KEY_DOWN);
    key (KEY_DOWN);
    idle ();
    ck_shown ("|query Other  ");
    // typed in the window: into the file of variables, the file of queries as it was
    (void) window_titled ("Variables");
    type ("{\"a\": 1}");
    idle ();
    ck_file_text ("v.graphql.var",
                  "{\n  \"Orders\": { \"first\": 5 },\n  \"Other\": {\"a\": 1}\n}\n");
    // completion: the language server asked, what it offers a list, the one chosen put in
    key (KEY_LEFT);
    type (", ");
    key (XCTRL (' '));
    ck_assert_str_eq (lsp_asked, "gqlls/variables");
    answer ("Variables", T_ENTER);
    {
        GVariantDict d;

        g_variant_dict_init (&d, NULL);
        g_variant_dict_insert (&d, "id", "t", (guint64) 7);
        g_variant_dict_insert (
            &d, "json", "s",
            "[{\"label\": \"b\", \"insertText\": \"\\\"b\\\": \", \"detail\": \"Int\"}]");
        mc_service_emit ("lsp", "response", g_variant_dict_end (&d));
    }
    idle ();
    ck_assert (answered ());
    // no JSON yet: the file as it was; JSON again, kept
    ck_file_text ("v.graphql.var",
                  "{\n  \"Orders\": { \"first\": 5 },\n  \"Other\": {\"a\": 1}\n}\n");
    type ("2");
    idle ();
    ck_file_text ("v.graphql.var",
                  "{\n  \"Orders\": { \"first\": 5 },\n  \"Other\": {\"a\": 1, \"b\": 2}\n}\n");
    // F5 there: the operation sent
    key (KEY_F (5));
    idle ();
    ck_assert_int_eq (sent->len, 1);
    ck_assert (
        strstr (sent_body, "\"operationName\": \"Other\", \"variables\": {\"a\": 1, \"b\": 2}")
        != NULL);
    ck_help_of ("Variables", "graphql.md");
    ck_help_of ("Collections", "graphql.md");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the variables an operation must have come into the window, as gqlls tells them; F5 keeps and
   sends them as they are shown */
START_TEST (test_graphql_variables_filled)
{
    edit_arg_t *arg;
    char *path;

    put ("f.graphql", "# @endpoint http://h/graphql\nquery One($code: ID!) { a }\n");
    editor_start ();
    events_publish_runtime_startup ();
    path = g_build_filename (top, "f.graphql", (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    g_free (path);
    idle ();
    key (KEY_DOWN);
    idle ();
    ck_shown ("|query One  ");
    ck_assert_str_eq (lsp_asked, "gqlls/variablesFill");
    lsp_answer ("{\"variables\": \"{ \\\"code\\\": \\\"\\\" }\"}", FALSE);
    ck_shown ("{ \"code\": \"\" }");
    // looking at an operation writes nothing
    ck_file_text ("f.graphql.var", "");
    key (KEY_F (5));
    idle ();
    ck_assert_int_eq (sent->len, 1);
    ck_assert_ptr_nonnull (strstr (sent_body, "\"variables\": { \"code\": \"\" }"));
    ck_file_text ("f.graphql.var", "{\n  \"One\": { \"code\": \"\" }\n}\n");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* Ctrl-Space where the values are not known: the server asked for them by the user, then offered;
   the values of every response are told to gqlls */
START_TEST (test_graphql_values)
{
    graphql_action (
        "n.graphql",
        "# @endpoint http://h/graphql\nquery Q($c: ID!) { continent(code: $c) { a } }\n",
        "rest:graphql-collections");
    key (KEY_DOWN);
    idle ();
    (void) window_titled ("Variables");
    type ("{\"c\": \"\"}");
    // by a character typed no list is asked for that would be in the way
    ck_assert_ptr_nonnull (strstr (lsp_params, "'asked': <false>"));
    key (KEY_LEFT);
    key (KEY_LEFT);
    key (XCTRL (' '));
    ck_assert_str_eq (lsp_asked, "gqlls/variables");
    ck_assert_ptr_nonnull (strstr (lsp_params, "'asked': <true>"));
    answer ("Variables", T_ENTER);
    lsp_answer ("[{\"label\": \"Ask the server\", \"insertText\": \"\", "
                "\"data\": {\"ask\": \"query Values { x { code } }\"}}]",
                FALSE);
    ck_assert (answered ());
    ck_assert_int_eq (sent->len, 1);
    ck_assert_ptr_nonnull (strstr (sent_body, "query Values { x { code } }"));
    // nothing went in
    ck_shown ("{\"c\": \"\"}");
    reply = "{\"data\": {\"x\": [{\"code\": \"EU\"}]}}";
    respond ();
    ck_assert_str_eq (lsp_asked, "gqlls/responseValues");
    ck_assert_ptr_nonnull (strstr (lsp_params, "query Values"));
    lsp_answer ("{\"types\": 1}", FALSE);
    ck_assert_str_eq (lsp_asked, "gqlls/variables");
    answer ("Variables", T_ENTER);
    lsp_answer ("[{\"label\": \"EU\", \"insertText\": \"EU\", \"detail\": \"Europe\"}]", FALSE);
    ck_assert (answered ());
    ck_shown ("{\"c\": \"EU\"}");
    // the operation itself: its values are kept too
    key (KEY_F (5));
    idle ();
    respond ();
    ck_assert_str_eq (lsp_asked, "gqlls/responseValues");
    ck_assert_ptr_nonnull (strstr (lsp_params, "continent(code: $c)"));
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
    ck_assert_ptr_null (window_kind ("rest.variables", &data));
    path = g_build_filename (top, "w.graphql", (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    g_free (path);
    idle ();
    ck_shown ("|query A  ");

    kind = window_kind ("rest.variables", &data);
    ck_assert_ptr_nonnull (kind);
    ck_assert_int_eq (kind->state (data), MC_EP_WINDOW_OPEN);
    kind->show (data);
    ck_assert_int_eq (kind->state (data), MC_EP_WINDOW_FOCUSED);
    kind->close (data);
    idle ();
    ck_assert_int_eq (kind->state (data), MC_EP_WINDOW_CLOSED);
    key (KEY_DOWN);
    key (KEY_DOWN);
    idle ();
    ck_assert (!shown ("[Variables]"));
    kind->show (data);
    idle ();
    ck_shown ("|query B  ");

    kind = window_kind ("rest.collections", &data);
    ck_assert_ptr_nonnull (kind);
    kind->close (data);
    idle ();
    ck_assert (!shown ("[Collections]"));
    kind->show (data);
    idle ();
    ck_shown ("[Collections]");
    ck_assert_ptr_nonnull (window_kind ("rest.schema", &data));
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
    // the scripts hear of the cursor before the button is up
    idle ();
    event.type = GPM_UP | GPM_SINGLE;
    (void) WIDGET (dlg)->mouse_handler (WIDGET (dlg), &event);
    idle ();
}

/* --------------------------------------------------------------------------------------------- */

/* the window of the variables among the tabs of the row at the bottom: the tabs are on its frame
   too, a click on one goes back */
START_TEST (test_graphql_variables_tabs)
{
    static const edit_tree_ops_t ops = { 0 };
    WEditWindow *other;
    const mc_ep_window_kind_t *kind;
    void *data = NULL;
    int y = 0, x = 0, after = 0;

    graphql_action ("shop.graphql", "query Orders { a }\n", "rest:graphql-variables");
    // alone: its title and the buttons of a window
    ck_shown ("[Variables]");
    // the viewer of the response, a module, is not in the test: another window in its place
    other = EDIT_WINDOW (edit_tree_new ("Response", &ops, NULL));
    edit_window_add (dlg, other);
    edit_dock_add (other, EDIT_DOCK_BOTTOM, 6);
    idle ();
    ck_assert (!shown ("|{}"));
    ck_assert (screen_find ("[ Variables ]", &y, &x));
    click (y, x + 3);
    ck_shown ("|{}");
    ck_shown ("[ Variables ]");
    ck_assert (screen_find ("[ Response ]", &y, &x));
    click (y, x + 3);
    ck_assert (!shown ("|{}"));
    ck_shown ("[ Variables ]");

    // made when the response is there already, it is the first tab all the same
    kind = window_kind ("rest.variables", &data);
    kind->close (data);
    idle ();
    kind->show (data);
    idle ();
    ck_assert (screen_find ("[ Variables ]", &y, &x));
    ck_assert (screen_find ("[ Response ]", &y, &after));
    ck_assert_int_lt (x, after);
}
END_TEST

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

/* the history has the operations by their names, their outcome and their variables; Enter on one
   brings its variables back, not into the file of them */
START_TEST (test_graphql_history)
{
    GVariantDict d;
    GError *error = NULL;

    ck_assert (mc_service_register ("viewer", viewer_call, NULL, &error));
    put ("i.graphql.var", "{\n  \"Orders\": { \"first\": 5 }\n}\n");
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
    ck_assert_ptr_nonnull (strstr (history_text, "{ \"first\": 5 }"));
    // the variables changed since, the cursor in the other operation
    (void) window_titled ("Variables");
    key (KEY_END);
    key (KEY_LEFT);
    key (KEY_LEFT);
    type ("7");
    idle ();
    ck_file_text ("i.graphql.var", "{\n  \"Orders\": { \"first\": 57 }\n}\n");
    click (4, 10);
    ck_shown ("|query B  ");
    g_variant_dict_init (&d, NULL);
    g_variant_dict_insert (&d, "id", "x", history_id);
    g_variant_dict_insert (&d, "line", "x", (gint64) 0);
    mc_service_emit ("viewer", "activate", g_variant_dict_end (&d));
    idle ();
    ck_shown ("|query Orders  ");
    ck_shown ("|{ \"first\": 5 }");
    ck_file_text ("i.graphql.var", "{\n  \"Orders\": { \"first\": 57 }\n}\n");
    // the menu of a script works from a window that is no file too: the operation run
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
    ck_assert_ptr_nonnull (strstr (sent_body, "\"variables\": { \"first\": 5 }"));
    ck_file_text ("i.graphql.var", "{\n  \"Orders\": { \"first\": 5 }\n}\n");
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

/* bluerig -L on a directory without files of queries: a new one with its first lines, the
   collections of the directory, no window of a request */
START_TEST (test_graphql_start)
{
    char *path = g_build_filename (top, "queries.graphql", (char *) NULL);
    edit_arg_t *arg = edit_arg_new (path, 0);
    int i, y = 0, next = 0;

    edit_set_startup_option ("graphql", top);
    dlg = edit_dialog_new ();
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    dlg_init (dlg);
    events_publish_runtime_startup ();
    idle ();
    idle ();
    ck_shown ("# @endpoint http://localhost:4000/graphql");
    ck_shown ("query Example {");
    ck_shown ("Collections");
    ck_shown ("Variables");
    ck_assert (!shown ("[ Send ]"));
    // the menus of the mode alone
    ck_shown ("GraphQL");
    ck_assert (!shown ("HTTP"));
    ck_assert (!shown ("Drawing"));
    ck_assert (!shown ("Format"));
    ck_assert (!shown ("Plugins"));
    // its entries by what they are for, a line between
    key (KEY_F (9));
    for (i = 0; i < 12 && !shown ("Run operation"); i++)
        key (i == 0 ? KEY_DOWN : KEY_RIGHT);
    ck_assert (screen_find ("Copy as cURL", &y, NULL));
    ck_assert (screen_find ("Response view", &next, NULL));
    ck_assert_int_eq (next, y + 2);
    ck_assert (screen_find ("History", &y, NULL));
    ck_assert (screen_find ("Update schema...", &next, NULL));
    ck_assert_int_eq (next, y + 2);
    key (ESC_CHAR);
    // the lines are in the editor only, till they are saved
    ck_file_text ("queries.graphql", "");
    g_free (path);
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

/* GraphQL > Format: the edits of gqlls in one step, the cursor on the word it was on; a file
   changed meanwhile is left alone */
START_TEST (test_graphql_format)
{
    const char *error = NULL;
    int y, x;

    graphql_action ("f.graphql", "query  Q{a{b,\nccc}}\nquery R { d }\n",
                    "rest:graphql-collections");
    key (KEY_DOWN);
    key (KEY_RIGHT);
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-format", &error));
    idle ();
    ck_assert_str_eq (lsp_asked, "gqlls/format");
    lsp_answer ("{\"edits\": [{\"from\": 0, \"to\": 19, \"text\": "
                "\"query Q {\\n  a {\\n    b\\n    ccc\\n  }\\n}\"}]}",
                FALSE);
    ck_shown ("     4      ccc");
    ck_shown ("     7  query R { d }");
    // on the second c, as it was
    ck_shown (" 5     4/8 ");
    // one step back
    ck_assert (screen_find ("Edit", &y, &x));
    click (y, x + 1);
    ck_assert (screen_find ("Undo", &y, &x));
    click (y, x + 1);
    ck_shown ("query  Q{a{b,");

    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-format", &error));
    idle ();
    key ('z');
    lsp_answer ("{\"edits\": [{\"from\": 0, \"to\": 19, \"text\": \"gone\"}]}", FALSE);
    ck_assert (!shown ("gone"));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* GraphQL > Values to variables: the edits of gqlls in the file, the values in its file of
   variables at once; those of the operation, or the one selected */
START_TEST (test_graphql_extract)
{
    const char *error = NULL;
    int i;

    graphql_action ("e.graphql", "query Q { a(n: 5) }\nquery R { b(m: 7) }\n",
                    "rest:graphql-collections");
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-extract", &error));
    idle ();
    ck_assert_str_eq (lsp_asked, "gqlls/extract");
    ck_assert_ptr_null (strstr (lsp_params, "'range':"));
    lsp_answer ("{\"edits\": [{\"from\": 15, \"to\": 16, \"text\": \"$n\"}, "
                "{\"from\": 7, \"to\": 7, \"text\": \"($n: Int)\"}], "
                "\"variables\": {\"operation\": \"Q\", \"text\": \"{ \\\"n\\\": 5 }\"}}",
                FALSE);
    ck_shown ("query Q($n: Int) { a(n: $n) }");
    ck_file_text ("e.graphql.var", "{\n  \"Q\": { \"n\": 5 }\n}\n");

    // the 7 of the next, marked: a value is no operation, it is of that around it
    key (KEY_DOWN);
    key (KEY_HOME);
    for (i = 0; i < 15; i++)
        key (KEY_RIGHT);
    key (KEY_F (3));
    key (KEY_RIGHT);
    key (KEY_F (3));
    idle ();
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-extract", &error));
    idle ();
    ck_assert_ptr_nonnull (strstr (lsp_params, "'from': <int64 45>"));
    ck_assert_ptr_nonnull (strstr (lsp_params, "'to': <int64 46>"));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* GraphQL > Rename: what is there asked of gqlls, then the name of the user; the file of the
   cursor, one of the disk and the file of variables changed together, or none of them when a file
   open beside has something to save */
START_TEST (test_graphql_rename)
{
    static const char named[] = "{\"kind\": \"fragment\", \"name\": \"F\"}";
    const char *error = NULL;
    edit_arg_t *arg;
    char *path, *beside, *text;

    put ("z.graphql", "fragment F on T { a }\n");
    graphql_action ("n.graphql", "query Q($x: Int) { a { ...F } }\n", "rest:graphql-collections");
    put ("n.graphql.var", "{\n  \"Q\": { \"x\": 1 }\n}\n");
    path = g_build_filename (top, "n.graphql", (char *) NULL);
    beside = g_build_filename (top, "z.graphql", (char *) NULL);

    // a fragment: this file and the other, both on the disk
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-rename", &error));
    idle ();
    ck_assert_str_eq (lsp_asked, "gqlls/rename");
    ck_assert_ptr_null (strstr (lsp_params, "newName"));
    answer ("The new name of the fragment F:",
            "\x15"
            "New" T_ENTER);
    lsp_answer (named, FALSE);
    ck_assert (answered ());
    ck_assert_ptr_nonnull (strstr (lsp_params, "New"));
    text = g_strdup_printf (
        "{\"kind\": \"fragment\", \"name\": \"F\", \"operation\": \"\", \"files\": ["
        "{\"path\": \"%s\", \"open\": true, \"edits\": [{\"from\": 26, \"to\": 27, \"text\": "
        "\"New\"}]}, "
        "{\"path\": \"%s\", \"open\": false, \"edits\": [{\"from\": 9, \"to\": 10, \"text\": "
        "\"New\"}]}]}",
        path, beside);
    lsp_answer (text, FALSE);
    g_free (text);
    ck_file_text ("n.graphql", "query Q($x: Int) { a { ...New } }\n");
    ck_file_text ("z.graphql", "fragment New on T { a }\n");

    // a variable: its key too
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-rename", &error));
    idle ();
    answer ("The new name of the variable x:",
            "\x15"
            "y" T_ENTER);
    lsp_answer ("{\"kind\": \"variable\", \"name\": \"x\"}", FALSE);
    text = g_strdup_printf (
        "{\"kind\": \"variable\", \"name\": \"x\", \"operation\": \"Q\", "
        "\"variables\": \"{ \\\"y\\\": 1 }\", \"files\": [{\"path\": \"%s\", \"open\": true, "
        "\"edits\": [{\"from\": 9, \"to\": 10, \"text\": \"y\"}]}]}",
        path);
    lsp_answer (text, FALSE);
    g_free (text);
    ck_file_text ("n.graphql", "query Q($y: Int) { a { ...New } }\n");
    ck_file_text ("n.graphql.var", "{\n  \"Q\": { \"y\": 1 }\n}\n");

    // the other open, a letter typed in it: nothing is renamed
    arg = edit_arg_new (beside, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    idle ();
    key ('#');
    idle ();
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    idle ();
    ck_assert (mc_runtime_plugins_invoke_action ("lua", "editor", "rest:graphql-rename", &error));
    idle ();
    answer ("The new name of the fragment New:",
            "\x15"
            "Z" T_ENTER);
    lsp_answer ("{\"kind\": \"fragment\", \"name\": \"New\"}", FALSE);
    answer ("z.graphql has changes not saved: save it", T_ENTER);
    text = g_strdup_printf (
        "{\"kind\": \"fragment\", \"name\": \"New\", \"operation\": \"\", \"files\": ["
        "{\"path\": \"%s\", \"open\": true, \"edits\": [{\"from\": 26, \"to\": 29, \"text\": "
        "\"Z\"}]}, "
        "{\"path\": \"%s\", \"open\": true, \"edits\": [{\"from\": 10, \"to\": 13, \"text\": "
        "\"Z\"}]}]}",
        path, beside);
    lsp_answer (text, FALSE);
    g_free (text);
    ck_assert (answered ());
    ck_file_text ("n.graphql", "query Q($y: Int) { a { ...New } }\n");
    ck_file_text ("z.graphql", "fragment New on T { a }\n");
    g_free (path);
    g_free (beside);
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
    tcase_add_test (tc_core, test_graphql_subscription);
    tcase_add_test (tc_core, test_graphql_subscription_closed);
    tcase_add_test (tc_core, test_graphql_two_subscriptions);
    tcase_add_test (tc_core, test_graphql_missing_fragment);
    tcase_add_test (tc_core, test_graphql_block_line);
    tcase_add_test (tc_core, test_graphql_tree);
    tcase_add_test (tc_core, test_graphql_layout);
    tcase_add_test (tc_core, test_graphql_variables);
    tcase_add_test (tc_core, test_graphql_schema);
    tcase_add_test (tc_core, test_graphql_environment);
    tcase_add_test (tc_core, test_graphql_variables_window);
    tcase_add_test (tc_core, test_graphql_variables_filled);
    tcase_add_test (tc_core, test_graphql_values);
    tcase_add_test (tc_core, test_graphql_windows);
    tcase_add_test (tc_core, test_graphql_variables_tabs);
    tcase_add_test (tc_core, test_graphql_tree_typed);
    tcase_add_test (tc_core, test_graphql_history);
    tcase_add_test (tc_core, test_offers_left);
    tcase_add_test (tc_core, test_graphql_start);
    tcase_add_test (tc_core, test_graphql_first_click);
    tcase_add_test (tc_core, test_graphql_format);
    tcase_add_test (tc_core, test_graphql_extract);
    tcase_add_test (tc_core, test_graphql_rename);
    tcase_add_test (tc_core, test_graphql_new_collection);

    return mctest_run_all (tc_core);
}
