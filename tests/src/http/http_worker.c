/*
   The http plugin: the checks of a request and the thread of libcurl, against a server of the
   test on 127.0.0.1.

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

#include <config.h>

/* -Dassert=false sets G_DISABLE_ASSERT in config.h: g_test_init () would then end the test and
   g_assert () check nothing */
#undef G_DISABLE_ASSERT

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include <glib.h>

#include "lib/global.h"
#include "lib/tty/key.h"
#include "lib/plugin-service.h"

#include "src/plugins/http/http-curl.h"
#include "src/plugins/http/http-request.h"
#include "src/plugins/http/http-worker.h"

/* --------------------------------------------------------------------------------------------- */
/* What the program gives the plugin: the loop of the editor is the test's */
/* --------------------------------------------------------------------------------------------- */

static int channel_fd = -1;
static select_fn channel_fn = NULL;
static void *channel_info = NULL;

void
add_select_channel (int fd, select_fn callback, void *info)
{
    channel_fd = fd;
    channel_fn = callback;
    channel_info = info;
}

void
delete_select_channel (int fd)
{
    g_assert_cmpint (fd, ==, channel_fd);
    channel_fd = -1;
    channel_fn = NULL;
}

GQuark
mc_service_error_quark (void)
{
    return g_quark_from_static_string ("mc-service-error-quark");
}

/* --------------------------------------------------------------------------------------------- */
/* The server */
/* --------------------------------------------------------------------------------------------- */

static int server_fd = -1;
static int server_port = 0;
static int stop_fds[2] = { -1, -1 };  // readable once the server has to end

static void
send_all (int fd, const char *data, size_t len)
{
    while (len != 0)
    {
        const ssize_t n = send (fd, data, len, MSG_NOSIGNAL);

        if (n <= 0)
            return;
        data += n;
        len -= (size_t) n;
    }
}

static void
respond (int fd, int status, const char *body, size_t len)
{
    char *head = g_strdup_printf ("HTTP/1.1 %d X\r\nContent-Length: %zu\r\nX-Test: \033[31mred\r\n"
                                  "Connection: close\r\n\r\n",
                                  status, len);

    send_all (fd, head, strlen (head));
    send_all (fd, body, len);
    g_free (head);
}

static gpointer
server_connection (gpointer data)
{
    const int fd = GPOINTER_TO_INT (data);
    GString *request = g_string_new (NULL);
    char buf[4096];
    const char *end;

    // the head, and the body Content-Length says
    while ((end = strstr (request->str, "\r\n\r\n")) == NULL)
    {
        const ssize_t n = recv (fd, buf, sizeof (buf), 0);

        if (n <= 0)
            goto done;
        g_string_append_len (request, buf, n);
    }
    {
        const char *cl = g_strstr_len (request->str, end - request->str, "Content-Length: ");
        const gsize want = (gsize) (end - request->str) + 4 + (cl != NULL ? atoi (cl + 16) : 0);

        while (request->len < want)
        {
            const ssize_t n = recv (fd, buf, sizeof (buf), 0);

            if (n <= 0)
                goto done;
            g_string_append_len (request, buf, n);
        }
    }

    if (strstr (request->str, " /ok ") != NULL)
        respond (fd, 200, "hello", 5);
    else if (strstr (request->str, " /missing ") != NULL)
        respond (fd, 404, "no", 2);
    else if (strstr (request->str, " /echo ") != NULL)
        respond (fd, 200, request->str, request->len);
    else if (strstr (request->str, " /big ") != NULL)
    {
        char *big = g_strnfill (2000, 'x');

        respond (fd, 200, big, 2000);
        g_free (big);
    }
    else if (strstr (request->str, " /slow ") != NULL)
    {
        struct pollfd p = { .fd = stop_fds[0], .events = POLLIN };

        (void) poll (&p, 1, 20000);
        respond (fd, 200, "late", 4);
    }
    else
        respond (fd, 400, "", 0);

done:
    g_string_free (request, TRUE);
    close (fd);
    return NULL;
}

static gpointer
server_thread (gpointer data)
{
    (void) data;
    for (;;)
    {
        const int fd = accept (server_fd, NULL, NULL);

        if (fd < 0)
            return NULL;
        g_thread_unref (g_thread_new ("conn", server_connection, GINT_TO_POINTER (fd)));
    }
}

static void
server_start (void)
{
    struct sockaddr_in addr;
    socklen_t len = sizeof (addr);

    g_assert_cmpint (pipe (stop_fds), ==, 0);
    server_fd = socket (AF_INET, SOCK_STREAM, 0);
    g_assert_cmpint (server_fd, >=, 0);
    memset (&addr, 0, sizeof (addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
    g_assert_cmpint (bind (server_fd, (struct sockaddr *) &addr, sizeof (addr)), ==, 0);
    g_assert_cmpint (listen (server_fd, 16), ==, 0);
    g_assert_cmpint (getsockname (server_fd, (struct sockaddr *) &addr, &len), ==, 0);
    server_port = ntohs (addr.sin_port);
    g_thread_unref (g_thread_new ("server", server_thread, NULL));
}

/* A port nobody listens on */
static int
closed_port (void)
{
    struct sockaddr_in addr;
    socklen_t len = sizeof (addr);
    const int fd = socket (AF_INET, SOCK_STREAM, 0);
    int port;

    memset (&addr, 0, sizeof (addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl (INADDR_LOOPBACK);
    g_assert_cmpint (bind (fd, (struct sockaddr *) &addr, sizeof (addr)), ==, 0);
    g_assert_cmpint (getsockname (fd, (struct sockaddr *) &addr, &len), ==, 0);
    port = ntohs (addr.sin_port);
    close (fd);
    return port;
}

/* --------------------------------------------------------------------------------------------- */
/* The editor's side */
/* --------------------------------------------------------------------------------------------- */

static const http_curl_t *curl = NULL;
static GPtrArray *ended = NULL;  // http_done_t
static int wakeups = 0;

static void
on_done (GPtrArray *done, void *data)
{
    guint i;

    (void) data;
    wakeups++;
    for (i = 0; i < done->len; i++)
        g_ptr_array_add (ended, g_ptr_array_index (done, i));
    g_ptr_array_set_free_func (done, NULL);
    g_ptr_array_free (done, TRUE);
}

/* Run the loop of the editor until @count requests have ended; FALSE when they have not in
   @ms */
static gboolean
wait_ended (guint count, int ms)
{
    const gint64 until = g_get_monotonic_time () + (gint64) ms * 1000;

    while (ended->len < count && g_get_monotonic_time () < until)
    {
        struct pollfd p = { .fd = channel_fd, .events = POLLIN };

        if (poll (&p, 1, 50) > 0)
            channel_fn (channel_fd, channel_info);
    }
    return ended->len >= count;
}

static http_request_t *
request_of (GVariant *args)
{
    GError *error = NULL;
    http_request_t *request;

    g_variant_ref_sink (args);
    request = http_request_new (args, NULL, &error);
    g_variant_unref (args);
    g_assert_no_error (error);
    return request;
}

static http_request_t *
get (const char *path)
{
    char *url = g_strdup_printf ("http://127.0.0.1:%d%s", server_port, path);
    http_request_t *request =
        request_of (g_variant_new_parsed ("{'method': <'GET'>, 'url': <%s>}", url));

    g_free (url);
    return request;
}

static http_done_t *
ended_of (guint64 id)
{
    guint i;

    for (i = 0; i < ended->len; i++)
    {
        http_done_t *d = (http_done_t *) g_ptr_array_index (ended, i);

        if (d->id == id)
            return d;
    }
    g_assert_not_reached ();
    return NULL;
}

static const char *
header_of (const http_response_t *r, const char *name)
{
    guint i;

    for (i = 0; i < r->headers->len; i++)
    {
        const http_header_t *h = (const http_header_t *) g_ptr_array_index (r->headers, i);

        if (g_ascii_strcasecmp (h->name, name) == 0)
            return h->value;
    }
    return NULL;
}

/* --------------------------------------------------------------------------------------------- */
/* The checks of a request */
/* --------------------------------------------------------------------------------------------- */

static void
expect_invalid (const char *text, const char *what)
{
    GError *error = NULL;
    GVariant *args = g_variant_ref_sink (g_variant_new_parsed (text));
    http_request_t *request = http_request_new (args, NULL, &error);

    g_assert_null (request);
    g_assert_error (error, MC_SERVICE_ERROR, MC_SERVICE_ERROR_ARGS);
    g_assert_nonnull (strstr (error->message, what));
    g_error_free (error);
    g_variant_unref (args);
}

static void
test_request_checks (void)
{
    http_request_t *request;
    const char *session_key[] = { "session", NULL };
    GError *error = NULL;
    GVariant *args;
    gsize len;
    const char *data;

    expect_invalid ("{'url': <'http://h/'>}", "method");
    expect_invalid ("{'method': <'G T'>, 'url': <'http://h/'>}", "method");
    expect_invalid ("{'method': <'GET'>, 'url': <'ftp://h/'>}", "url");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://user:pw@h/'>}", "url");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/a b'>}", "url");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/\\r\\nX: y'>}", "url");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/'>, 'proxy': <true>}",
                    "no option proxy");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/'>, "
                    "'headers': <[<{'name': <'X'>, 'value': <'a\\r\\nB: c'>}>]>}",
                    "control");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/'>, "
                    "'headers': <[<{'name': <'Content-Length'>, 'value': <'3'>}>]>}",
                    "transport");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/'>, "
                    "'headers': <[<{'name': <'Bad Name'>, 'value': <'x'>}>]>}",
                    "no name");
    expect_invalid ("{'method': <'HEAD'>, 'url': <'http://h/'>, 'body': <'x'>}", "HEAD");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/'>, 'timeout_ms': <int64 0>}",
                    "timeout_ms");
    expect_invalid ("{'method': <'GET'>, 'url': <'http://h/'>, 'http_version': <'3'>}",
                    "http_version");

    // the key of the caller, headers as Lua gives them, a body of bytes with a zero
    args = g_variant_ref_sink (g_variant_new_parsed (
        "{'session': <'t'>, 'method': <'PUT'>, 'url': <'HTTPS://h:8443/p?q#f'>, "
        "'headers': <[<{'name': <'X-A'>, 'value': <''>}>]>, 'body': <[byte 0x61, 0x00, 0x62]>, "
        "'http_version': <'HTTP/1.1'>}"));
    request = http_request_new (args, session_key, &error);
    g_assert_no_error (error);
    g_assert_cmpuint (request->headers->len, ==, 1);
    data = g_bytes_get_data (request->body, &len);
    g_assert_cmpuint (len, ==, 3);
    g_assert_cmpint (memcmp (data, "a\0b", 3), ==, 0);
    g_assert_cmpint (request->http_version, ==, HTTP_CURL_HTTP_VERSION_1_1);
    http_request_free (request);
    g_variant_unref (args);

    // an empty table of Lua: no headers
    request = request_of (
        g_variant_new_parsed ("{'method': <'GET'>, 'url': <'http://h/'>, 'headers': <@a{sv} {}>}"));
    g_assert_cmpuint (request->headers->len, ==, 0);
    g_assert_cmpint (request->timeout_ms, ==, HTTP_TIMEOUT_MS);
    http_request_free (request);
}

static void
test_text_clean (void)
{
    char *s;

    const char *text = "a\033[31mb\tc\xff\xc2\x9b";

    s = http_text_clean (text, strlen (text));
    g_assert_cmpstr (s, ==, "a\\x1B[31mb\tc\\xFF\\x9B");
    g_free (s);
}

/* --------------------------------------------------------------------------------------------- */
/* The thread */
/* --------------------------------------------------------------------------------------------- */

static void
test_get (void)
{
    http_worker_t *worker = http_worker_new (curl, on_done, NULL, NULL);
    http_done_t *d;
    guint i;

    http_worker_start (worker, 1, get ("/ok"));
    http_worker_start (worker, 2, get ("/missing"));
    g_assert_true (wait_ended (2, 10000));

    d = ended_of (1);
    g_assert_cmpint (d->response->state, ==, HTTP_STATE_COMPLETE);
    g_assert_cmpint (d->response->status, ==, 200);
    g_assert_cmpuint (d->response->body->len, ==, 5);
    g_assert_cmpint (memcmp (d->response->body->data, "hello", 5), ==, 0);
    g_assert_cmpint (d->response->http_version, ==, 11);
    // what the server sends to the terminal comes as text
    g_assert_cmpstr (header_of (d->response, "X-Test"), ==, "\\x1B[31mred");
    // 404 is a response: complete
    d = ended_of (2);
    g_assert_cmpint (d->response->state, ==, HTTP_STATE_COMPLETE);
    g_assert_cmpint (d->response->status, ==, 404);
    g_ptr_array_set_size (ended, 0);

    // many at once: one byte of the pipe may tell of several
    wakeups = 0;
    for (i = 10; i < 18; i++)
        http_worker_start (worker, i, get ("/ok"));
    g_assert_true (wait_ended (8, 10000));
    g_assert_cmpint (wakeups, <=, 8);
    g_ptr_array_set_size (ended, 0);

    http_worker_free (worker);
}

static void
test_post (void)
{
    http_worker_t *worker = http_worker_new (curl, on_done, NULL, NULL);
    char *url = g_strdup_printf ("http://127.0.0.1:%d/echo", server_port);
    const http_response_t *r;
    char *echo;

    http_worker_start (
        worker, 1,
        request_of (g_variant_new_parsed ("{'method': <'POST'>, 'url': <%s>, 'body': <'a=1'>, "
                                          "'headers': <[<{'name': <'X-T'>, 'value': <'y'>}>]>}",
                                          url)));
    g_assert_true (wait_ended (1, 10000));
    r = ended_of (1)->response;
    g_assert_cmpint (r->status, ==, 200);
    echo = g_strndup ((const char *) r->body->data, r->body->len);
    g_assert_true (g_str_has_prefix (echo, "POST /echo HTTP/1.1\r\n"));
    g_assert_nonnull (strstr (echo, "\r\nContent-Length: 3\r\n"));
    g_assert_nonnull (strstr (echo, "\r\nX-T: y\r\n"));
    g_assert_true (g_str_has_suffix (echo, "\r\n\r\na=1"));
    // nothing of libcurl's own the request did not ask for
    g_assert_null (strstr (echo, "Content-Type"));
    g_assert_null (strstr (echo, "Expect"));
    g_free (echo);
    g_ptr_array_set_size (ended, 0);

    g_free (url);
    http_worker_free (worker);
}

static void
test_errors (void)
{
    http_worker_t *worker = http_worker_new (curl, on_done, NULL, NULL);
    char *url = g_strdup_printf ("http://127.0.0.1:%d/big", server_port);
    char *refused = g_strdup_printf ("http://127.0.0.1:%d/", closed_port ());
    const http_response_t *r;

    http_worker_start (
        worker, 1,
        request_of (g_variant_new_parsed (
            "{'method': <'GET'>, 'url': <%s>, 'max_response_bytes': <int64 1000>}", url)));
    http_worker_start (
        worker, 2, request_of (g_variant_new_parsed ("{'method': <'GET'>, 'url': <%s>}", refused)));
    g_assert_true (wait_ended (2, 10000));

    // not the whole body: no complete
    r = ended_of (1)->response;
    g_assert_cmpint (r->state, ==, HTTP_STATE_ERROR);
    g_assert_cmpstr (r->error_kind, ==, "limit");
    g_assert_cmpuint (r->body->len, <=, 1000);
    r = ended_of (2)->response;
    g_assert_cmpint (r->state, ==, HTTP_STATE_ERROR);
    g_assert_cmpstr (r->error_kind, ==, "connect");
    g_assert_nonnull (r->error);
    g_ptr_array_set_size (ended, 0);

    g_free (refused);
    g_free (url);
    http_worker_free (worker);
}

static void
test_cancel (void)
{
    http_worker_t *worker = http_worker_new (curl, on_done, NULL, NULL);
    gint64 start;

    http_worker_start (worker, 1, get ("/slow"));
    // the server has it, waiting
    g_assert_false (wait_ended (1, 300));
    start = g_get_monotonic_time ();
    http_worker_cancel (worker, 1);
    g_assert_true (wait_ended (1, 5000));
    g_assert_cmpint (g_get_monotonic_time () - start, <, 2 * G_USEC_PER_SEC);
    g_assert_cmpint (ended_of (1)->response->state, ==, HTTP_STATE_CANCELLED);
    // a cancel after the end changes nothing, and nothing more comes
    http_worker_cancel (worker, 1);
    g_assert_false (wait_ended (2, 300));
    g_ptr_array_set_size (ended, 0);

    // the end of the editor while a request runs: no wait for the server
    http_worker_start (worker, 2, get ("/slow"));
    g_assert_false (wait_ended (1, 300));
    start = g_get_monotonic_time ();
    http_worker_free (worker);
    g_assert_cmpint (g_get_monotonic_time () - start, <, 2 * G_USEC_PER_SEC);
    g_assert_cmpint (channel_fd, ==, -1);
    // what ended in the end is dropped, not told
    g_assert_cmpuint (ended->len, ==, 0);
}

/* --------------------------------------------------------------------------------------------- */

int
main (int argc, char **argv)
{
    char *error = NULL;
    int result;

    g_test_init (&argc, &argv, NULL);
    g_test_add_func ("/http/request-checks", test_request_checks);
    g_test_add_func ("/http/text-clean", test_text_clean);

    curl = http_curl_load (&error);
    if (curl == NULL)
    {
        g_test_message ("no libcurl, the transfers are not checked: %s", error);
        g_free (error);
    }
    else
    {
        ended = g_ptr_array_new_with_free_func (http_done_free);
        server_start ();
        g_test_add_func ("/http/get", test_get);
        g_test_add_func ("/http/post", test_post);
        g_test_add_func ("/http/errors", test_errors);
        g_test_add_func ("/http/cancel", test_cancel);
    }

    result = g_test_run ();

    if (stop_fds[1] >= 0)
    {
        // the server's connections that wait end
        (void) write (stop_fds[1], "x", 1);
        shutdown (server_fd, SHUT_RDWR);
        close (server_fd);
    }
    if (ended != NULL)
        g_ptr_array_free (ended, TRUE);
    return result;
}
