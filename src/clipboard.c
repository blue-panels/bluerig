/*
   Util for external clipboard.

   Copyright (C) 2009-2025
   Free Software Foundation, Inc.
   Copyright (C) 2026
   Ilia Maslakov <il.smind@gmail.com>

   Written by:
   Ilia Maslakov <il.smind@gmail.com>, 2010.
   Andrew Borodin <aborodin@vmail.ru>, 2014.
   Ilia Maslakov <il.smind@gmail.com>, 2026

   This file is part of bluerig,
   a text editor based on GNU Midnight Commander.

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

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>

#include "lib/global.h"
#include "lib/fileloc.h"
#include "lib/mcconfig.h"
#include "lib/util.h"
#include "lib/event.h"
#include "lib/strutil.h"  // str_isutf8()

#include "src/execute.h"

#include "clipboard.h"

/*** global variables ****************************************************************************/

/* path to X clipboard utility */
char *clipboard_store_path = NULL;
char *clipboard_paste_path = NULL;

/* Send the copied text to the terminal by OSC 52 */
gboolean clipboard_osc52 = FALSE;
char *clipboard_shared_file = NULL;

/*** file scope macro definitions ****************************************************************/

/* The longest OSC 52 payload (base64) sent, as xterm takes; a longer text is not sent at all */
#define CLIP_OSC52_MAX_PAYLOAD 100000

/* The mark of a column block in a clipfile without info, see VERTICAL_MAGIC of the editor */
#define CLIP_VERTICAL_MAGIC     "\1\1\1\1\n"
#define CLIP_VERTICAL_MAGIC_LEN 5

/*** file scope type declarations ****************************************************************/

/*** forward declarations (file scope functions) *************************************************/

/*** file scope variables ************************************************************************/

static const int clip_open_flags = O_CREAT | O_WRONLY | O_TRUNC | O_BINARY;
static const mode_t clip_open_mode = S_IRUSR | S_IWUSR;

/* --------------------------------------------------------------------------------------------- */
/*** file scope functions ************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* The info is next to the real file: programs that share the clipfile by a symlink share it */
static char *
clip_info_path (const char *clip_path)
{
    char real[MC_MAXPATHLEN];

    if (mc_realpath (clip_path, real) != NULL)
        return g_strconcat (real, CLIP_INFO_SUFFIX, (char *) NULL);
    return g_strconcat (clip_path, CLIP_INFO_SUFFIX, (char *) NULL);
}

/* --------------------------------------------------------------------------------------------- */

/* The text of the clipfile as the terminal wants it: UTF-8, without the mark of a column block */
static char *
clip_text_for_terminal (const char *clip_path, gsize *len)
{
    char *data;
    char digest[CLIP_DIGEST_LEN + 1];
    char codeset[CLIP_CODESET_MAX + 1];
    gboolean vertical;

    if (!g_file_get_contents (clip_path, &data, len, NULL))
        return NULL;

    if (clipboard_info_read (clip_path, digest, &vertical, codeset))
    {
        char *sum;

        sum = g_compute_checksum_for_data (CLIP_DIGEST_TYPE, (const guchar *) data, *len);
        if (strcmp (sum, digest) == 0 && codeset[0] != '\0' && !str_isutf8 (codeset))
        {
            char *utf8;
            gsize utf8_len;

            utf8 = g_convert_with_fallback (data, (gssize) *len, "UTF-8", codeset, "?", NULL,
                                            &utf8_len, NULL);
            if (utf8 != NULL)
            {
                g_free (data);
                data = utf8;
                *len = utf8_len;
            }
        }
        g_free (sum);
    }
    else if (*len >= CLIP_VERTICAL_MAGIC_LEN
             && memcmp (data, CLIP_VERTICAL_MAGIC, CLIP_VERTICAL_MAGIC_LEN) == 0)
    {
        *len -= CLIP_VERTICAL_MAGIC_LEN;
        memmove (data, data + CLIP_VERTICAL_MAGIC_LEN, *len);
    }

    return data;
}

/* --------------------------------------------------------------------------------------------- */

/* Put the text of the clipfile on the clipboard of the terminal */
static void
clip_send_osc52 (const char *clip_path)
{
    char *seq;

    // the xterm-like terminals; the Linux console has no OSC 52 and may show it as text
    if (!mc_global.tty.xterm_flag)
        return;

    seq = clipboard_osc52_from_file (clip_path);
    if (seq != NULL)
    {
        fputs (seq, stdout);
        fflush (stdout);
        g_free (seq);
    }
}

/* --------------------------------------------------------------------------------------------- */

/* A shared clipboard may have an unrelated .info file beside it. Only recognized clipboard
   metadata may be overwritten or removed. */
static gboolean
clip_info_is_ours (const char *path)
{
    char *data = NULL;
    gsize i;
    gboolean ok;

    if (!g_file_test (path, G_FILE_TEST_EXISTS))
        return TRUE;
    if (!g_file_test (path, G_FILE_TEST_IS_REGULAR)
        || !g_file_get_contents (path, &data, NULL, NULL))
        return FALSE;

    for (i = 0; i < CLIP_DIGEST_LEN && g_ascii_isxdigit (data[i]); i++)
        ;
    ok = i == CLIP_DIGEST_LEN
        && (g_str_has_prefix (data + i, " column ") || g_str_has_prefix (data + i, " text "));
    g_free (data);
    return ok;
}

/* --------------------------------------------------------------------------------------------- */

/* The clipfile was replaced by text from outside the editor: its info no longer applies */
static void
clip_info_drop_home (void)
{
    char *fname;

    fname = clipboard_file_path ();
    clipboard_info_drop (fname);
    g_free (fname);
}

/* --------------------------------------------------------------------------------------------- */

/* The text as a terminal may give it back: LF line breaks, no control bytes but the tab, no blanks
   at the end of a line and no line breaks at the end of the text */
static GString *
clip_paste_normalize (const char *text, size_t len)
{
    GString *out;
    size_t i;

    out = g_string_sized_new (len);
    for (i = 0; i < len; i++)
    {
        char c = text[i];

        if (c == '\r')
        {
            if (i + 1 < len && text[i + 1] == '\n')
                continue;
            c = '\n';
        }
        else if (c != '\n' && c != '\t' && ((unsigned char) c < 0x20 || c == 0x7f))
            continue;

        if (c == '\n')
            while (out->len != 0
                   && (out->str[out->len - 1] == ' ' || out->str[out->len - 1] == '\t'))
                g_string_truncate (out, out->len - 1);
        g_string_append_c (out, c);
    }
    while (out->len != 0
           && (out->str[out->len - 1] == ' ' || out->str[out->len - 1] == '\t'
               || out->str[out->len - 1] == '\n'))
        g_string_truncate (out, out->len - 1);

    return out;
}

/* --------------------------------------------------------------------------------------------- */
/*** public functions ****************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/**
 * Check that the path is absolute, its parent directory exists and the file is either regular or
 * absent. Writing to a FIFO could block the editor.
 */

gboolean
clipboard_file_is_usable (const char *path)
{
    char *dir;
    gboolean ok;

    if (path == NULL || !g_path_is_absolute (path))
        return FALSE;

    dir = g_path_get_dirname (path);
    ok = g_file_test (dir, G_FILE_TEST_IS_DIR)
        && (!g_file_test (path, G_FILE_TEST_EXISTS) || g_file_test (path, G_FILE_TEST_IS_REGULAR));
    g_free (dir);
    return ok;
}

/* --------------------------------------------------------------------------------------------- */

/**
 * Get the shared clipboard path if usable, otherwise the default path.
 */

char *
clipboard_file_path (void)
{
    if (clipboard_file_is_usable (clipboard_shared_file))
        return g_strdup (clipboard_shared_file);
    return mc_config_get_full_path (EDIT_HOME_CLIP_FILE);
}

/* --------------------------------------------------------------------------------------------- */

/**
 * Parse the user data directory from the English output of mcommander --datadir-info and build the
 * clipboard path.
 *
 * @return the path, or NULL when the text has no such directory
 */

char *
clipboard_file_of_datadirs (const char *text)
{
    static const char label[] = "Data directory:";
    const char *user = strstr (text, "[User data]");
    const char *line = user != NULL ? strstr (user, label) : NULL;
    const char *end;
    char *dir, *path = NULL;

    if (line == NULL)
        return NULL;
    line += sizeof (label) - 1;
    end = strchr (line, '\n');
    dir = g_strstrip (end != NULL ? g_strndup (line, (gsize) (end - line)) : g_strdup (line));
    if (g_path_is_absolute (dir))
        path = g_build_filename (dir, "mcedit", "mcedit.clip", (char *) NULL);
    g_free (dir);
    return path;
}

/* --------------------------------------------------------------------------------------------- */

/**
 * Get the clipboard path from mcommander and create its parent directory if needed.
 *
 * @return the clipboard path, or NULL on failure
 */

char *
clipboard_file_of_mcommander (void)
{
    char *argv[] = { (char *) "mcommander", (char *) "--datadir-info", NULL };
    char **env = g_environ_setenv (g_get_environ (), "LC_ALL", "C", TRUE);
    char *text = NULL, *path = NULL;

    if (g_spawn_sync (NULL, argv, env, G_SPAWN_SEARCH_PATH | G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL,
                      &text, NULL, NULL, NULL)
        && text != NULL)
        path = clipboard_file_of_datadirs (text);
    if (path != NULL)
    {
        char *dir = g_path_get_dirname (path);

        if (g_mkdir_with_parents (dir, 0700) != 0)
            g_clear_pointer (&path, g_free);
        g_free (dir);
    }
    g_free (text);
    g_strfreev (env);
    return path;
}

/* --------------------------------------------------------------------------------------------- */

/**
 * The OSC 52 sequence that puts @text on the clipboard of the terminal.
 *
 * @return the sequence, or NULL when the text is too long for it
 */

char *
clipboard_osc52_sequence (const char *text, size_t len)
{
    char *b64, *seq;

    if ((len + 2) / 3 * 4 > CLIP_OSC52_MAX_PAYLOAD)
        return NULL;

    b64 = g_base64_encode ((const guchar *) text, len);
    seq = g_strconcat (ESC_STR "]52;c;", b64, ESC_STR "\\", (char *) NULL);
    g_free (b64);

    return seq;
}

/* --------------------------------------------------------------------------------------------- */
/**
 * The OSC 52 sequence for the text of a clipfile: in UTF-8, without the mark of a column block.
 *
 * @return the sequence, or NULL when the file cannot be read or the text is too long
 */

char *
clipboard_osc52_from_file (const char *clip_path)
{
    char *text, *seq;
    gsize len;

    text = clip_text_for_terminal (clip_path, &len);
    if (text == NULL)
        return NULL;

    seq = clipboard_osc52_sequence (text, len);
    g_free (text);

    return seq;
}

/* --------------------------------------------------------------------------------------------- */

/* event callback */
gboolean
clipboard_file_to_ext_clip (const gchar *event_group_name, const gchar *event_name,
                            gpointer init_data, gpointer data)
{
    char *tmp, *quoted, *cmd;

    (void) event_group_name;
    (void) event_name;
    (void) init_data;
    (void) data;

    if (!clipboard_osc52 && (clipboard_store_path == NULL || clipboard_store_path[0] == '\0'))
        return TRUE;

    tmp = clipboard_file_path ();

    if (clipboard_osc52)
        clip_send_osc52 (tmp);

    if (clipboard_store_path == NULL || clipboard_store_path[0] == '\0')
    {
        g_free (tmp);
        return TRUE;
    }

    // quote the user-supplied path to prevent shell expansion
    quoted = g_shell_quote (tmp);
    cmd = g_strconcat (clipboard_store_path, " ", quoted, " 2>/dev/null", (char *) NULL);
    g_free (quoted);

    if (cmd != NULL)
        my_system (EXECUTE_AS_SHELL, mc_global.shell->path, cmd);

    g_free (cmd);
    g_free (tmp);
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

/* event callback */
gboolean
clipboard_file_from_ext_clip (const gchar *event_group_name, const gchar *event_name,
                              gpointer init_data, gpointer data)
{
    mc_pipe_t *p;
    int file = -1;

    (void) event_group_name;
    (void) event_name;
    (void) init_data;
    (void) data;

    if (clipboard_paste_path == NULL || clipboard_paste_path[0] == '\0')
        return TRUE;

    p = mc_popen (clipboard_paste_path, TRUE, TRUE, NULL);
    if (p == NULL)
        return TRUE;  // don't show error message

    p->out.null_term = FALSE;
    p->err.null_term = TRUE;

    while (TRUE)
    {
        GError *error = NULL;

        p->out.len = MC_PIPE_BUFSIZE;
        p->err.len = MC_PIPE_BUFSIZE;

        mc_pread (p, &error);

        if (error != NULL)
        {
            // don't show error message
            g_error_free (error);
            break;
        }

        // ignore stderr and get stdout
        if (p->out.len == MC_PIPE_STREAM_EOF || p->out.len == MC_PIPE_ERROR_READ)
            break;

        if (p->out.len > 0)
        {
            ssize_t nwrite;

            if (file < 0)
            {
                char *fname;

                fname = clipboard_file_path ();
                file = open (fname, clip_open_flags, clip_open_mode);
                g_free (fname);

                if (file < 0)
                    break;
            }

            nwrite = write (file, p->out.buf, p->out.len);
            (void) nwrite;
        }
    }

    if (file >= 0)
    {
        close (file);
        clip_info_drop_home ();
    }

    mc_pclose (p, NULL);

    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

/* event callback */
gboolean
clipboard_text_to_file (const gchar *event_group_name, const gchar *event_name, gpointer init_data,
                        gpointer data)
{
    int file;
    char *fname = NULL;
    size_t str_len;
    const char *text = (const char *) data;

    (void) event_group_name;
    (void) event_name;
    (void) init_data;

    if (text == NULL)
        return FALSE;

    fname = clipboard_file_path ();
    file = open (fname, clip_open_flags, clip_open_mode);

    if (file == -1)
    {
        // The editor makes this directory, and it may never have run.
        char *dir;

        dir = g_path_get_dirname (fname);
        mkdir (dir, 0700);
        g_free (dir);

        file = open (fname, clip_open_flags, clip_open_mode);
    }

    g_free (fname);

    if (file == -1)
        return TRUE;

    str_len = strlen (text);
    {
        ssize_t ret;

        ret = write (file, text, str_len);
        (void) ret;
    }
    close (file);
    clip_info_drop_home ();

    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

/* event callback */
gboolean
clipboard_private_text_to_file (const gchar *event_group_name, const gchar *event_name,
                                gpointer init_data, gpointer data)
{
    ev_clipboard_private_text_to_file_t *event_data = data;
    char *path, *dir, *tmp;
    char real[MC_MAXPATHLEN];
    int fd;

    (void) event_group_name;
    (void) event_name;
    (void) init_data;

    path = clipboard_file_path ();
    dir = g_path_get_dirname (path);
    (void) mkdir (dir, 0700);
    g_free (dir);

    // preserve the symlink by replacing its target; create a missing target before resolving the
    // path
    if (g_file_test (path, G_FILE_TEST_IS_SYMLINK) && !g_file_test (path, G_FILE_TEST_EXISTS))
    {
        fd = open (path, O_CREAT | O_WRONLY | O_BINARY, clip_open_mode);
        if (fd != -1)
            close (fd);
    }
    if (mc_realpath (path, real) != NULL)
    {
        g_free (path);
        path = g_strdup (real);
    }

    // Replace the old inode so that open descriptors to a shared clipboard cannot read the text.
    tmp = g_strconcat (path, ".XXXXXX", (char *) NULL);
    fd = g_mkstemp_full (tmp, O_RDWR | O_BINARY, 0600);
    if (fd >= 0)
    {
        FILE *file = fdopen (fd, "wb");
        gboolean ok = FALSE;

        if (file != NULL)
        {
            const size_t len = strlen (event_data->text);

            ok = fchmod (fd, 0600) == 0 && fwrite (event_data->text, 1, len, file) == len;
            if (fclose (file) != 0)
                ok = FALSE;
        }
        else
            (void) close (fd);

        event_data->ret = ok && rename (tmp, path) == 0;
        if (event_data->ret)
            clip_info_drop_home ();
        else
            (void) unlink (tmp);
    }
    g_free (tmp);
    g_free (path);
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

/* event callback */
gboolean
clipboard_text_from_file (const gchar *event_group_name, const gchar *event_name,
                          gpointer init_data, gpointer data)
{
    char *fname;
    char *text = NULL;
    gsize len = 0;
    ev_clipboard_text_from_file_t *event_data = (ev_clipboard_text_from_file_t *) data;

    (void) event_group_name;
    (void) event_name;
    (void) init_data;

    fname = clipboard_file_path ();
    if (!g_file_get_contents (fname, &text, &len, NULL) || len == 0)
    {
        g_free (text);
        text = NULL;
    }
    g_free (fname);

    *(event_data->text) = text;
    event_data->ret = (text != NULL);
    event_data->len = (text != NULL) ? (size_t) len : 0;
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

void
clipboard_info_write (const char *clip_path, const char *digest, const gboolean vertical,
                      const char *codeset)
{
    char *path, *line;

    path = clip_info_path (clip_path);
    if (clip_info_is_ours (path))
    {
        line = g_strdup_printf ("%s %s %s\n", digest, vertical ? "column" : "text",
                                codeset != NULL ? codeset : "");
        g_file_set_contents (path, line, -1, NULL);
        g_free (line);
    }
    g_free (path);
}

/* --------------------------------------------------------------------------------------------- */

/* Read the info of the clipfile; FALSE when there is none. digest gets CLIP_DIGEST_LEN + 1
   bytes, codeset gets CLIP_CODESET_MAX + 1; the caller checks the digest against the content. */
gboolean
clipboard_info_read (const char *clip_path, char *digest, gboolean *vertical, char *codeset)
{
    char *path, *data = NULL;
    char **f;
    gboolean ok;

    digest[0] = '\0';
    *vertical = FALSE;
    codeset[0] = '\0';

    path = clip_info_path (clip_path);
    // a pipe would stop the editor
    ok =
        g_file_test (path, G_FILE_TEST_IS_REGULAR) && g_file_get_contents (path, &data, NULL, NULL);
    g_free (path);
    if (!ok)
        return FALSE;

    f = g_strsplit_set (g_strstrip (data), " ", 3);
    ok = f[0] != NULL && strlen (f[0]) == CLIP_DIGEST_LEN && f[1] != NULL;
    if (ok)
    {
        strcpy (digest, f[0]);
        *vertical = strcmp (f[1], "column") == 0;
        if (f[2] != NULL)
            g_strlcpy (codeset, f[2], CLIP_CODESET_MAX + 1);
    }
    g_strfreev (f);
    g_free (data);

    return ok;
}

/* --------------------------------------------------------------------------------------------- */

/* Is the text of a terminal paste the column block of the clipfile? The terminal gives only text,
   so the text is the key and the kind of the block comes from the info. TRUE when the info is
   valid for the clipfile, says "column" and the text matches. A text that is empty once the blanks
   are gone matches nothing: it says nothing of the block. */
gboolean
clipboard_paste_is_column (const char *clip_path, const char *text, size_t len)
{
    char digest[CLIP_DIGEST_LEN + 1];
    char codeset[CLIP_CODESET_MAX + 1];
    char *data, *sum, *utf8;
    gsize data_len, utf8_len;
    GString *pasted, *clip;
    gboolean column;
    gboolean ret = FALSE;

    // only the info is read for a text block: the clipfile may be large
    if (!clipboard_info_read (clip_path, digest, &column, codeset) || !column)
        return FALSE;

    pasted = clip_paste_normalize (text, len);
    if (pasted->len == 0 || !g_file_get_contents (clip_path, &data, &data_len, NULL))
    {
        g_string_free (pasted, TRUE);
        return FALSE;
    }

    sum = g_compute_checksum_for_data (CLIP_DIGEST_TYPE, (const guchar *) data, data_len);
    if (strcmp (sum, digest) == 0)
    {
        clip = clip_paste_normalize (data, data_len);
        ret = g_string_equal (pasted, clip);
        g_string_free (clip, TRUE);

        // the terminal got the text in UTF-8 by OSC 52
        if (!ret && codeset[0] != '\0' && !str_isutf8 (codeset))
        {
            utf8 = g_convert_with_fallback (data, (gssize) data_len, "UTF-8", codeset, "?", NULL,
                                            &utf8_len, NULL);
            if (utf8 != NULL)
            {
                clip = clip_paste_normalize (utf8, utf8_len);
                ret = g_string_equal (pasted, clip);
                g_string_free (clip, TRUE);
                g_free (utf8);
            }
        }
    }
    g_free (sum);
    g_free (data);
    g_string_free (pasted, TRUE);

    return ret;
}

/* --------------------------------------------------------------------------------------------- */

void
clipboard_info_drop (const char *clip_path)
{
    char *path;

    path = clip_info_path (clip_path);
    if (clip_info_is_ours (path))
        unlink (path);
    g_free (path);
}

/* --------------------------------------------------------------------------------------------- */
