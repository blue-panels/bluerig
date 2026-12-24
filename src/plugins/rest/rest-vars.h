/** \file rest-vars.h
 *  \brief Header: the window of the variables of an operation of GraphQL
 */

#ifndef MC__REST_VARS_H
#define MC__REST_VARS_H

#include "lib/global.h"
#include "lib/widget.h"

#include "src/editor/editwindow.h"

/*** typedefs(not structures) and defined constants **********************************************/

typedef struct rest_vars_t rest_vars_t;

/*** enums ***************************************************************************************/

/*** structures declarations (and typedefs of structures)*****************************************/

/* A completion offered: what the list shows, what goes in, and what it is */
typedef struct
{
    char *label;
    char *insert;
    char *detail;
    char
        *ask;  // chosen, nothing goes in: the owner is told of it, to ask the server; NULL for none
} rest_vars_offer_t;

struct rest_vars_t
{
    WEditWindow window;
    WTextArea *area;
    char *operation;  // whose variables they are, on the first row, no part of the text; or NULL
    char *seen;       // the text as the owner knows it: a change of it is told
    int colors[DLG_COLOR_COUNT];
    /* The user changed the text */
    void (*changed) (rest_vars_t *vars, const char *text, void *data);
    /* Ctrl-Space, or a quote, a colon, a brace or a comma typed: what may be written at the byte
       @offset of @text, asked; the owner answers with rest_vars_offer ().  @asked: by Ctrl-Space,
       not by a character typed */
    void (*complete) (rest_vars_t *vars, const char *text, gsize offset, gboolean asked,
                      void *data);
    /* An offer with an ask was chosen */
    void (*ask) (rest_vars_t *vars, const char *ask, void *data);
    /* F5: the operation run */
    void (*run) (rest_vars_t *vars, void *data);
    /* The window is closed and gone */
    void (*destroyed) (rest_vars_t *vars, void *data);
    void *data;
};

/*** global variables defined in .c file *********************************************************/

/*** declarations of public functions ************************************************************/

/* A window of variables, not added yet */
rest_vars_t *rest_vars_new (const WRect *r);
/* The operation, NULL or empty for none, and the text; the text is not touched when it is that of
   the window already, so that the cursor stays where it is */
void rest_vars_set (rest_vars_t *vars, const char *operation, const char *text);
/* What Ctrl-Space does: what may be written at the cursor asked of the owner */
void rest_vars_complete_now (rest_vars_t *vars);
/* The completions offered at the cursor: a list there, the one chosen put in place of the word
   before the cursor; none: nothing */
void rest_vars_offer (rest_vars_t *vars, const rest_vars_offer_t *offers, gsize count);

/*** inline functions ****************************************************************************/

#endif /* MC__REST_VARS_H */
