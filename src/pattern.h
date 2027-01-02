/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <gio/gio.h>
#include <string.h>

/* Supported filename patterns: AmigaDOS #? (and familiar *), ?, alternatives
 * (foo|bar), and apostrophe escapes. Reject unsupported syntax rather than
 * silently broadening a recursive mutation. A blank pattern means no filter. */
static inline GRegex *
dopen_pattern_compile(const char *pattern, GError **error)
{
    if (!pattern || !*pattern) return NULL;
    if (!g_utf8_validate(pattern,-1,NULL) || strlen(pattern)>512) {
        g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,"Invalid or overly long filename pattern.");
        return NULL;
    }
    GString *regex=g_string_new("\\A(?:");
    guint depth=0;
    for (const char *p=pattern; *p; p=g_utf8_next_char(p)) {
        if (*p=='#' && p[1]=='?') {g_string_append(regex,".*");p++;}
        else if (*p=='*') g_string_append(regex,".*");
        else if (*p=='?') g_string_append_c(regex,'.');
        else if (*p=='(') {if(++depth>8) goto invalid;g_string_append(regex,"(?:");}
        else if (*p==')') {if(!depth) goto invalid;depth--;g_string_append_c(regex,')');}
        else if (*p=='|') {if(!depth) goto invalid;g_string_append_c(regex,'|');}
        else {
            if (*p=='\'') {p++;if(!*p) goto invalid;}
            else if (strchr("#~[]",*p)) goto invalid;
            g_autofree char *escaped=g_regex_escape_string(p,g_utf8_next_char(p)-p);
            g_string_append(regex,escaped);
        }
    }
    if(depth) goto invalid;
    g_string_append(regex,")\\z");
    GRegex *out=g_regex_new(regex->str,G_REGEX_CASELESS | G_REGEX_DOTALL | G_REGEX_OPTIMIZE,0,error);
    g_string_free(regex,TRUE);
    return out;
invalid:
    g_string_free(regex,TRUE);
    g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_INVALID_ARGUMENT,
        "Use #?, *, ?, (one|two), or apostrophe escapes; unsupported or unbalanced pattern.");
    return NULL;
}
static inline gboolean
dopen_pattern_matches(GRegex *regex,const char *name)
{
    return !regex || (name && g_utf8_validate(name,-1,NULL) && g_regex_match(regex,name,0,NULL));
}
