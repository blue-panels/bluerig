/*
   Editor options dialog box

   Copyright (C) 1996-2025
   Free Software Foundation, Inc.
   Copyright (C) 2026
   Ilia Maslakov <il.smind@gmail.com>

   Written by:
   Paul Sheer, 1996, 1997
   Andrew Borodin <aborodin@vmail.ru>, 2012-2022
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

/** \file
 *  \brief Source: editor options dialog box
 *  \author Paul Sheer
 *  \date 1996, 1997
 */

#include <config.h>

#include <stdlib.h>  // atoi(), NULL

#include "lib/global.h"
#include "lib/tty/key.h"   // old_esc_mode_timeout, double_click_speed, mou_auto_repeat
#include "lib/mcconfig.h"  // mc_config_get_home_dir()
#include "lib/strutil.h"
#include "lib/util.h"
#include "lib/widget.h"

#include "src/clipboard.h"  // clipboard_shared_file
#include "src/setup.h"      // auto_save_setup, save_setup()

#include "editwidget.h"
#include "edit-impl.h"

/*** global variables ****************************************************************************/

/*** file scope macro definitions ****************************************************************/

/*** file scope type declarations ****************************************************************/

/*** forward declarations (file scope functions) *************************************************/

/*** file scope variables ************************************************************************/

static unsigned long pages_id = 0;
static edit_options_page_t first_page = EDIT_OPTIONS_EDITING;
static unsigned long save_mode_id = 0;
static unsigned long backup_ext_id = 0;
static unsigned long shared_id = 0;
static unsigned long shared_path_id = 0;
/* Defer focus until MSG_POST_KEY so the checkbox hotkey cannot take it back. */
static gboolean shared_path_wanted = FALSE;

static const char *wrap_str[] = {
    N_ ("&None"),
    N_ ("&Dynamic paragraphing"),
    N_ ("Type &writer wrap"),
    NULL,
};

static const char *save_mode_str[] = {
    N_ ("&Quick save"),
    N_ ("&Safe save"),
    N_ ("&Do backups with following extension:"),
    NULL,
};

/* --------------------------------------------------------------------------------------------- */
/*** file scope functions ************************************************************************/
/* --------------------------------------------------------------------------------------------- */

#ifdef ENABLE_NLS
static void
i18n_translate_array (const char *array[])
{
    while (*array != NULL)
    {
        *array = _ (*array);
        array++;
    }
}
#endif

/* --------------------------------------------------------------------------------------------- */

/**
 * Apply a per-widget function to every screen. The editors the user left open
 * are on that list, and the functions below skip whatever is not an editor.
 */

static void
edit_screen_foreach (void *data, void *user_data)
{
    g_list_foreach (GROUP (data)->widgets, *(GFunc *) user_data, NULL);
}

/* --------------------------------------------------------------------------------------------- */

void
edit_editors_foreach (GFunc fn)
{
    dialog_switch_foreach (edit_screen_foreach, &fn);
}

/* --------------------------------------------------------------------------------------------- */

/**
 * Callback for the iteration of objects in the 'editors' array.
 * Tear down 'over_col' property in all editors.
 *
 * @param data      probably WEdit object
 * @param user_data unused
 */

static void
edit_reset_over_col (void *data, void *user_data)
{
    (void) user_data;

    if (edit_widget_is_editor (CONST_WIDGET (data)))
        EDIT (data)->over_col = 0;
}

/* --------------------------------------------------------------------------------------------- */
/**
 * Callback for the iteration of objects in the 'editors' array.
 * Reload syntax lighlighting in all editors.
 *
 * @param data      probably WEdit object
 * @param user_data unused
 */

static void
edit_reload_syntax (void *data, void *user_data)
{
    (void) user_data;

    if (edit_widget_is_editor (CONST_WIDGET (data)))
    {
        WEdit *edit = EDIT (data);

        if (edit_options.syntax_highlighting)
            edit_load_syntax (edit, NULL, edit_get_syntax_type (edit));
        else
            edit_free_syntax_rules (edit);
    }
}

/* --------------------------------------------------------------------------------------------- */

static char *
edit_path_with_tilde (const char *path)
{
    const char *home = mc_config_get_home_dir ();

    if (home != NULL && *home != '\0' && g_str_has_prefix (path, home)
        && IS_PATH_SEP (path[strlen (home)]))
        return g_strconcat ("~", path + strlen (home), (char *) NULL);
    return g_strdup (path);
}

/* --------------------------------------------------------------------------------------------- */

/* Expand ~/ using the same home directory as edit_path_with_tilde(), which may differ from the
   account's home directory. */
static char *
edit_path_of_input (const char *text)
{
    const char *home = mc_config_get_home_dir ();

    if (home != NULL && text[0] == '~' && IS_PATH_SEP (text[1]))
        return g_strconcat (home, text + 1, (char *) NULL);
    return tilde_expand (text);
}

/* --------------------------------------------------------------------------------------------- */

/* The extension is used by the mode with backups only. */
static void
edit_options_save_mode_changed (WDialog *h)
{
    const WRadio *mode = RADIO (widget_find_by_id (WIDGET (h), save_mode_id));

    widget_disable (widget_find_by_id (WIDGET (h), backup_ext_id), mode->sel != EDIT_DO_BACKUP);
}

/* --------------------------------------------------------------------------------------------- */

/* Enable the path input and query mcommander only if the field is empty. */
static void
edit_options_shared_changed (WDialog *h, gboolean on)
{
    Widget *path = widget_find_by_id (WIDGET (h), shared_path_id);

    widget_disable (path, !on);
    if (on && input_is_empty (INPUT (path)))
    {
        char *file = clipboard_file_of_mcommander ();

        if (file != NULL)
        {
            char *shown = edit_path_with_tilde (file);

            input_assign_text (INPUT (path), shown);
            g_free (shown);
            g_free (file);
        }
        else
        {
            message (D_ERROR, MSG_ERROR, "%s",
                     _ ("mcommander does not tell where its clipboard is:\nenter the path of the "
                        "file"));
            // a hotkey selects the checkbox after this callback, unless it already has focus
            shared_path_wanted =
                !widget_get_state (widget_find_by_id (WIDGET (h), shared_id), WST_FOCUSED);
            widget_select_chain (path);
        }
    }
    widget_draw (path);
}

/* --------------------------------------------------------------------------------------------- */

/* Validate the shared clipboard path and focus the input on error. */
static void
edit_options_shared_check (WDialog *h)
{
    Widget *input = widget_find_by_id (WIDGET (h), shared_path_id);
    char *path;

    if (!CHECK (widget_find_by_id (WIDGET (h), shared_id))->state)
        return;

    path = edit_path_of_input (input_get_ctext (INPUT (input)));
    if (!clipboard_file_is_usable (path))
    {
        WPages *pages = pages_find (input);

        // reactivate the dialog before showing the validation error
        widget_set_state (WIDGET (h), WST_ACTIVE, TRUE);
        message (D_ERROR, MSG_ERROR, _ ("Not a file in a directory that exists:\n%s"), path);
        if (pages != NULL)
            pages_select_widget (pages, input);
    }
    g_free (path);
}

/* --------------------------------------------------------------------------------------------- */

static cb_ret_t
edit_options_callback (Widget *w, Widget *sender, widget_msg_t msg, int parm, void *data)
{
    WDialog *h = DIALOG (w);

    switch (msg)
    {
    case MSG_INIT:
        shared_path_wanted = FALSE;
        pages_set_current (PAGES (widget_find_by_id (w, pages_id)), first_page);
        edit_options_save_mode_changed (h);
        widget_disable (widget_find_by_id (w, shared_path_id),
                        !CHECK (widget_find_by_id (w, shared_id))->state);
        return dlg_default_callback (w, sender, msg, parm, data);

    case MSG_NOTIFY:
        if (sender == NULL || sender->id != shared_id)
            break;
        edit_options_shared_changed (h, CHECK (sender)->state);
        return MSG_HANDLED;

    case MSG_CHANGED_FOCUS:
        if (sender == NULL || sender->id != save_mode_id)
            break;
        edit_options_save_mode_changed (h);
        return MSG_HANDLED;

    case MSG_VALIDATE:
        if (h->ret_value != B_CANCEL)
            edit_options_shared_check (h);
        return MSG_HANDLED;

    case MSG_POST_KEY:
        if (shared_path_wanted)
        {
            shared_path_wanted = FALSE;
            widget_select_chain (widget_find_by_id (w, shared_path_id));
        }
        break;

    default:
        break;
    }

    return dlg_default_callback (w, sender, msg, parm, data);
}

/* --------------------------------------------------------------------------------------------- */
/**
 * Update an option if the input is within the allowed range.
 *
 * @param text input string, freed on return
 * @param min minimum allowed value
 * @param max maximum allowed value
 * @param option value to update
 */

static void
edit_option_set_int (char *text, int min, int max, int *option)
{
    gint64 value;

    if (text != NULL && g_ascii_string_to_signed (text, 10, min, max, &value, NULL))
        *option = (int) value;
    g_free (text);
}

/* --------------------------------------------------------------------------------------------- */
/**
 * Update an option if the input is a valid file size, such as "64M".
 *
 * @param text input string, transferred to the option or freed on return
 * @param option value to update
 */

static void
edit_option_set_size (char *text, char **option)
{
    gboolean err = FALSE;

    if (text != NULL && *text != '\0')
    {
        (void) parse_integer (text, &err);
        if (!err)
        {
            g_free (*option);
            *option = text;
            return;
        }
    }
    g_free (text);
}

/* --------------------------------------------------------------------------------------------- */
/*** public functions ****************************************************************************/
/* --------------------------------------------------------------------------------------------- */

void
edit_options_dialog (edit_options_page_t page)
{
    char wrap_length[16], tab_spacing[16], esc_timeout[16], history_size[16];
    char click_speed[16], repeat_rate[16];
    char *wrap_result, *tab_result, *esc_result, *history_result;
    char *click_result, *repeat_result, *size_result, *shared_result;
    char *backup_result;
    char *shared_path;
    int esc_ms = old_esc_mode_timeout / 1000;
    int wrap_mode;
    const gboolean old_syntax_hl = edit_options.syntax_highlighting;
    const gboolean old_show_control_chars = edit_options.show_control_chars;
    const gboolean old_line_state = edit_options.line_state;
    const gboolean old_auto_save = auto_save_setup;
    gboolean shared = clipboard_shared_file != NULL && clipboard_shared_file[0] != '\0';

#ifdef ENABLE_NLS
    static gboolean i18n_flag = FALSE;

    if (!i18n_flag)
    {
        i18n_translate_array (wrap_str);
        i18n_translate_array (save_mode_str);
        i18n_flag = TRUE;
    }
#endif

    g_snprintf (wrap_length, sizeof (wrap_length), "%d", edit_options.word_wrap_line_length);
    g_snprintf (tab_spacing, sizeof (tab_spacing), "%d", TAB_SIZE);
    // kept in microseconds, asked for in milliseconds
    g_snprintf (esc_timeout, sizeof (esc_timeout), "%d", esc_ms);
    g_snprintf (history_size, sizeof (history_size), "%d", num_history_items_recorded);
    g_snprintf (click_speed, sizeof (click_speed), "%d", double_click_speed);
    g_snprintf (repeat_rate, sizeof (repeat_rate), "%d", mou_auto_repeat);

    if (edit_options.auto_para_formatting)
        wrap_mode = 1;
    else if (edit_options.typewriter_wrap)
        wrap_mode = 2;
    else
        wrap_mode = 0;

    first_page = page;
    shared_path = shared ? edit_path_with_tilde (clipboard_shared_file) : g_strdup ("");

    {
        quick_widget_t quick_widgets[] = {
            // clang-format off
            QUICK_START_PAGES (&pages_id),
            QUICK_PAGE (_ ("Editing")),
                QUICK_START_COLUMNS,
                    QUICK_START_GROUPBOX (_ ("Wrap mode")),
                        QUICK_RADIO (3, wrap_str, &wrap_mode, NULL),
                        QUICK_LABELED_INPUT (_ ("Word wrap line length:"), input_label_left,
                                             wrap_length, "edit-word-wrap", &wrap_result, NULL,
                                             FALSE, FALSE, INPUT_COMPLETE_NONE),
                    QUICK_STOP_GROUPBOX,
                    QUICK_START_GROUPBOX (_ ("Tabulation")),
                        QUICK_CHECKBOX (_ ("&Fake half tabs"), &edit_options.fake_half_tabs, NULL),
                        QUICK_CHECKBOX (_ ("&Backspace through tabs"),
                                        &edit_options.backspace_through_tabs, NULL),
                        QUICK_CHECKBOX (_ ("Fill tabs with &spaces"),
                                        &edit_options.fill_tabs_with_spaces, NULL),
                        QUICK_LABELED_INPUT (_ ("Tab spacing:"), input_label_left, tab_spacing,
                                             "edit-tab-spacing", &tab_result, NULL, FALSE, FALSE,
                                             INPUT_COMPLETE_NONE),
                    QUICK_STOP_GROUPBOX,
                QUICK_NEXT_COLUMN,
                    QUICK_START_GROUPBOX (_ ("Cursor and selection")),
                        QUICK_CHECKBOX (_ ("&Return does autoindent"),
                                        &edit_options.return_does_auto_indent, NULL),
                        QUICK_CHECKBOX (_ ("Pers&istent selection"),
                                        &edit_options.persistent_selections, NULL),
                        QUICK_CHECKBOX (_ ("Dese&lect after copying"),
                                        &edit_options.drop_selection_on_copy, NULL),
                        QUICK_CHECKBOX (_ ("Cursor be&yond end of line"),
                                        &edit_options.cursor_beyond_eol, NULL),
                        QUICK_CHECKBOX (_ ("C&ursor after inserted block"),
                                        &edit_options.cursor_after_inserted_block, NULL),
                        QUICK_CHECKBOX (_ ("&Group undo"), &edit_options.group_undo, NULL),
                    QUICK_STOP_GROUPBOX,
                    QUICK_START_GROUPBOX (_ ("Words for completion")),
                        QUICK_CHECKBOX (_ ("From the w&hole file"),
                                        &edit_options.complete_from_entire_file, NULL),
                        QUICK_CHECKBOX (_ ("From &all open files"),
                                        &edit_options.complete_from_all_files, NULL),
                    QUICK_STOP_GROUPBOX,
                QUICK_STOP_COLUMNS,
            QUICK_PAGE (_ ("View")),
                QUICK_START_COLUMNS,
                    QUICK_START_GROUPBOX (_ ("Text")),
                        QUICK_CHECKBOX (_ ("&Visible trailing spaces"), &edit_options.visible_tws,
                                        NULL),
                        QUICK_CHECKBOX (_ ("Visible &tabs"), &edit_options.visible_tabs, NULL),
                        QUICK_CHECKBOX (_ ("S&how control characters"),
                                        &edit_options.show_control_chars, NULL),
                        QUICK_CHECKBOX (_ ("Synta&x highlighting"),
                                        &edit_options.syntax_highlighting, NULL),
                        QUICK_CHECKBOX (_ ("Line &numbers"), &edit_options.line_state, NULL),
                        QUICK_CHECKBOX (_ ("Right &margin"), &edit_options.show_right_margin,
                                        NULL),
                    QUICK_STOP_GROUPBOX,
                QUICK_NEXT_COLUMN,
                    QUICK_START_GROUPBOX (_ ("Windows")),
                        QUICK_CHECKBOX (_ ("Full &path of the file"),
                                        &edit_options.state_full_filename, NULL),
                        QUICK_CHECKBOX (_ ("Sho&rt status line"), &edit_options.simple_statusbar,
                                        NULL),
                        QUICK_CHECKBOX (_ ("&Sticky windows"), &edit_options.sticky_windows, NULL),
                    QUICK_STOP_GROUPBOX,
                QUICK_STOP_COLUMNS,
            QUICK_PAGE (_ ("Files")),
                QUICK_START_GROUPBOX (_ ("Edit Save Mode")),
                    QUICK_RADIO (3, save_mode_str, &edit_options.save_mode, &save_mode_id),
                    QUICK_INPUT (edit_options.backup_ext, "edit-backup-ext", &backup_result,
                                 &backup_ext_id, FALSE, FALSE, INPUT_COMPLETE_NONE),
                QUICK_STOP_GROUPBOX,
                QUICK_START_GROUPBOX (_ ("Files")),
                    QUICK_CHECKBOX (_ ("Confir&m before saving"), &edit_options.confirm_save, NULL),
                    QUICK_CHECKBOX (_ ("Check &POSIX new line"), &edit_options.check_nl_at_eof,
                                    NULL),
                    QUICK_CHECKBOX (_ ("Save file &position"), &edit_options.save_position, NULL),
                    QUICK_LABELED_INPUT (_ ("Ask to open over:"), input_label_left,
                                         edit_options.filesize_threshold, "edit-file-size",
                                         &size_result, NULL, FALSE, FALSE, INPUT_COMPLETE_NONE),
                QUICK_STOP_GROUPBOX,
            QUICK_PAGE (_ ("Clipboard")),
                QUICK_START_GROUPBOX (_ ("Clipboard")),
                    QUICK_CHECKBOX (_ ("Copy to the termina&l, OSC 52"), &clipboard_osc52, NULL),
                    QUICK_CHECKBOX (_ ("Shar&e clipboard with mc"), &shared, &shared_id),
                    QUICK_LABELED_INPUT (_ ("File:"), input_label_left, shared_path,
                                         "edit-clipboard-file", &shared_result, &shared_path_id,
                                         FALSE, FALSE, INPUT_COMPLETE_FILENAMES),
                QUICK_STOP_GROUPBOX,
            QUICK_PAGE (_ ("Behavior")),
                QUICK_START_COLUMNS,
                    QUICK_START_GROUPBOX (_ ("Settings and history")),
                        QUICK_CHECKBOX (_ ("&Auto save setup"), &auto_save_setup, NULL),
                        QUICK_LABELED_INPUT (_ ("History size:"), input_label_left, history_size,
                                             "edit-history-size", &history_result, NULL, FALSE,
                                             FALSE, INPUT_COMPLETE_NONE),
                    QUICK_STOP_GROUPBOX,
                QUICK_NEXT_COLUMN,
                    QUICK_START_GROUPBOX (_ ("Keyboard")),
                        QUICK_LABELED_INPUT (_ ("Esc timeout, ms:"), input_label_left, esc_timeout,
                                             "edit-esc-timeout", &esc_result, NULL, FALSE, FALSE,
                                             INPUT_COMPLETE_NONE),
                    QUICK_STOP_GROUPBOX,
                    QUICK_START_GROUPBOX (_ ("Mouse")),
                        QUICK_CHECKBOX (_ ("Clic&k outside closes a dialog"), &mouse_close_dialog,
                                        NULL),
                        QUICK_LABELED_INPUT (_ ("Double click, ms:"), input_label_left,
                                             click_speed, "edit-double-click", &click_result, NULL,
                                             FALSE, FALSE, INPUT_COMPLETE_NONE),
                        QUICK_LABELED_INPUT (_ ("Button repeat, ms:"), input_label_left,
                                             repeat_rate, "edit-mouse-repeat", &repeat_result,
                                             NULL, FALSE, FALSE, INPUT_COMPLETE_NONE),
                    QUICK_STOP_GROUPBOX,
                QUICK_STOP_COLUMNS,
            QUICK_STOP_PAGES,
            QUICK_BUTTONS_OK_CANCEL,
            QUICK_END,
            // clang-format on
        };

        WRect r = { -1, -1, 0, 74 };

        quick_dialog_t qdlg = {
            .rect = r,
            .title = _ ("Editor options"),
            .help = "[Editor options]",
            .help_file = MCEDIT_HELP_FILE,
            .widgets = quick_widgets,
            .callback = edit_options_callback,
            .mouse_callback = NULL,
        };

        if (quick_dialog (&qdlg) == B_CANCEL)
        {
            g_free (shared_path);
            return;
        }
    }

    g_free (shared_path);
    g_free (clipboard_shared_file);
    clipboard_shared_file = shared ? edit_path_of_input (shared_result) : g_strdup ("");
    g_free (shared_result);

    if (!edit_options.cursor_beyond_eol)
        edit_editors_foreach (edit_reset_over_col);

    edit_option_set_int (wrap_result, 1, G_MAXINT, &edit_options.word_wrap_line_length);
    edit_option_set_int (tab_result, 1, G_MAXINT, &TAB_SIZE);
    // a single Esc waits this long for the rest of a key before it counts as Esc
    edit_option_set_int (esc_result, 1, G_MAXINT / 1000, &esc_ms);
    if (esc_ms != old_esc_mode_timeout / 1000)
        old_esc_mode_timeout = esc_ms * 1000;
    // 0: no history is kept
    edit_option_set_int (history_result, 0, G_MAXINT, &num_history_items_recorded);
    edit_option_set_int (click_result, 1, G_MAXINT, &double_click_speed);
    // the value goes to tv_usec, which must stay below one second
    edit_option_set_int (repeat_result, 1, 999, &mou_auto_repeat);
    edit_option_set_size (size_result, &edit_options.filesize_threshold);

    // a backup without an extension would be the file itself
    if (*backup_result != '\0')
    {
        g_free (edit_options.backup_ext);
        edit_options.backup_ext = backup_result;
    }
    else
        g_free (backup_result);

    edit_options.auto_para_formatting = wrap_mode == 1;
    edit_options.typewriter_wrap = wrap_mode == 2;

    if (edit_options.line_state != old_line_state)
    {
        // line numbers are now set by the user, not by plugin markers
        edit_marker_gutter_forget ();
        edit_options.line_state_width = edit_options.line_state ? LINE_STATE_WIDTH : 0;
    }

    // Load or unload syntax rules if the option has changed
    if (edit_options.syntax_highlighting != old_syntax_hl)
        edit_editors_foreach (edit_reload_syntax);

    // the cached column layout depends on the width of control characters
    if (edit_options.show_control_chars != old_show_control_chars)
        edit_editors_foreach (edit_layout_reset_cb);

    // save immediately because disabling auto-save also prevents saving this change on exit
    if (old_auto_save && !auto_save_setup)
        (void) save_setup ();
}

/* --------------------------------------------------------------------------------------------- */

/** The editor settings dialog. */

/* --------------------------------------------------------------------------------------------- */
