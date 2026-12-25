/*
   tests/src/clipboard_events.c -- unit tests for the events of the clipboard: the clipfile of
   the user written and read, the external commands that copy and paste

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

#define TEST_SUITE_NAME "/src/clipboard_events"

#include "tests/mctest.h"

#include <unistd.h>
#include <glib/gstdio.h>

#include "lib/event-types.h"
#include "lib/fileloc.h"
#include "lib/mcconfig.h"
#include "lib/shell.h"
#include "lib/util.h"  // MC_PTR_FREE

#include "src/clipboard.h"

/* the home of the test */
static char *home = NULL;
/* the clipfile of the user there */
static char *clip = NULL;
/* the shell the command of the copy runs in */
static mc_shell_t shell = { SHELL_SH, NULL, NULL, NULL };

/* --------------------------------------------------------------------------------------------- */

static char *
clip_text (void)
{
    char *text = NULL;

    if (!g_file_get_contents (clip, &text, NULL, NULL))
        return NULL;
    return text;
}

/* --------------------------------------------------------------------------------------------- */

/* the text the event of the paste gives, NULL with none */
static char *
from_file (size_t *len)
{
    char *text = NULL;
    ev_clipboard_text_from_file_t data = { &text, FALSE, 0 };

    mctest_assert_true (clipboard_text_from_file (NULL, NULL, NULL, &data));
    ck_assert (data.ret == (text != NULL));
    *len = data.len;
    return text;
}

/* --------------------------------------------------------------------------------------------- */

/* @Before */
static void
setup (void)
{
    clip = mc_config_get_full_path (EDIT_HOME_CLIP_FILE);
    shell.path = g_find_program_in_path ("sh");
    mc_global.shell = &shell;
}

/* --------------------------------------------------------------------------------------------- */

/* @After */
static void
teardown (void)
{
    clipboard_info_drop (clip);
    (void) g_unlink (clip);
    MC_PTR_FREE (clip);
    MC_PTR_FREE (clipboard_store_path);
    MC_PTR_FREE (clipboard_paste_path);
    MC_PTR_FREE (clipboard_shared_file);
    mc_global.shell = NULL;
    MC_PTR_FREE (shell.path);
}

/* --------------------------------------------------------------------------------------------- */

/* the text copied comes back from the clipfile, its info dropped: a text block now */
START_TEST (test_text_roundtrip)
{
    char *text;
    size_t len;

    clipboard_info_write (clip, "0123456789abcdef0123456789abcdef", TRUE, "UTF-8");
    mctest_assert_true (clipboard_text_to_file (NULL, NULL, NULL, (gpointer) "one\ntwo\n"));
    text = clip_text ();
    mctest_assert_str_eq (text, "one\ntwo\n");
    g_free (text);
    mctest_assert_false (clipboard_paste_is_column (clip, "one\ntwo\n", 8));

    text = from_file (&len);
    mctest_assert_str_eq (text, "one\ntwo\n");
    ck_assert_uint_eq (len, 8);
    g_free (text);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* no text: nothing written, the event says so */
START_TEST (test_text_none)
{
    mctest_assert_false (clipboard_text_to_file (NULL, NULL, NULL, NULL));
    mctest_assert_false (g_file_test (clip, G_FILE_TEST_EXISTS));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* no clipfile, or an empty one: nothing to paste */
START_TEST (test_from_file_empty)
{
    size_t len = 1;

    mctest_assert_null (from_file (&len));
    ck_assert_uint_eq (len, 0);

    mctest_assert_true (g_file_set_contents (clip, "", 0, NULL));
    mctest_assert_null (from_file (&len));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the clipfile kept as it is, NUL bytes and all */
START_TEST (test_from_file_nul)
{
    char *text;
    size_t len;

    mctest_assert_true (g_file_set_contents (clip, "a\0b", 3, NULL));
    text = from_file (&len);
    ck_assert_uint_eq (len, 3);
    ck_assert_int_eq (memcmp (text, "a\0b", 3), 0);
    g_free (text);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the directory of the clipfile made when the editor never made it */
START_TEST (test_text_makes_dir)
{
    char *dir = g_path_get_dirname (clip);
    char *text;

    (void) g_rmdir (dir);
    mctest_assert_false (g_file_test (dir, G_FILE_TEST_IS_DIR));
    mctest_assert_true (clipboard_text_to_file (NULL, NULL, NULL, (gpointer) "made"));
    text = clip_text ();
    mctest_assert_str_eq (text, "made");
    g_free (text);
    g_free (dir);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the command of the copy gets the clipfile at the end of its line */
START_TEST (test_to_ext_clip)
{
    char *out_path = g_build_filename (home, "copied", (char *) NULL);
    char *text = NULL;

    mctest_assert_true (clipboard_text_to_file (NULL, NULL, NULL, (gpointer) "to the system"));
    clipboard_store_path = g_strdup_printf ("cat > %s <", out_path);
    mctest_assert_true (clipboard_file_to_ext_clip (NULL, NULL, NULL, NULL));
    mctest_assert_true (g_file_get_contents (out_path, &text, NULL, NULL));
    mctest_assert_str_eq (text, "to the system");
    g_free (text);
    g_free (out_path);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* with no command of the copy, nothing run */
START_TEST (test_to_ext_clip_none)
{
    mctest_assert_true (clipboard_file_to_ext_clip (NULL, NULL, NULL, NULL));
    clipboard_store_path = g_strdup ("");
    mctest_assert_true (clipboard_file_to_ext_clip (NULL, NULL, NULL, NULL));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* what the command of the paste writes becomes the clipfile, and its info goes */
START_TEST (test_from_ext_clip)
{
    char *text;

    clipboard_info_write (clip, "0123456789abcdef0123456789abcdef", TRUE, "UTF-8");
    mctest_assert_true (g_file_set_contents (clip, "old", -1, NULL));
    clipboard_paste_path = g_strdup ("printf 'from the system'");
    mctest_assert_true (clipboard_file_from_ext_clip (NULL, NULL, NULL, NULL));
    text = clip_text ();
    mctest_assert_str_eq (text, "from the system");
    g_free (text);
    mctest_assert_false (clipboard_paste_is_column (clip, "from the system", 15));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* a command of the paste that writes nothing leaves the clipfile; none set runs nothing */
START_TEST (test_from_ext_clip_nothing)
{
    char *text;

    mctest_assert_true (g_file_set_contents (clip, "kept", -1, NULL));
    clipboard_paste_path = g_strdup ("true");
    mctest_assert_true (clipboard_file_from_ext_clip (NULL, NULL, NULL, NULL));
    text = clip_text ();
    mctest_assert_str_eq (text, "kept");
    g_free (text);

    g_free (clipboard_paste_path);
    clipboard_paste_path = NULL;
    mctest_assert_true (clipboard_file_from_ext_clip (NULL, NULL, NULL, NULL));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* fall back to the default clipboard when the shared directory disappears */
START_TEST (test_shared_file)
{
    char *dir = g_dir_make_tmp ("clip-XXXXXX", NULL);
    char *text = NULL;

    ck_assert_ptr_nonnull (dir);
    clipboard_shared_file = g_build_filename (dir, "mcedit.clip", (char *) NULL);
    mctest_assert_true (clipboard_text_to_file (NULL, NULL, NULL, (gpointer) "shared"));
    mctest_assert_false (g_file_test (clip, G_FILE_TEST_EXISTS));
    mctest_assert_true (g_file_get_contents (clipboard_shared_file, &text, NULL, NULL));
    mctest_assert_str_eq (text, "shared");
    g_free (text);
    ck_assert_int_eq (g_unlink (clipboard_shared_file), 0);
    ck_assert_int_eq (g_rmdir (dir), 0);

    mctest_assert_true (clipboard_text_to_file (NULL, NULL, NULL, (gpointer) "own"));
    text = clip_text ();
    mctest_assert_str_eq (text, "own");
    g_free (text);
    g_free (dir);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* reject relative paths, FIFOs and directories as clipboard files */
START_TEST (test_shared_file_unusable)
{
    char *dir = g_dir_make_tmp ("clip-XXXXXX", NULL);
    char *pipe_path, *file;

    ck_assert_ptr_nonnull (dir);
    pipe_path = g_build_filename (dir, "pipe", (char *) NULL);
    file = g_build_filename (dir, "file", (char *) NULL);
    ck_assert_int_eq (mkfifo (pipe_path, 0600), 0);

    mctest_assert_true (clipboard_file_is_usable (file));
    mctest_assert_true (g_file_set_contents (file, "x", -1, NULL));
    mctest_assert_true (clipboard_file_is_usable (file));
    mctest_assert_false (clipboard_file_is_usable (pipe_path));
    mctest_assert_false (clipboard_file_is_usable (dir));
    mctest_assert_false (clipboard_file_is_usable ("clip"));
    mctest_assert_false (clipboard_file_is_usable (""));
    mctest_assert_false (clipboard_file_is_usable (NULL));

    clipboard_shared_file = g_strdup ("clip");
    g_free (file);
    file = clipboard_file_path ();
    mctest_assert_str_eq (file, clip);

    ck_assert_int_eq (g_unlink (pipe_path), 0);
    g_free (file);
    file = g_build_filename (dir, "file", (char *) NULL);
    ck_assert_int_eq (g_unlink (file), 0);
    ck_assert_int_eq (g_rmdir (dir), 0);
    g_free (file);
    g_free (pipe_path);
    g_free (dir);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* check clipboard permissions and preserve unrelated .info files */
START_TEST (test_shared_file_others)
{
    static const char digest[] = "0123456789abcdef0123456789abcdef";
    char *dir = g_dir_make_tmp ("clip-XXXXXX", NULL);
    char *info, *text = NULL;
    GStatBuf st;

    ck_assert_ptr_nonnull (dir);
    clipboard_shared_file = g_build_filename (dir, "notes", (char *) NULL);
    info = g_strconcat (clipboard_shared_file, CLIP_INFO_SUFFIX, (char *) NULL);
    mctest_assert_true (g_file_set_contents (info, "my own notes", -1, NULL));

    mctest_assert_true (clipboard_text_to_file (NULL, NULL, NULL, (gpointer) "x"));
    ck_assert_int_eq (g_stat (clipboard_shared_file, &st), 0);
    ck_assert_int_eq (st.st_mode & 0777, 0600);
    clipboard_info_write (clipboard_shared_file, digest, TRUE, "UTF-8");
    mctest_assert_true (g_file_get_contents (info, &text, NULL, NULL));
    mctest_assert_str_eq (text, "my own notes");
    g_free (text);

    // a pipe by that name is not read
    ck_assert_int_eq (g_unlink (info), 0);
    ck_assert_int_eq (mkfifo (info, 0600), 0);
    mctest_assert_false (clipboard_paste_is_column (clipboard_shared_file, "x", 1));

    ck_assert_int_eq (g_unlink (info), 0);
    clipboard_info_write (clipboard_shared_file, digest, TRUE, "UTF-8");
    clipboard_info_write (clipboard_shared_file, digest, FALSE, NULL);
    mctest_assert_true (g_file_test (info, G_FILE_TEST_EXISTS));
    clipboard_info_drop (clipboard_shared_file);
    mctest_assert_false (g_file_test (info, G_FILE_TEST_EXISTS));

    ck_assert_int_eq (g_unlink (clipboard_shared_file), 0);
    ck_assert_int_eq (g_rmdir (dir), 0);
    g_free (info);
    g_free (dir);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* pass paths containing shell metacharacters as a single argument */
START_TEST (test_shared_file_to_ext_clip)
{
    char *dir = g_dir_make_tmp ("clip-XXXXXX", NULL);
    char *out = g_build_filename (dir, "out", (char *) NULL);
    char *text = NULL;

    clipboard_shared_file = g_build_filename (dir, "a b; $(c) 'd'", (char *) NULL);
    mctest_assert_true (g_file_set_contents (clipboard_shared_file, "text", -1, NULL));
    clipboard_store_path = g_strdup_printf ("sh -c 'cat \"$1\" > %s' sh", out);
    mctest_assert_true (clipboard_file_to_ext_clip (NULL, NULL, NULL, NULL));
    mctest_assert_true (g_file_get_contents (out, &text, NULL, NULL));
    mctest_assert_str_eq (text, "text");

    ck_assert_int_eq (g_unlink (out), 0);
    ck_assert_int_eq (g_unlink (clipboard_shared_file), 0);
    ck_assert_int_eq (g_rmdir (dir), 0);
    g_free (text);
    g_free (out);
    g_free (dir);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* preserve the clipboard symlink when writing private text */
START_TEST (test_private_symlink)
{
    char *real = g_strconcat (clip, ".real", (char *) NULL);
    ev_clipboard_private_text_to_file_t data = { "secret", FALSE };
    char *text = NULL;
    GStatBuf st;

    mctest_assert_true (g_file_set_contents (real, "old", -1, NULL));
    ck_assert_int_eq (symlink (real, clip), 0);
    mctest_assert_true (clipboard_private_text_to_file (NULL, NULL, NULL, &data));
    ck_assert (data.ret);
    ck_assert (g_file_test (clip, G_FILE_TEST_IS_SYMLINK));
    mctest_assert_true (g_file_get_contents (real, &text, NULL, NULL));
    mctest_assert_str_eq (text, "secret");
    ck_assert_int_eq (g_stat (real, &st), 0);
    ck_assert_int_eq (st.st_mode & 0777, 0600);
    g_clear_pointer (&text, g_free);

    ck_assert_int_eq (g_unlink (real), 0);
    mctest_assert_true (clipboard_private_text_to_file (NULL, NULL, NULL, &data));
    ck_assert (g_file_test (clip, G_FILE_TEST_IS_SYMLINK));
    mctest_assert_true (g_file_get_contents (real, &text, NULL, NULL));
    mctest_assert_str_eq (text, "secret");
    g_free (text);
    (void) g_unlink (real);
    g_free (real);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* where mcommander has its clipfile: in the data directory of the user, not of the system */
START_TEST (test_file_of_mcommander)
{
    static const char script[] = "#!/bin/sh\n"
                                 "[ \"$1 $LC_ALL\" = '--datadir-info C' ] || exit 1\n"
                                 "echo '[System data]'\n"
                                 "echo '    Data directory:  /usr/share/mcommander/'\n"
                                 "echo\n"
                                 "echo '[User data]'\n"
                                 "echo '    Config directory: /etc/'\n"
                                 "echo \"    Data directory:   $MC_TEST_DATA/\"\n";
    char *dir = g_dir_make_tmp ("clip-XXXXXX", NULL);
    char *program, *data, *path, *want;

    mctest_assert_null (clipboard_file_of_datadirs (""));
    mctest_assert_null (clipboard_file_of_datadirs ("[User data]\n    Data directory: none\n"));

    ck_assert_ptr_nonnull (dir);
    // in a directory with a blank in its name, that is not there yet
    data = g_build_filename (dir, "of mc", (char *) NULL);
    program = g_build_filename (dir, "mcommander", (char *) NULL);
    path = g_strconcat (dir, ":", g_getenv ("PATH"), (char *) NULL);
    g_setenv ("PATH", dir, TRUE);
    mctest_assert_null (clipboard_file_of_mcommander ());

    mctest_assert_true (g_file_set_contents (program, script, -1, NULL));
    ck_assert_int_eq (g_chmod (program, 0700), 0);
    g_setenv ("PATH", path, TRUE);
    g_setenv ("MC_TEST_DATA", data, TRUE);
    g_free (path);
    path = clipboard_file_of_mcommander ();
    want = g_build_filename (data, "mcedit", "mcedit.clip", (char *) NULL);
    mctest_assert_str_eq (path, want);
    g_free (path);
    path = g_path_get_dirname (want);
    ck_assert_int_eq (g_rmdir (path), 0);
    ck_assert_int_eq (g_rmdir (data), 0);
    ck_assert_int_eq (g_unlink (program), 0);
    ck_assert_int_eq (g_rmdir (dir), 0);
    g_free (path);
    g_free (want);
    g_free (data);
    g_free (program);
    g_free (dir);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

int
main (void)
{
    TCase *tc_core;
    int result;
    const char *argv[] = { "rm", "-rf", NULL, NULL };

    home = g_dir_make_tmp ("clipboard_events_XXXXXX", NULL);
    g_assert_nonnull (home);
    g_setenv ("HOME", home, TRUE);
    g_setenv ("XDG_CONFIG_HOME", home, TRUE);
    g_setenv ("XDG_DATA_HOME", home, TRUE);
    g_setenv ("XDG_CACHE_HOME", home, TRUE);
    mc_config_init_config_paths (NULL);

    tc_core = tcase_create ("Core");
    tcase_add_checked_fixture (tc_core, setup, teardown);
    tcase_add_test (tc_core, test_text_roundtrip);
    tcase_add_test (tc_core, test_text_none);
    tcase_add_test (tc_core, test_from_file_empty);
    tcase_add_test (tc_core, test_from_file_nul);
    tcase_add_test (tc_core, test_text_makes_dir);
    tcase_add_test (tc_core, test_to_ext_clip);
    tcase_add_test (tc_core, test_to_ext_clip_none);
    tcase_add_test (tc_core, test_from_ext_clip);
    tcase_add_test (tc_core, test_from_ext_clip_nothing);
    tcase_add_test (tc_core, test_shared_file);
    tcase_add_test (tc_core, test_shared_file_unusable);
    tcase_add_test (tc_core, test_shared_file_others);
    tcase_add_test (tc_core, test_shared_file_to_ext_clip);
    tcase_add_test (tc_core, test_private_symlink);
    tcase_add_test (tc_core, test_file_of_mcommander);

    result = mctest_run_all (tc_core);

    mc_config_deinit_config_paths ();
    argv[2] = home;
    (void) g_spawn_sync (NULL, (char **) argv, NULL, G_SPAWN_SEARCH_PATH, NULL, NULL, NULL, NULL,
                         NULL, NULL);
    g_free (home);

    return result;
}
