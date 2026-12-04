/*
   The REST client of the editor: the plugin.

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
 *  \brief Source: the plugin of the REST client
 *
 *  A module the editor loads from its directory of plugins.  It gives the menu Window the window
 *  of a request (rest-window.c): its entry opens it where the windows of the files are, brings it
 *  to the front, or closes it.
 */

#include <config.h>

#include "lib/global.h"
#include "lib/widget.h"
#include "lib/editor-plugin.h"

#include "rest-window.h"

/*** global variables ****************************************************************************/

/*** file scope macro definitions ****************************************************************/

/*** file scope type declarations ****************************************************************/

typedef struct
{
    mc_editor_host_t *host;
    rest_window_t *request;  // NULL when it is not open
} rest_t;

/*** forward declarations (file scope functions) *************************************************/

const mc_editor_plugin_t *mc_editor_plugin_register (void);

/*** file scope variables ************************************************************************/

/* --------------------------------------------------------------------------------------------- */
/*** file scope functions ************************************************************************/
/* --------------------------------------------------------------------------------------------- */

static void
rest_request_destroyed (rest_window_t *rw, void *data)
{
    rest_t *rest = (rest_t *) data;

    if (rest->request == rw)
        rest->request = NULL;
}

/* --------------------------------------------------------------------------------------------- */

static mc_ep_window_state_t
rest_request_state (void *data)
{
    rest_t *rest = (rest_t *) data;

    if (rest->request == NULL)
        return MC_EP_WINDOW_CLOSED;
    return rest->host->window_current (rest->host) == (void *) rest->request ? MC_EP_WINDOW_FOCUSED
                                                                             : MC_EP_WINDOW_OPEN;
}

/* --------------------------------------------------------------------------------------------- */

/* Open the window of a request where the windows of the files are, or bring it to the front */
static void
rest_request_show (void *data)
{
    rest_t *rest = (rest_t *) data;
    mc_editor_host_t *host = rest->host;
    WRect area;

    if (rest->request != NULL)
    {
        host->window_show (host, rest->request);
        return;
    }
    host->window_area (host, &area);
    rest->request = rest_window_new (&area);
    rest->request->destroyed = rest_request_destroyed;
    rest->request->data = rest;
    host->window_add (host, rest->request);
    // the URL first, once the window is on the screen and its group can give the focus
    widget_select (WIDGET (rest->request->url));
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_request_close (void *data)
{
    rest_t *rest = (rest_t *) data;

    if (rest->request != NULL)
        (void) rest->host->window_close (rest->host, rest->request);
}

/* --------------------------------------------------------------------------------------------- */

static void *
rest_request_window (void *data)
{
    return ((rest_t *) data)->request;
}

/* --------------------------------------------------------------------------------------------- */

static const mc_ep_window_kind_t rest_request_kind = {
    .name = "rest.request",
    .label = N_ ("R&EST request"),
    .state = rest_request_state,
    .show = rest_request_show,
    .close = rest_request_close,
    .window = rest_request_window,
};

/* --------------------------------------------------------------------------------------------- */

static void *
rest_plugin_open (mc_editor_host_t *host, void *editor_dialog)
{
    rest_t *rest;

    (void) editor_dialog;
    if (host->window_kind == NULL || host->window_add == NULL || host->window_close == NULL)
        return NULL;
    rest = g_new0 (rest_t, 1);
    rest->host = host;
    host->window_kind (host, &rest_request_kind, rest);
    return rest;
}

/* --------------------------------------------------------------------------------------------- */

static void
rest_plugin_close (void *plugin_data)
{
    // the editor has destroyed the windows before
    g_free (plugin_data);
}

/* --------------------------------------------------------------------------------------------- */

static const mc_editor_plugin_t rest_plugin = {
    .api_version = MC_EDITOR_PLUGIN_API_VERSION,
    .name = "rest",
    .display_name = N_ ("REST client"),
    .flags = MC_EPF_NONE,
    .open = rest_plugin_open,
    .close = rest_plugin_close,
    .summary = N_ ("The window of a request of the REST client"),
};

/* --------------------------------------------------------------------------------------------- */
/*** public functions ****************************************************************************/
/* --------------------------------------------------------------------------------------------- */

/* The entry of the module, which the editor calls when it loads it */
const mc_editor_plugin_t *
mc_editor_plugin_register (void)
{
    return &rest_plugin;
}

/* --------------------------------------------------------------------------------------------- */
