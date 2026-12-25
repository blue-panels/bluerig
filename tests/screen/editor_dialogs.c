/*
   The dialogs of the editor on the screen: the macros recorded, run from the Macro Explorer and
   deleted there; the last commands repeated; the options of the editor; the syntax chosen; search
   and replace; the layouts of the windows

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

#define TEST_SUITE_NAME "/screen/editor_dialogs"

#include "tests/mctest.h"

#include "tests/screen/editor.h"

#include "src/clipboard.h"          // clipboard_shared_file
#include "src/setup.h"              // auto_save_setup
#include "src/editor/editwidget.h"  // struct WEdit
#include "src/editor/editlayout.h"

/*** file scope functions ************************************************************************/

static void
setup (void)
{
    editor_setup ("files");
    editor_start ();
}

/* --------------------------------------------------------------------------------------------- */

static void
teardown (void)
{
    editor_teardown ();
}

/* --------------------------------------------------------------------------------------------- */

static WEdit *
editor (void)
{
    return edit_find_editor (dlg);
}

/* --------------------------------------------------------------------------------------------- */

/* a command as the menu gives it */
static void
cmd (long command)
{
    (void) send_message (dlg, WIDGET (menubar_find (dlg)), MSG_ACTION, command, NULL);
    idle ();
}

/* --------------------------------------------------------------------------------------------- */

/* the text of the window in front */
static char *
text (void)
{
    const WEdit *e = editor ();
    GString *s = g_string_new ("");
    off_t i;

    for (i = 0; i < e->buffer.size; i++)
        g_string_append_c (s, (char) edit_buffer_get_byte (&e->buffer, i));
    return g_string_free (s, FALSE);
}

/* --------------------------------------------------------------------------------------------- */

#define ck_text(expected)                                                                          \
    do                                                                                             \
    {                                                                                              \
        char *t_ = text ();                                                                        \
                                                                                                   \
        ck_assert_str_eq (t_, (expected));                                                         \
        g_free (t_);                                                                               \
    }                                                                                              \
    while (0)

/* --------------------------------------------------------------------------------------------- */

/* a file of @text by the name @rel opened in a window of its own */
static WEdit *
open_file (const char *rel, const char *content)
{
    char *path;
    edit_arg_t *arg;

    put (rel, content);
    path = g_build_filename (top, rel, (char *) NULL);
    arg = edit_arg_new (path, 0);
    ck_assert (edit_load_file_from_filename (dlg, arg));
    edit_arg_free (arg);
    g_free (path);
    idle ();
    return editor ();
}

/* --------------------------------------------------------------------------------------------- */
/*** tests ***************************************************************************************/
/* --------------------------------------------------------------------------------------------- */

#define T_ESC   "\033\033"
#define T_TAB   "\t"
#define T_F11   "\033[23~"
#define T_RIGHT "\033OC"
#define T_END   "\033OF"
#define T_PGDN  "\033[6;5~"  // Ctrl-PgDn, the next tab

/* none recorded; one recorded on F11, run from the explorer, its file opened, deleted */
START_TEST (test_macros)
{
    answer ("No macros recorded", T_ENTER);
    cmd (CK_MacroExplorer);
    ck_assert (answered ());

    cmd (CK_MacroStartStopRecord);
    type ("ab");
    answer ("Press the macro's new hotkey", T_F11);
    cmd (CK_MacroStartStopRecord);
    ck_assert (answered ());
    ck_text ("ab");

    answer ("Macro Explorer", T_ENTER);
    cmd (CK_MacroExplorer);
    ck_assert (answered ());
    ck_text ("abab");

    // a button by its hotkey; Tab goes from the lists to the buttons
    answer ("Macro Explorer", "e");
    cmd (CK_MacroExplorer);
    ck_assert (answered ());
    ck_assert_ptr_nonnull (strstr (editor ()->filename, MC_MACRO_FILE));

    answer ("Macro Explorer", T_TAB T_TAB T_TAB T_ENTER);
    answer ("Delete macro", "\033y");
    answer ("Macro Explorer", T_ESC);
    cmd (CK_MacroExplorer);
    ck_assert (answered ());
    ck_assert_int_eq (macros_list->len, 0);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the last commands recorded and repeated three times; the count given up */
START_TEST (test_repeat)
{
    cmd (CK_RepeatStartStopRecord);
    type ("x");
    answer ("Repeat times", "3" T_ENTER);
    cmd (CK_RepeatStartStopRecord);
    ck_assert (answered ());
    ck_text ("xxxx");

    cmd (CK_RepeatStartStopRecord);
    type ("y");
    answer ("Repeat times", "\025" T_ENTER);
    cmd (CK_RepeatStartStopRecord);
    ck_assert (answered ());
    ck_text ("xxxxy");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the options: switches turned, the wrap modes chosen; given up */
START_TEST (test_options)
{
    const gboolean control = edit_options.show_control_chars;

    answer ("Editor options", "\033w" T_PGDN "\033x\033h" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert (edit_options.syntax_highlighting);
    ck_assert (edit_options.show_control_chars != control);
    ck_assert (edit_options.typewriter_wrap);
    ck_assert (!edit_options.auto_para_formatting);

    answer ("Editor options", "\033d" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert (edit_options.auto_para_formatting);
    ck_assert (!edit_options.typewriter_wrap);

    answer ("Editor options", "\033n" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert (!edit_options.auto_para_formatting);

    answer ("Editor options", T_PGDN "\033x" T_ESC);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert (edit_options.syntax_highlighting);
    edit_options.syntax_highlighting = FALSE;
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* check clipboard path detection, manual entry, validation and cancellation */
START_TEST (test_options_clipboard)
{
    static const char script[] =
        "#!/bin/sh\necho '[User data]'\necho \"  Data directory: $HOME/mc\"\n";
    char *path = g_strdup (g_getenv ("PATH"));
    char *bin = g_build_filename (home, "bin", (char *) NULL);
    char *program = g_build_filename (bin, "mcommander", (char *) NULL);
    char *with, *clips;

    ck_assert (g_mkdir (bin, 0700) == 0);
    g_setenv ("PATH", bin, TRUE);
    answer ("Editor options", T_PGDN T_PGDN T_PGDN "\033e");
    answer ("enter the path", T_ENTER);
    // the focus is in the input line
    answer ("[x] Share clipboard with mc", "~/none/clip" T_ENTER);
    answer ("Not a file in a directory", T_ENTER);
    answer ("~/none/clip", "\001\013~/bin/clip" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert (g_str_has_suffix (clipboard_shared_file, "/bin/clip"));
    ck_assert (g_path_is_absolute (clipboard_shared_file));

    // append to the existing path while clipboard sharing is enabled
    answer ("Editor options", T_PGDN T_PGDN T_PGDN T_TAB T_TAB T_END "2" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert (g_str_has_suffix (clipboard_shared_file, "/bin/clip2"));

    answer ("Editor options", T_PGDN T_PGDN T_PGDN "\033e" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert_str_eq (clipboard_shared_file, "");

    clips = g_build_filename (home, "mc", "mcedit", (char *) NULL);
    ck_assert (g_mkdir_with_parents (clips, 0700) == 0);

    ck_assert (g_file_set_contents (program, script, -1, NULL));
    ck_assert (g_chmod (program, 0700) == 0);
    with = g_strconcat (bin, ":", path, (char *) NULL);
    g_setenv ("PATH", with, TRUE);
    answer ("Editor options", T_PGDN T_PGDN T_PGDN "\033e");
    answer ("mc/mcedit/mcedit.clip", T_ESC);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert_str_eq (clipboard_shared_file, "");

    answer ("Editor options", T_PGDN T_PGDN T_PGDN "\033e");
    answer ("mc/mcedit/mcedit.clip", T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert (g_str_has_suffix (clipboard_shared_file, "/mc/mcedit/mcedit.clip"));

    answer ("Editor options", T_PGDN T_PGDN T_PGDN "\033e" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert_str_eq (clipboard_shared_file, "");

    g_setenv ("PATH", path, TRUE);
    g_free (clips);
    g_free (with);
    g_free (program);
    g_free (bin);
    g_free (path);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* check numeric options, rejection of invalid values and immediate saving when auto-save is
   disabled */
START_TEST (test_options_behavior)
{
    char *profile = mc_config_get_full_path (MC_CONFIG_FILE);
    char *saved = NULL;

    auto_save_setup = TRUE;
    answer ("Editor options",
            T_PGDN T_PGDN "\033m" T_TAB T_TAB T_TAB "\0258M" T_PGDN T_PGDN "\033a" T_TAB
                          "\0255" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert_str_eq (edit_options.filesize_threshold, "8M");
    ck_assert_int_eq (num_history_items_recorded, 5);
    ck_assert (!auto_save_setup);
    ck_assert (g_file_get_contents (profile, &saved, NULL, NULL));
    ck_assert_ptr_nonnull (strstr (saved, "auto_save_setup=false"));

    answer ("Editor options",
            T_PGDN T_PGDN "\033m" T_TAB T_TAB T_TAB "\025many" T_PGDN T_PGDN T_TAB "\025x" T_ENTER);
    cmd (CK_Options);
    ck_assert (answered ());
    ck_assert_str_eq (edit_options.filesize_threshold, "8M");
    ck_assert_int_eq (num_history_items_recorded, 5);

    g_free (saved);
    g_free (profile);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the syntax of a file chosen from the list: reloaded, another one, by itself again */
START_TEST (test_syntax)
{
    char *syntax = mc_config_get_full_path (EDIT_SYNTAX_FILE);
    char *dir = g_path_get_dirname (syntax);
    WEdit *e;

    ck_assert_int_eq (g_mkdir_with_parents (dir, 0700), 0);
    ck_assert (g_file_set_contents (syntax,
                                    "file ..\\*\\\\.c$ C\\sProgram\n"
                                    "include c.syntax\n"
                                    "\n"
                                    "file .\\*\\\\.sh$ Shell\\sScript ^#!\\s\\*/bin/sh\n"
                                    "include sh.syntax\n",
                                    -1, NULL));
    edit_options.syntax_highlighting = TRUE;
    e = open_file ("t.c", "int x;\n");
    ck_assert_str_eq (edit_get_syntax_type (e), "C Program");

    answer ("Choose syntax highlighting", "R");
    edit_execute_key_command (e, CK_SyntaxChoose, -1);
    ck_assert (answered ());
    ck_assert_str_eq (edit_get_syntax_type (e), "C Program");

    answer ("Choose syntax highlighting", T_END T_ENTER);
    edit_execute_key_command (e, CK_SyntaxChoose, -1);
    ck_assert (answered ());
    ck_assert_str_eq (edit_get_syntax_type (e), "Shell Script");

    answer ("Choose syntax highlighting", "A");
    edit_execute_key_command (e, CK_SyntaxChoose, -1);
    ck_assert (answered ());
    ck_assert_str_eq (edit_get_syntax_type (e), "C Program");

    answer ("Choose syntax highlighting", T_ESC);
    edit_execute_key_command (e, CK_SyntaxChoose, -1);
    ck_assert (answered ());

    // by its first line
    e = open_file ("script", "#!/bin/sh\necho\n");
    ck_assert_str_eq (edit_get_syntax_type (e), "Shell Script");
    edit_options.syntax_highlighting = FALSE;
    g_free (dir);
    g_free (syntax);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* a search: the selected text as what is looked for, the next one, all of them, a filter */
START_TEST (test_search_replace)
{
    WEdit *e = open_file ("t.txt", "one two\none two\none two\none two\n");

    // "two" selected
    edit_cursor_move (e, 4);
    edit_execute_key_command (e, CK_Mark, -1);
    edit_execute_key_command (e, CK_WordRight, -1);
    edit_execute_key_command (e, CK_Mark, -1);
    edit_cursor_move (e, -e->buffer.curs1);
    answer ("Search", T_ENTER);
    edit_execute_key_command (e, CK_Search, -1);
    ck_assert (answered ());
    // from where the search was last: after the block
    ck_assert_int_eq (e->buffer.curs1, 12);
    edit_execute_key_command (e, CK_SearchContinue, -1);
    ck_assert_int_eq (e->buffer.curs1, 20);

    answer ("Search", "\033f");
    edit_execute_key_command (e, CK_Search, -1);
    ck_assert (answered ());
    answer ("Search", "\033t");
    edit_execute_key_command (e, CK_Search, -1);
    ck_assert (answered ());
    ck_assert (e->filter_active);
    edit_execute_key_command (e, CK_FilterToggle, -1);
    ck_assert (!e->filter_active);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* a replace asked at each: replaced, skipped, all the rest; nothing more; what is not there */
START_TEST (test_replace)
{
    WEdit *e = open_file ("t.txt", "one two\none two\none two\none two\n");

    answer ("Replace", "\025two" T_TAB "\0252" T_ENTER);
    answer ("Confirm replace", "\033r");
    answer ("Confirm replace", "\033s");
    answer ("Confirm replace", "\033l");
    answer ("3 replacements made", T_ENTER);
    edit_execute_key_command (e, CK_Replace, -1);
    ck_assert (answered ());
    ck_text ("one 2\none two\none 2\none 2\n");

    // nothing more to replace, then what is not there at all
    answer ("not found", T_ENTER);
    edit_execute_key_command (e, CK_ReplaceContinue, -1);
    ck_assert (answered ());
    answer ("Replace", "\025zzz" T_ENTER);
    answer ("not found", T_ENTER);
    edit_execute_key_command (e, CK_Replace, -1);
    ck_assert (answered ());
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* the layouts: the dialog given up, one used, the windows saved as one, deleted; pushed for a
   while and popped */
START_TEST (test_layouts)
{
    answer ("Layout of the windows", T_ESC);
    cmd (CK_WindowLayout);
    ck_assert (answered ());

    answer ("Layout of the windows", "\033s");
    answer ("Name of the layout", "\025mine" T_ENTER);
    cmd (CK_WindowLayout);
    ck_assert (answered ());
    answer ("Layout of the windows", T_ENTER);
    cmd (CK_WindowLayout);
    ck_assert (answered ());
    answer ("Layout of the windows", "\033l");
    cmd (CK_WindowLayout);
    ck_assert (answered ());

    ck_assert (edit_layout_push (dlg, "mine"));
    ck_assert (!edit_layout_push (dlg, "mine"));
    edit_layout_pop (dlg);
    edit_layout_pop (dlg);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

int
main (void)
{
    TCase *tc_core;

    tc_core = tcase_create ("Core");
    tcase_add_checked_fixture (tc_core, setup, teardown);

    tcase_add_test (tc_core, test_macros);
    tcase_add_test (tc_core, test_repeat);
    tcase_add_test (tc_core, test_options);
    tcase_add_test (tc_core, test_options_clipboard);
    tcase_add_test (tc_core, test_options_behavior);
    tcase_add_test (tc_core, test_syntax);
    tcase_add_test (tc_core, test_search_replace);
    tcase_add_test (tc_core, test_replace);
    tcase_add_test (tc_core, test_layouts);

    return mctest_run_all (tc_core);
}

/* --------------------------------------------------------------------------------------------- */
