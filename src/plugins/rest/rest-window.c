/*
   The REST client of the editor: the window of a request.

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
 *  \brief Source: the window of a request of the REST client
 *
 *  rest_window_t inherits WEditWindow, which inherits WGroup: the frame, the moves and the
 *  resizes are those of any window of the editor.  Its group holds standard widgets only:
 *
 *    row 1   the method (a button: Enter gives the list of methods), the URL, Send
 *    row 3   the tabs (WTabset), a row inside the window
 *    row 5-  a page for each tab, a group of the widgets of that tab; the current one is seen
 *
 *  The widgets keep their places by their WPOS_ flags when the window is resized: the URL and the
 *  tabs grow with its width, Send stays at its right, a page grows both ways.
 */

#include <config.h>

#include <string.h>

#include "lib/global.h"
#include "lib/skin.h"
#include "lib/strutil.h"
#include "lib/tty/tty.h"
#include "lib/tty/key.h"
#include "lib/widget.h"
#include "lib/keybind.h"

#include "src/editor/edittree.h"

#include "rest-window.h"
#include "rest-pairs.h"

/*** global variables ****************************************************************************/

/*** file scope macro definitions ****************************************************************/

/* The rows of the window above the pages: the frame, the request line, a free row, the tabs, a
   free row */
#define REST_TOP_ROWS 5

/* The width of the method button: "[ OPTIONS ]" */
#define REST_METHOD_COLS 11

/*** file scope type declarations ****************************************************************/

/* The commands of the button bar of the window, its own: the bar gives them to it */
enum
{
    REST_CMD_NEW = 20001,
    REST_CMD_EDIT,
    REST_CMD_DELETE
};

/* The actions of the buttons, told apart in their callback */
enum
{
    REST_B_METHOD = 1000,
    REST_B_SEND
};

/*** forward declarations (file scope functions) *************************************************/

/*** file scope variables ************************************************************************/

static const char *const rest_page_labels[REST_PAGE_COUNT + 1] = {
    N_ ("&Params"), N_ ("&Authorization"), N_ ("&Headers"),
    N_ ("&Body"),   N_ ("S&cripts"),       N_ ("Se&ttings"),
    NULL,
};

/* What a page holds, till its widgets are made */
static const char *const rest_page_stubs[REST_PAGE_COUNT] = {
    N_ ("The parameters of the query: on, key, value"),
    N_ ("The authorization: its type and its values"),
    N_ ("The headers: on, name, value"),
    N_ ("The body: its mode, its type and its text"),
    N_ ("The scripts: before the request and after the response"),
    N_ ("The settings: redirects, cookies, timeout, the version of HTTP"),
};

static const char *const rest_methods[] = {
    "GET", "POST", "PUT", "PATCH", "DELETE", "HEAD", "OPTIONS",
};

/* --------------------------------------------------------------------------------------------- */
/*** file scope functions ************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* A page of a tab not made yet: a line of what it will hold */
static WGroup *
rest_stub_new (int y, int x, int lines, int cols)
{
    WGroup *g = g_new0 (WGroup, 1);
    const WRect r = { y, x, lines, cols };

    // not selectable: it holds no widget that takes the focus
    group_init (g, &r, rest_page_callback, NULL);
    return g;
}

/* --------------------------------------------------------------------------------------------- */

/* The commands of the button bar on a page of pairs */
static gboolean
rest_window_pairs_command (rest_window_t *rw, long command)
{
    const int page = tabset_get_current (rw->tabs);
    rest_pairs_t *pairs;

    if (page == REST_PAGE_PARAMS)
        pairs = rw->params;
    else if (page == REST_PAGE_HEADERS)
        pairs = rw->headers;
    else
        return FALSE;

    switch (command)
    {
    case REST_CMD_NEW:
        rest_pairs_add (pairs);
        return TRUE;
    case REST_CMD_EDIT:
        rest_pairs_edit (pairs);
        return TRUE;
    case REST_CMD_DELETE:
        rest_pairs_delete (pairs);
        return TRUE;
    default:
        return FALSE;
    }
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_window_draw_frame (rest_window_t *rw)
{
    const WEditWindow *win = &rw->window;
    const Widget *w = CONST_WIDGET (rw);
    const gboolean active = widget_get_state (w, WST_FOCUSED);
    const int color = edit_window_frame_color (win, active);
    const char *title = _ ("REST request");
    int row;

    // all of it: the widgets leave gaps, and a fullscreen window has no frame over its edges
    tty_setcolor (EDITOR_NORMAL_COLOR);
    for (row = 0; row < w->rect.lines; row++)
        tty_draw_hline (w->rect.y + row, w->rect.x, ' ', w->rect.cols);

    if (win->fullscreen != 0)
    {
        const Widget *h = CONST_WIDGET (w->owner);
        const int cols = h->rect.cols - 7;  // the buttons at the right

        tty_setcolor (color);
        tty_draw_hline (h->rect.y, h->rect.x, ' ', h->rect.cols);
        widget_gotoyx (h, 0, 0);
        tty_print_string (str_term_trim (title, MAX (cols, 0)));
    }
    else
    {
        const int cols = w->rect.cols - 13;  // the corners, the brackets, the buttons and a line

        edit_window_draw_frame (win, color, active);
        if (cols > 0)
        {
            tty_setcolor (color);
            widget_gotoyx (w, 0, 2);
            tty_print_char ('[');
            tty_print_string (str_term_trim (title, cols));
            tty_print_char (']');
        }
    }
    edit_window_draw_icons (win, color);
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_window_buttonbar (rest_window_t *rw)
{
    WButtonBar *bb = buttonbar_find (DIALOG (WIDGET (rw)->owner));
    int i;

    if (bb == NULL)
        return;
    for (i = 2; i <= 9; i++)
        buttonbar_clear_label (bb, i, NULL);
    buttonbar_set_label_command (bb, 1, _ ("Help"), CK_Help, NULL);
    buttonbar_set_label_command (bb, 3, _ ("New"), REST_CMD_NEW, WIDGET (rw));
    buttonbar_set_label_command (bb, 4, _ ("Edit"), REST_CMD_EDIT, WIDGET (rw));
    buttonbar_set_label_command (bb, 8, _ ("Delete"), REST_CMD_DELETE, WIDGET (rw));
    buttonbar_set_label_command (bb, 9, _ ("PullDn"), CK_Menu, NULL);
    buttonbar_set_label_command (bb, 10, _ ("Quit"), CK_Quit, NULL);
    widget_draw (WIDGET (bb));
}

/* --------------------------------------------------------------------------------------------- */

/* Enter on the method: the list of the methods, the one chosen on the button */
static void
rest_window_choose_method (rest_window_t *rw)
{
    char *current = button_get_text (rw->method);
    Listbox *list;
    int i, chosen;

    list = listbox_window_centered_new (-1, -1, G_N_ELEMENTS (rest_methods), REST_METHOD_COLS + 4,
                                        _ ("Method"), NULL);
    for (i = 0; i < (int) G_N_ELEMENTS (rest_methods); i++)
        LISTBOX_APPEND_TEXT (list, 0, rest_methods[i], NULL, FALSE);
    for (i = 0; i < (int) G_N_ELEMENTS (rest_methods); i++)
        if (strcmp (current, rest_methods[i]) == 0)
            listbox_set_current (list->list, i);
    g_free (current);

    chosen = listbox_run (list);
    if (chosen >= 0)
    {
        button_set_text (rw->method, rest_methods[chosen]);
        widget_draw (WIDGET (rw));
    }
}

/* --------------------------------------------------------------------------------------------- */

/* A button pressed; the window stays */
static int
rest_window_button (WButton *button, int action)
{
    rest_window_t *rw = (rest_window_t *) WIDGET (button)->owner;

    if (action == REST_B_METHOD)
        rest_window_choose_method (rw);
    // REST_B_SEND: the request is not sent yet
    return 0;
}

/* --------------------------------------------------------------------------------------------- */

static cb_ret_t
rest_window_callback (Widget *w, Widget *sender, widget_msg_t msg, int parm, void *data)
{
    rest_window_t *rw = (rest_window_t *) w;

    switch (msg)
    {
    case MSG_DRAW:
        rest_window_draw_frame (rw);
        return group_default_callback (w, sender, msg, parm, data);

    case MSG_FOCUS:
        rest_window_buttonbar (rw);
        MC_FALLTHROUGH;
    case MSG_UNFOCUS:
        // the frame shows whether the window has the focus
        if (widget_get_state (w, WST_VISIBLE))
            rest_window_draw_frame (rw);
        return MSG_HANDLED;

    case MSG_NOTIFY:
        if (sender == WIDGET (rw->tabs))
        {
            const int page = tabset_get_current (rw->tabs);

            rest_window_show_page (rw, (rest_page_id_t) page);
            return MSG_HANDLED;
        }
        return group_default_callback (w, sender, msg, parm, data);

    case MSG_KEY:
    {
        const GList *current = GROUP (rw)->current;

        // Tab goes from widget to widget before the widget sees it, as in a dialog: the editor
        // gives it to the window.  A widget that wants it has it
        if (current == NULL || !widget_get_options (WIDGET (current->data), WOP_WANT_TAB))
        {
            if (parm == '\t')
            {
                group_select_next_widget (GROUP (rw));
                return MSG_HANDLED;
            }
            if ((parm & ~(KEY_M_SHIFT | KEY_M_CTRL)) == '\t')
            {
                group_select_prev_widget (GROUP (rw));
                return MSG_HANDLED;
            }
        }
        if (group_default_callback (w, sender, msg, parm, data) == MSG_HANDLED)
            return MSG_HANDLED;
        // the arrows no widget takes go from widget to widget, as in a dialog: left to the
        // dialog of the editor they would go from window to window
        switch (keybind_lookup_keymap_command (dialog_map, parm))
        {
        case CK_Up:
        case CK_Left:
            group_select_prev_widget (GROUP (rw));
            return MSG_HANDLED;
        case CK_Down:
        case CK_Right:
            group_select_next_widget (GROUP (rw));
            return MSG_HANDLED;
        default:
            return MSG_NOT_HANDLED;
        }
    }

    case MSG_ACTION:
        if (rest_window_pairs_command (rw, parm))
            return MSG_HANDLED;
        return group_default_callback (w, sender, msg, parm, data);

    case MSG_DESTROY:
        if (rw->destroyed != NULL)
            rw->destroyed (rw, rw->data);
        return group_default_callback (w, sender, msg, parm, data);

    default:
        return group_default_callback (w, sender, msg, parm, data);
    }
}

/* --------------------------------------------------------------------------------------------- */

static char *
rest_window_title (const WEditWindow *win)
{
    (void) win;
    return g_strdup (_ ("REST request"));
}

/* --------------------------------------------------------------------------------------------- */

static gboolean
rest_window_close (WEditWindow *win)
{
    WDialog *dialog = DIALOG (WIDGET (win)->owner);

    edit_window_destroy (win);
    widget_draw (WIDGET (dialog));
    return TRUE;
}

/* --------------------------------------------------------------------------------------------- */

/* The colors of the widgets of the window: the editor's, the widget with the focus as the cursor
   of a tree */
static const int *
rest_window_get_colors (const Widget *w)
{
    rest_window_t *rw = (rest_window_t *) w;
    const int cursor = edit_tree_cursor_color ();

    rw->colors[DLG_COLOR_NORMAL] = EDITOR_NORMAL_COLOR;
    rw->colors[DLG_COLOR_FOCUS] = cursor;
    rw->colors[DLG_COLOR_HOT_NORMAL] = rw->hot_color;
    rw->colors[DLG_COLOR_HOT_FOCUS] = cursor;
    rw->colors[DLG_COLOR_SELECTED_NORMAL] = EDITOR_MARKED_COLOR;
    rw->colors[DLG_COLOR_SELECTED_FOCUS] = cursor;
    rw->colors[DLG_COLOR_TITLE] = EDITOR_BOLD_COLOR;
    rw->colors[DLG_COLOR_FRAME] = EDITOR_NORMAL_COLOR;
    return rw->colors;
}

/* --------------------------------------------------------------------------------------------- */

static const edit_window_class_t rest_window_class = {
    .callback = rest_window_callback,
    .get_title = rest_window_title,
    .close = rest_window_close,
    .min_lines = REST_TOP_ROWS + 4,
    .min_cols = 50,
};

/* --------------------------------------------------------------------------------------------- */
/*** public functions ****************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* A page: a group of the widgets of a tab, on the background of the window */
cb_ret_t
rest_page_callback (Widget *w, Widget *sender, widget_msg_t msg, int parm, void *data)
{
    if (msg == MSG_DRAW && widget_get_state (w, WST_VISIBLE))
    {
        int row;

        tty_setcolor (EDITOR_NORMAL_COLOR);
        for (row = 0; row < w->rect.lines; row++)
            tty_draw_hline (w->rect.y + row, w->rect.x, ' ', w->rect.cols);
    }
    return group_default_callback (w, sender, msg, parm, data);
}

/* --------------------------------------------------------------------------------------------- */

/**
 * Make the window of a request, empty: the method GET, no URL, the first tab.
 *
 * @param r where the window is, on the screen
 *
 * @return the window, to be put on the screen by window_add() of the host
 */
rest_window_t *
rest_window_new (const WRect *r)
{
    rest_window_t *rw = g_new0 (rest_window_t, 1);
    WGroup *g = GROUP (rw);
    const int cols = r->cols, lines = r->lines;
    const int send_x = cols - 2 - 8;  // "[ Send ]"
    const int url_x = 2 + REST_METHOD_COLS + 1;
    const char *labels[REST_PAGE_COUNT + 1];
    int i;

    edit_window_init (&rw->window, r, &rest_window_class);
    WIDGET (rw)->get_colors = rest_window_get_colors;
    rw->hot_color = mc_skin_color_on ("editor", "_default_", "yellow");

    // the request line; the coordinates are those in the window
    rw->method = button_new (1, 2, REST_B_METHOD, NORMAL_BUTTON, "GET", rest_window_button);
    group_add_widget_autopos (g, rw->method, WPOS_KEEP_LEFT | WPOS_KEEP_TOP, NULL);
    rw->url = input_new (1, url_x, input_colors, MAX (send_x - 1 - url_x, 4), "", "rest-url",
                         INPUT_COMPLETE_NONE);
    group_add_widget_autopos (g, rw->url, WPOS_KEEP_HORZ | WPOS_KEEP_TOP, NULL);
    rw->send = button_new (1, send_x, REST_B_SEND, NORMAL_BUTTON, _ ("&Send"), rest_window_button);
    group_add_widget_autopos (g, rw->send, WPOS_KEEP_RIGHT | WPOS_KEEP_TOP, NULL);

    for (i = 0; i < REST_PAGE_COUNT; i++)
        labels[i] = _ (rest_page_labels[i]);
    labels[REST_PAGE_COUNT] = NULL;
    rw->tabs = tabset_new (3, 2, MAX (cols - 4, 1), labels);
    tabset_set_gap (rw->tabs, 1);
    group_add_widget_autopos (g, rw->tabs, WPOS_KEEP_HORZ | WPOS_KEEP_TOP, NULL);

    // a page for each tab under the tabs, the widgets of a page placed in it once it is placed
    for (i = 0; i < REST_PAGE_COUNT; i++)
    {
        const int py = REST_TOP_ROWS, px = 1;
        const int plines = MAX (lines - REST_TOP_ROWS - 1, 3), pcols = MAX (cols - 2, 1);

        if (i == REST_PAGE_PARAMS)
        {
            rw->params = rest_pairs_new (py, px, plines, pcols, _ ("Parameter"), _ ("Key"));
            rw->pages[i] = GROUP (rw->params);
        }
        else if (i == REST_PAGE_HEADERS)
        {
            rw->headers = rest_pairs_new (py, px, plines, pcols, _ ("Header"), _ ("Name"));
            rw->pages[i] = GROUP (rw->headers);
        }
        else
            rw->pages[i] = rest_stub_new (py, px, plines, pcols);
        group_add_widget_autopos (g, rw->pages[i], WPOS_KEEP_ALL, NULL);

        if (i == REST_PAGE_PARAMS)
            rest_pairs_place (rw->params);
        else if (i == REST_PAGE_HEADERS)
            rest_pairs_place (rw->headers);
        else
            group_add_widget_autopos (rw->pages[i], label_new (0, 1, _ (rest_page_stubs[i])),
                                      WPOS_KEEP_LEFT | WPOS_KEEP_TOP, NULL);
        if (i != REST_PAGE_PARAMS)
            widget_hide (WIDGET (rw->pages[i]));
    }
    // the URL first
    widget_select (WIDGET (rw->url));

    return rw;
}

/* --------------------------------------------------------------------------------------------- */

/**
 * Show the page of a tab, the others hidden, and make that tab current.
 *
 * @param rw   the window
 * @param page the tab
 */
void
rest_window_show_page (rest_window_t *rw, rest_page_id_t page)
{
    int i;

    if (tabset_get_current (rw->tabs) != (int) page)
        tabset_set_current (rw->tabs, (int) page);
    for (i = 0; i < REST_PAGE_COUNT; i++)
        if (i != (int) page)
            widget_hide (WIDGET (rw->pages[i]));
    widget_show (WIDGET (rw->pages[page]));
    widget_draw (WIDGET (rw));
}

/* --------------------------------------------------------------------------------------------- */
