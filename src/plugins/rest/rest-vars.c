/*
   The REST client of the editor: the window of the variables of an operation of GraphQL.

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
 *  \brief Source: the window of the variables of an operation of GraphQL
 *
 *  A window of the editor, a WEditWindow, that holds a field of several lines, a WTextArea, with
 *  the JSON of the variables of the operation the cursor of a .graphql file is in.  What the
 *  text is and where it is kept is the owner's: the window tells it of each change, asks it what
 *  may be written at the cursor, and puts in the completion chosen of those it offers.
 */

#include <config.h>

#include <string.h>

#include "lib/global.h"
#include "lib/skin.h"
#include "lib/strutil.h"
#include "lib/tty/tty.h"
#include "lib/tty/key.h"
#include "lib/util.h"  // Q_ ()
#include "lib/widget.h"

#include "src/editor/edittree.h"  // edit_tree_cursor_color ()

#include "rest-vars.h"

/*** global variables ****************************************************************************/

/*** file scope macro definitions ****************************************************************/

/* The characters typed that ask for a completion by themselves: a key or a value comes next */
#define REST_VARS_TRIGGERS "\":{,["

/*** file scope type declarations ****************************************************************/

/* The commands of the button bar of the window, its own: the bar gives them to it */
enum
{
    REST_VARS_CMD_RUN = 20101
};

/*** forward declarations (file scope functions) *************************************************/

/*** file scope variables ************************************************************************/

/* --------------------------------------------------------------------------------------------- */
/*** file scope functions ************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* The byte offset of the cursor of the field in its text */
static gsize
rest_vars_cursor_offset (const WTextArea *area)
{
    gsize offset = 0;
    int i;

    for (i = 0; i < area->line && i < (int) area->lines->len; i++)
        offset += strlen (g_ptr_array_index (area->lines, i)) + 1;
    if (area->line < (int) area->lines->len)
    {
        const char *line = g_ptr_array_index (area->lines, area->line);
        const char *at = line;
        int c;

        for (c = 0; c < area->point && *at != '\0'; c++)
            at = g_utf8_next_char (at);
        offset += (gsize) (at - line);
    }
    return offset;
}

/* --------------------------------------------------------------------------------------------- */

/* The text changed: the owner told, and the text kept as the one it knows */
static gboolean
rest_vars_check_change (rest_vars_t *vars)
{
    char *text = textarea_get_text (vars->area);

    if (g_strcmp0 (text, vars->seen) == 0)
    {
        g_free (text);
        return FALSE;
    }
    g_free (vars->seen);
    vars->seen = text;
    if (vars->changed != NULL)
        vars->changed (vars, text, vars->data);
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_vars_ask (rest_vars_t *vars, gboolean asked)
{
    char *text = textarea_get_text (vars->area);

    if (vars->complete != NULL)
        vars->complete (vars, text, rest_vars_cursor_offset (vars->area), asked, vars->data);
    g_free (text);
}

/* --------------------------------------------------------------------------------------------- */

/* Of the line that tells whose the variables are */
static int
rest_vars_hint_color (void)
{
    return mc_skin_color_on ("editor", "_default_", "gray");
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_vars_draw_frame (rest_vars_t *vars)
{
    const WEditWindow *win = &vars->window;
    const Widget *w = CONST_WIDGET (vars);
    const gboolean active = widget_get_state (w, WST_FOCUSED);
    const int color = edit_window_frame_color (win, active);
    const char *title = _ ("Variables");
    int row;

    tty_setcolor (EDITOR_NORMAL_COLOR);
    for (row = 0; row < w->rect.lines; row++)
        tty_draw_hline (w->rect.y + row, w->rect.x, ' ', w->rect.cols);
    if (win->fullscreen != 0)
    {
        const Widget *h = CONST_WIDGET (w->owner);

        tty_setcolor (color);
        tty_draw_hline (h->rect.y, h->rect.x, ' ', h->rect.cols);
        widget_gotoyx (h, 0, 0);
        tty_print_string (str_term_trim (title, h->rect.cols - 7));
    }
    else
    {
        edit_window_draw_frame (win, color, active);
        if (w->rect.cols > 14)
        {
            tty_setcolor (color);
            widget_gotoyx (w, 0, 2);
            tty_printf ("[%s]", str_term_trim (title, w->rect.cols - 13));
        }
    }
    // whose they are, over the text
    if (w->rect.lines > 3 && w->rect.cols > 4)
    {
        tty_setcolor (rest_vars_hint_color ());
        tty_draw_hline (w->rect.y + 1, w->rect.x + 1, ' ', w->rect.cols - 2);
        widget_gotoyx (w, 1, 1);
        tty_print_string (
            str_term_trim (vars->operation != NULL ? vars->operation : "", w->rect.cols - 2));
    }
    // with the tabs of the row at the bottom, when there are others in it
    edit_window_draw_icons (win, color);
}

/* --------------------------------------------------------------------------------------------- */

/* The keys of the window on the button bar, F5 and the others the bar takes before the field */
static void
rest_vars_buttonbar (rest_vars_t *vars)
{
    WButtonBar *bb = buttonbar_find (DIALOG (WIDGET (vars)->owner));
    int i;

    if (bb == NULL)
        return;
    for (i = 2; i <= 9; i++)
        buttonbar_clear_label (bb, i, NULL);
    buttonbar_set_label_command (bb, 1, Q_ ("ButtonBar|Help"), CK_Help, NULL);
    buttonbar_set_label_command (bb, 5, _ ("Run"), REST_VARS_CMD_RUN, WIDGET (vars));
    buttonbar_set_label_command (bb, 9, Q_ ("ButtonBar|PullDn"), CK_Menu, NULL);
    buttonbar_set_label_command (bb, 10, Q_ ("ButtonBar|Quit"), CK_Quit, NULL);
    widget_draw (WIDGET (bb));
}

/* --------------------------------------------------------------------------------------------- */

static cb_ret_t
rest_vars_key (rest_vars_t *vars, int key)
{
    Widget *w = WIDGET (vars);
    cb_ret_t ret;

    if (key == KEY_F (5))
    {
        if (vars->run != NULL)
            vars->run (vars, vars->data);
        return MSG_HANDLED;
    }
    if (key == XCTRL (' '))
    {
        rest_vars_ask (vars, TRUE);
        return MSG_HANDLED;
    }
    ret = group_default_callback (w, NULL, MSG_KEY, key, NULL);
    // a quote, a colon, a brace, a comma typed: a key or a value comes, what it may be offered
    if (rest_vars_check_change (vars) && key > 0 && key < 0x80
        && strchr (REST_VARS_TRIGGERS, key) != NULL)
        rest_vars_ask (vars, FALSE);
    return ret;
}

/* --------------------------------------------------------------------------------------------- */

static cb_ret_t
rest_vars_callback (Widget *w, Widget *sender, widget_msg_t msg, int parm, void *data)
{
    rest_vars_t *vars = (rest_vars_t *) w;

    switch (msg)
    {
    case MSG_DRAW:
        rest_vars_draw_frame (vars);
        return group_default_callback (w, sender, msg, parm, data);

    case MSG_FOCUS:
        rest_vars_buttonbar (vars);
        MC_FALLTHROUGH;
    case MSG_UNFOCUS:
        if (widget_get_state (w, WST_VISIBLE))
            rest_vars_draw_frame (vars);
        return MSG_HANDLED;

    case MSG_ACTION:
        if (parm == REST_VARS_CMD_RUN)
        {
            if (vars->run != NULL)
                vars->run (vars, vars->data);
            return MSG_HANDLED;
        }
        return group_default_callback (w, sender, msg, parm, data);

    case MSG_KEY:
        return rest_vars_key (vars, parm);

    case MSG_PASTE:
    {
        const cb_ret_t ret = group_default_callback (w, sender, msg, parm, data);

        (void) rest_vars_check_change (vars);
        return ret;
    }

    case MSG_DESTROY:
        if (vars->destroyed != NULL)
            vars->destroyed (vars, vars->data);
        g_free (vars->operation);
        g_free (vars->seen);
        return group_default_callback (w, sender, msg, parm, data);

    default:
        return group_default_callback (w, sender, msg, parm, data);
    }
}

/* --------------------------------------------------------------------------------------------- */

static char *
rest_vars_title (const WEditWindow *win)
{
    (void) win;
    return g_strdup (_ ("Variables"));
}

/* --------------------------------------------------------------------------------------------- */

static gboolean
rest_vars_close (WEditWindow *win)
{
    WDialog *dialog = DIALOG (WIDGET (win)->owner);

    edit_window_destroy (win);
    widget_draw (WIDGET (dialog));
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

static const int *
rest_vars_get_colors (const Widget *w)
{
    rest_vars_t *vars = (rest_vars_t *) w;
    const int cursor = edit_tree_cursor_color ();

    vars->colors[DLG_COLOR_NORMAL] = EDITOR_NORMAL_COLOR;
    vars->colors[DLG_COLOR_FOCUS] = EDITOR_NORMAL_COLOR;
    vars->colors[DLG_COLOR_HOT_NORMAL] = EDITOR_NORMAL_COLOR;
    vars->colors[DLG_COLOR_HOT_FOCUS] = cursor;
    vars->colors[DLG_COLOR_SELECTED_NORMAL] = EDITOR_MARKED_COLOR;
    vars->colors[DLG_COLOR_SELECTED_FOCUS] = EDITOR_MARKED_COLOR;
    vars->colors[DLG_COLOR_TITLE] = EDITOR_BOLD_COLOR;
    vars->colors[DLG_COLOR_FRAME] = EDITOR_NORMAL_COLOR;
    return vars->colors;
}

/* --------------------------------------------------------------------------------------------- */

static const edit_window_class_t rest_vars_class = {
    .callback = rest_vars_callback,
    .get_title = rest_vars_title,
    .close = rest_vars_close,
    .min_lines = 4,
    .min_cols = 20,
};

/* --------------------------------------------------------------------------------------------- */
/*** public functions ****************************************************************************/
/* --------------------------------------------------------------------------------------------- */

rest_vars_t *
rest_vars_new (const WRect *r)
{
    rest_vars_t *vars = g_new0 (rest_vars_t, 1);
    WGroup *g = GROUP (vars);

    edit_window_init (&vars->window, r, &rest_vars_class);
    WIDGET (vars)->get_colors = rest_vars_get_colors;
    vars->area = textarea_new (2, 1, MAX (r->lines - 3, 1), MAX (r->cols - 2, 1), "");
    textarea_set_placeholder (vars->area,
                              _ ("The variables of the operation, JSON: Ctrl-Space completes"));
    group_add_widget_autopos (g, vars->area, WPOS_KEEP_ALL, NULL);
    vars->seen = g_strdup ("");
    return vars;
}

/* --------------------------------------------------------------------------------------------- */

void
rest_vars_set (rest_vars_t *vars, const char *operation, const char *text)
{
    char *now = textarea_get_text (vars->area);

    g_free (vars->operation);
    vars->operation = g_strdup (operation);
    if (g_strcmp0 (now, text) != 0)
    {
        textarea_set_text (vars->area, text != NULL ? text : "");
        g_free (vars->seen);
        vars->seen = g_strdup (text != NULL ? text : "");
    }
    g_free (now);
    if (widget_get_state (WIDGET (vars), WST_VISIBLE))
        widget_draw (WIDGET (vars));
}

/* --------------------------------------------------------------------------------------------- */

void
rest_vars_complete_now (rest_vars_t *vars)
{
    rest_vars_ask (vars, TRUE);
}

/* --------------------------------------------------------------------------------------------- */

void
rest_vars_offer (rest_vars_t *vars, const rest_vars_offer_t *offers, gsize count)
{
    WTextArea *area = vars->area;
    const Widget *aw = CONST_WIDGET (area);
    Listbox *list;
    int lines, cols = 20, chosen;
    gsize i;

    if (count == 0)
        return;
    for (i = 0; i < count; i++)
    {
        const int width = str_term_width1 (offers[i].label) + 2
            + (offers[i].detail != NULL ? str_term_width1 (offers[i].detail) : 0) + 4;

        cols = MAX (cols, width);
    }
    lines = (int) MIN (count, 12);
    list = listbox_window_centered_new (aw->rect.y + area->line - area->top + 1 + lines / 2 + 1,
                                        aw->rect.x + area->point - area->left + cols / 2, lines,
                                        cols, _ ("Variables"), NULL);
    for (i = 0; i < count; i++)
    {
        char *text = offers[i].detail != NULL && *offers[i].detail != '\0'
            ? g_strdup_printf ("%s  %s", offers[i].label, offers[i].detail)
            : g_strdup (offers[i].label);

        listbox_add_item_take (list->list, LISTBOX_APPEND_AT_END, 0, text, NULL, FALSE);
    }
    chosen = listbox_run (list);
    if (chosen >= 0 && chosen < (int) count && offers[chosen].ask != NULL)
    {
        if (vars->ask != NULL)
            vars->ask (vars, offers[chosen].ask, vars->data);
    }
    else if (chosen >= 0 && chosen < (int) count && area->line < (int) area->lines->len)
    {
        // the word before the cursor goes, the completion comes in its place
        char *line = g_ptr_array_index (area->lines, area->line);
        const char *at = line;
        const char *start;
        const char *insert =
            offers[chosen].insert != NULL ? offers[chosen].insert : offers[chosen].label;
        int c, start_point;
        char *before;

        for (c = 0; c < area->point && *at != '\0'; c++)
            at = g_utf8_next_char (at);
        start = at;
        start_point = area->point;
        while (start > line && (g_ascii_isalnum (start[-1]) || start[-1] == '_'))
        {
            start--;
            start_point--;
        }
        before = g_strndup (line, (gsize) (start - line));
        g_ptr_array_index (area->lines, area->line) =
            g_strconcat (before, insert, at, (char *) NULL);
        g_free (before);
        // the cursor after what is put
        area->point = start_point + (int) g_utf8_strlen (insert, -1);
        g_free (line);
        (void) rest_vars_check_change (vars);
    }
    widget_draw (WIDGET (vars));
}

/* --------------------------------------------------------------------------------------------- */
