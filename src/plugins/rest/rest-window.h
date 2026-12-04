/** \file rest-window.h
 *  \brief Header: the window of a request of the REST client
 */

#ifndef MC__REST_WINDOW_H
#define MC__REST_WINDOW_H

#include "lib/global.h"
#include "lib/widget.h"

#include "src/editor/editwindow.h"

/*** typedefs(not structures) and defined constants **********************************************/

/*** enums ***************************************************************************************/

/* The tabs of a request, in the order of the row */
typedef enum
{
    REST_PAGE_PARAMS = 0,
    REST_PAGE_AUTH,
    REST_PAGE_HEADERS,
    REST_PAGE_BODY,
    REST_PAGE_SCRIPTS,
    REST_PAGE_SETTINGS,
    REST_PAGE_COUNT
} rest_page_id_t;

/*** structures declarations (and typedefs of structures)*****************************************/

typedef struct rest_window_t rest_window_t;

/*
 * The window of a request: a window of the editor whose group holds the method, the URL and Send
 * on top, a row of tabs under them and a page of widgets for each tab, the one of the current tab
 * seen.  It moves and resizes as any window, its widgets with it.
 */
struct rest_window_t
{
    WEditWindow window;

    WButton *method;
    WInput *url;
    WButton *send;
    WTabset *tabs;
    WGroup *pages[REST_PAGE_COUNT];
    struct rest_pairs_t *params;  // the pages of pairs among them
    struct rest_pairs_t *headers;

    dlg_colors_t colors;  // of its widgets: the dialog of the editor has none
    int hot_color;        // of a hotkey: yellow on the background of the editor

    // told when the window is destroyed: its owner forgets it
    void (*destroyed) (rest_window_t *rw, void *data);
    void *data;
};

/*** global variables defined in .c file *********************************************************/

/*** declarations of public functions ************************************************************/

/* The callback of a page: its background, then what a group does */
cb_ret_t rest_page_callback (Widget *w, Widget *sender, widget_msg_t msg, int parm, void *data);

rest_window_t *rest_window_new (const WRect *r);
void rest_window_show_page (rest_window_t *rw, rest_page_id_t page);

/*** inline functions ****************************************************************************/

#endif
