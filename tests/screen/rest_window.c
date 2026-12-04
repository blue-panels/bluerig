/*
   src/plugins/rest - the window of a request on the screen of the editor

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

#define TEST_SUITE_NAME "/screen/rest"

#include "tests/mctest.h"

#include "tests/screen/editor.h"

#include "src/plugins/rest/rest-window.h"
#include "src/plugins/rest/rest-pairs.h"

/* --------------------------------------------------------------------------------------------- */

/* the REST client, a module of its own in bluerig, built into the test */
const mc_editor_plugin_t *mc_editor_plugin_register (void);

/* --------------------------------------------------------------------------------------------- */

/* The editor with the plugin, the window of a request opened from the menu Window */
static void
setup (void)
{
    editor_setup ("rest");
    (void) mc_editor_plugin_add (mc_editor_plugin_register ());
    editor_start ();
    key (KEY_F (9));
    type ("w");
    type ("e");
}

/* --------------------------------------------------------------------------------------------- */

static void
teardown (void)
{
    editor_teardown ();
}

/* --------------------------------------------------------------------------------------------- */

/* The window on the screen, the one with the focus */
static rest_window_t *
request (void)
{
    Widget *w = WIDGET (GROUP (dlg)->current->data);
    char *title = screen_text (0, 0, 12);

    ck_assert_str_eq (title, "REST request");
    g_free (title);
    return (rest_window_t *) w;
}

/* --------------------------------------------------------------------------------------------- */

/* @a found on the screen at @row, @col */
static void
ck_at (const char *a, int row, int col)
{
    int r, c;

    ck_assert_msg (screen_find (a, &r, &c), "not shown: %s", a);
    ck_assert_msg (r == row && c == col, "%s at %d,%d, not %d,%d", a, r, c, row, col);
}

/* --------------------------------------------------------------------------------------------- */

/* The method, the URL and Send on top, the tabs under them, the page of the first tab */
START_TEST (test_open)
{
    (void) request ();
    ck_at ("[ GET ]", 2, 2);
    ck_at ("[ Send ]", 2, SCREEN_COLS - 10);
    ck_at ("[ Params ] [ Authorization ] [ Headers ] [ Body ] [ Scripts ] [ Settings ]", 4, 2);
    ck_shown ("Key");
    ck_shown ("Ins add");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The keys go to the URL first; a hotkey of a tab shows its page alone */
START_TEST (test_tabs)
{
    type ("https://example.org/");
    ck_at ("https://example.org/", 2, 14);
    key (ALT ('b'));
    ck_shown ("The body: its mode");
    ck_assert (!shown ("Ins add"));
    ck_assert_int_eq (tabset_get_current (request ()->tabs), REST_PAGE_BODY);
    key (ALT ('h'));
    ck_shown ("Name");
    ck_assert (!shown ("The body: its mode"));
    key (ALT ('p'));
    ck_shown ("Key");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* Tab and the arrows go from widget to widget of the window, never to another window */
START_TEST (test_focus)
{
    rest_window_t *rw = request ();

    ck_assert (widget_get_state (WIDGET (rw->url), WST_FOCUSED));
    key ('\t');
    ck_assert (widget_get_state (WIDGET (rw->send), WST_FOCUSED));
    key (KEY_M_SHIFT | '\t');
    ck_assert (widget_get_state (WIDGET (rw->url), WST_FOCUSED));
    // the input takes no Up: the window does, not the editor, which would go to the file
    key (KEY_UP);
    ck_assert (widget_get_state (WIDGET (rw->method), WST_FOCUSED));
    // round: from the first widget to the last ones, the table of the page, the tabs
    key (KEY_UP);
    ck_assert (widget_get_state (WIDGET (rw->params->table), WST_FOCUSED));
    ck_assert ((rest_window_t *) GROUP (dlg)->current->data == rw);
    key ('\t');
    ck_assert (widget_get_state (WIDGET (rw->method), WST_FOCUSED));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* Enter on the method gives the list of methods: the one chosen is on the button */
START_TEST (test_method)
{
    key (KEY_UP);
    // the list runs its own loop: the keys typed once it is on the screen
    answer ("OPTIONS", T_DOWN T_DOWN T_ENTER);
    key ('\n');
    ck_assert (answered ());
    ck_at ("[ PUT ]", 2, 2);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The table of the parameters: Ins adds, Enter changes, Space switches, F8 deletes */
START_TEST (test_params)
{
    rest_window_t *rw = request ();
    const rest_pair_t *p;

    key ('\t');
    key ('\t');
    key ('\t');
    ck_assert (widget_get_state (WIDGET (rw->params->table), WST_FOCUSED));
    answer ("Value:", "page\t2" T_ENTER);
    key (KEY_IC);
    ck_assert (answered ());
    answer ("Value:", "per_page\t50" T_ENTER);
    key (KEY_IC);
    ck_assert (answered ());
    ck_assert_int_eq (rw->params->pairs->len, 2);
    ck_shown ("[x]|page");
    ck_shown ("[x]|per_page");

    // Space on the second: off
    key (' ');
    p = (const rest_pair_t *) g_ptr_array_index (rw->params->pairs, 1);
    ck_assert (!p->on);
    ck_shown ("[ ]|per_page");

    // Enter on the first: its value changed
    key (KEY_UP);
    answer ("Value:",
            "\t\025"
            "3" T_ENTER);
    key ('\n');
    ck_assert (answered ());
    p = (const rest_pair_t *) g_ptr_array_index (rw->params->pairs, 0);
    ck_assert_str_eq (p->value, "3");

    // F8 from the button bar deletes it, Del the other
    key (KEY_F (8));
    ck_assert_int_eq (rw->params->pairs->len, 1);
    key (KEY_DC);
    ck_assert_int_eq (rw->params->pairs->len, 0);
    ck_assert (!shown ("per_page"));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* Resized, the URL and the tabs grow and shrink with the window, Send stays at its right */
START_TEST (test_resize)
{
    rest_window_t *rw = request ();
    Widget *w = WIDGET (rw);
    const WRect r = w->rect;

    widget_set_size (w, r.y, r.x, r.lines - 4, r.cols - 20);
    widget_draw (WIDGET (dlg));
    ck_assert_int_eq (WIDGET (rw->send)->rect.x, r.x + r.cols - 20 - 10);
    ck_assert_int_eq (WIDGET (rw->url)->rect.cols, r.cols - 20 - 25);
    ck_assert_int_eq (WIDGET (rw->tabs)->rect.cols, r.cols - 20 - 4);
    ck_assert_int_eq (WIDGET (rw->pages[REST_PAGE_PARAMS])->rect.lines, r.lines - 4 - 6);
    ck_assert_int_eq (WIDGET (rw->pages[REST_PAGE_PARAMS])->rect.cols, r.cols - 20 - 2);
    ck_at ("[ Send ]", 2, SCREEN_COLS - 30);
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

/* The entry of the menu Window closes the window in front */
START_TEST (test_close)
{
    (void) request ();
    key (KEY_F (9));
    type ("w");
    type ("e");
    ck_assert (!shown ("REST request"));
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

int
main (void)
{
    TCase *tc_core;
    Suite *suite;
    SRunner *runner;
    int failed;

    tc_core = tcase_create ("Core");
    tcase_add_checked_fixture (tc_core, setup, teardown);
    tcase_add_test (tc_core, test_open);
    tcase_add_test (tc_core, test_tabs);
    tcase_add_test (tc_core, test_focus);
    tcase_add_test (tc_core, test_method);
    tcase_add_test (tc_core, test_params);
    tcase_add_test (tc_core, test_resize);
    tcase_add_test (tc_core, test_close);

    suite = suite_create (TEST_SUITE_NAME);
    suite_add_tcase (suite, tc_core);
    runner = srunner_create (suite);
    srunner_set_log (runner, "-");
    srunner_run_all (runner, CK_ENV);
    failed = srunner_ntests_failed (runner);
    srunner_free (runner);

    return failed == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

/* --------------------------------------------------------------------------------------------- */
