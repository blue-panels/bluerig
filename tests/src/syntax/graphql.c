/*
   tests/src/syntax/graphql.c -- the rules of misc/syntax/graphql.syntax

   Copyright (C) 2026
   Ilia Maslakov il.smind@gmail.com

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
   along with this program.  If not, see https://www.gnu.org/licenses/.
 */

#define TEST_SUITE_NAME "/src/syntax/graphql"

#include "tests/mctest.h"

#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include "lib/global.h"
#include "src/syntax/syntax.h"
#include "src/syntax/tokens.h"

/* The installed rules, read from the source tree: a Syntax file of the test's own includes
   them */
static char *tmpdir = NULL;
static char *syntax_file = NULL;
static syntax_rules_t *rules = NULL;

static const char *text = NULL;
static off_t text_len = 0;

/* --------------------------------------------------------------------------------------------- */

static int
get_byte (void *data, off_t byte_index)
{
    (void) data;

    return byte_index < 0 || byte_index >= text_len ? '\n' : (unsigned char) text[byte_index];
}

/* --------------------------------------------------------------------------------------------- */

static void
setup (void)
{
    FILE *f;
    syntax_select_t sel;

    tmpdir = g_dir_make_tmp ("mc-syntax-graphql-XXXXXX", NULL);
    ck_assert_ptr_nonnull (tmpdir);
    syntax_file = g_build_filename (tmpdir, "Syntax", (char *) NULL);

    f = fopen (syntax_file, "w");
    ck_assert_ptr_nonnull (f);
    fprintf (f, "file ..\\*\\\\.(?i:graphqls?|gql)$ GraphQL\\sFile\ninclude %s/graphql.syntax\n",
             TEST_SYNTAX_DIR);
    fclose (f);

    sel.type = NULL;
    sel.filename = "shop.gql";
    sel.first_line = "";
    ck_assert_int_eq (syntax_rules_load (syntax_file, &sel, &rules, NULL), 0);
    ck_assert_ptr_nonnull (rules);
}

/* --------------------------------------------------------------------------------------------- */

static void
teardown (void)
{
    syntax_rules_unref (rules);
    rules = NULL;
    unlink (syntax_file);
    g_free (syntax_file);
    syntax_file = NULL;
    rmdir (tmpdir);
    g_free (tmpdir);
    tmpdir = NULL;
}

/* --------------------------------------------------------------------------------------------- */

/* The kind of text of the byte @i: the scope of its token, after that of the token of its
   context when it has one of its own there; "" for none.  A new string */
static char *
scope_at (syntax_scanner_t *sc, off_t i)
{
    guint color;
    const char *fg = NULL;
    const char *bg;
    const char *attrs;
    const char *context;
    char *own;
    char *outer;
    char *both;

    color = syntax_rules_color_of (rules, syntax_state_at (sc, i));
    if (color == 0)
        return g_strdup ("");
    syntax_rules_color_spec (rules, color, &fg, &bg, &attrs);
    if (fg == NULL || !syntax_token_is (fg))
        return g_strdup ("");
    own = syntax_token_scope (fg);
    context = syntax_rules_color_scope (rules, color);
    if (context == NULL || !syntax_token_is (context))
        return own;
    outer = syntax_token_scope (context);
    both = g_strconcat (outer, " ", own, (char *) NULL);
    g_free (outer);
    g_free (own);
    return both;
}

/* --------------------------------------------------------------------------------------------- */

/* Every byte of the @nth (from 1) @needle in @s has the scope @expected, "" for none */
static void
check_scope (const char *s, const char *needle, int nth, const char *expected)
{
    syntax_scanner_t *sc;
    const char *p = s;
    off_t i;
    int n;

    for (n = 0; n < nth; n++)
    {
        p = strstr (n == 0 ? p : p + 1, needle);
        ck_assert_msg (p != NULL, "no %d of [%s] in the text", nth, needle);
    }

    text = s;
    text_len = (off_t) strlen (s);
    sc = syntax_scanner_new (rules, get_byte, NULL, text_len);
    for (i = p - s; i < (off_t) (p - s + strlen (needle)); i++)
    {
        char *got = scope_at (sc, i);

        ck_assert_msg (strcmp (got, expected) == 0,
                       "[%s] %d, byte %d [%c]: expected [%s], got [%s]", needle, nth,
                       (int) (i - (p - s)), s[i], expected, got);
        g_free (got);
    }
    syntax_scanner_free (sc);
}

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_type) { ck_assert_str_eq (syntax_rules_type (rules), "GraphQL File"); }
END_TEST

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_operation)
{
    const char *s = "query Orders($first: Int = 10, $status: OrderStatus) @cached(ttl: 60) {\n"
                    "  orders(first: $first, filter: {limit: 5}) { ...OrderFields __typename }\n"
                    "}\n";

    check_scope (s, "query", 1, "storage.type.function");
    check_scope (s, "Orders", 1, "entity.name.type.graphql");
    check_scope (s, "$first", 1, "variable.other.graphql");
    check_scope (s, "$first", 2, "variable.other.graphql");
    check_scope (s, "Int", 1, "entity.name.type.graphql");
    check_scope (s, "10", 1, "constant.numeric");
    check_scope (s, "OrderStatus", 1, "entity.name.type.graphql");
    check_scope (s, "@cached", 1, "storage.type.annotation");
    check_scope (s, "{", 1, "punctuation.section");
    check_scope (s, ":", 1, "punctuation.separator");
    check_scope (s, "...", 1, "keyword.operator");
    check_scope (s, "OrderFields", 1, "entity.name.type.graphql");
    check_scope (s, "__typename", 1, "support.function");
    // a word with a keyword inside is not the keyword
    check_scope (s, "orders", 1, "");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_values)
{
    const char *s = "f(a: 1.5e3, b: -42, c: true, d: null, e: \"x\\\"y\\u00e9\", g: PAID)\n";

    check_scope (s, "1.5e3", 1, "constant.numeric");
    check_scope (s, "-42", 1, "constant.numeric");
    check_scope (s, "true", 1, "constant.language");
    check_scope (s, "null", 1, "constant.language");
    check_scope (s, "\"x", 1, "string.quoted.double");
    check_scope (s, "\\\"", 1, "string.quoted.double constant.character.escape");
    check_scope (s, "\\u00e9", 1, "string.quoted.double constant.character.escape");
    // a value of an enum, capitals alone, is no type
    check_scope (s, "PAID", 1, "");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_schema_language)
{
    const char *s = "\"\"\"\nThe order, \\\"\"\" inside\n\"\"\"\n"
                    "type Order implements Node & Entity {\n"
                    "  legacyId: Int @deprecated(reason: \"use id\")\n"
                    "}\n"
                    "extend input Filter { limit: Int }\n";

    check_scope (s, "The order", 1, "string.quoted.double");
    check_scope (s, "\\\"\"\"", 1, "string.quoted.double constant.character.escape");
    check_scope (s, " inside", 1, "string.quoted.double");
    check_scope (s, "type", 1, "storage.type.class");
    check_scope (s, "implements", 1, "storage.modifier");
    check_scope (s, "Order", 1, "entity.name.type.graphql");
    check_scope (s, "Node", 1, "entity.name.type.graphql");
    check_scope (s, "&", 1, "keyword.operator");
    check_scope (s, "@deprecated", 1, "storage.type.annotation");
    check_scope (s, "extend", 1, "storage.modifier");
    check_scope (s, "input", 1, "storage.type.class");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

START_TEST (test_client_lines)
{
    const char *s = "# @endpoint {{base}}/graphql\n"
                    "query Q { a }\n"
                    "# @pre {%\n"
                    "# { \"first\": 5, \"token\": \"{{token}}\" }\n"
                    "# %}\n"
                    "# TODO: a comment\n"
                    "mutation M { b }\n";

    check_scope (s, "# @endpoint ", 1, "meta.preprocessor.graphql");
    check_scope (s, "{{base}}", 1, "meta.preprocessor.graphql");
    check_scope (s, "/graphql", 1, "meta.preprocessor.graphql");
    check_scope (s, "query", 1, "storage.type.function");
    check_scope (s, "# @pre {%", 1, "meta.preprocessor.graphql");
    // the lines of the block are of it, not comments nor GraphQL
    check_scope (s, "# { \"first\": 5", 1, "meta.preprocessor.graphql");
    check_scope (s, "{{token}}", 1, "meta.preprocessor.graphql");
    check_scope (s, "# %}", 1, "meta.preprocessor.graphql");
    check_scope (s, "# ", 5, "comment.line");
    check_scope (s, "TODO", 1, "comment.line keyword.other.todo");
    // after the block GraphQL goes on
    check_scope (s, "mutation", 1, "storage.type.function");
}
END_TEST

/* --------------------------------------------------------------------------------------------- */

int
main (void)
{
    TCase *tc_core;

    tc_core = tcase_create ("Core");
    tcase_add_checked_fixture (tc_core, setup, teardown);

    tcase_add_test (tc_core, test_type);
    tcase_add_test (tc_core, test_operation);
    tcase_add_test (tc_core, test_values);
    tcase_add_test (tc_core, test_schema_language);
    tcase_add_test (tc_core, test_client_lines);

    return mctest_run_all (tc_core);
}
