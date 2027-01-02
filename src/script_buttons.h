/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <glib.h>

#define SCRIPT_COUNT 16
typedef struct {
    char *label, *command;
    gboolean enabled;
} ScriptButton;

static inline void script_set(ScriptButton *b, const char *label, const char *command, gboolean enabled)
{
    ScriptButton next = {g_strdup(label), g_strdup(command), enabled};
    g_free(b->label); g_free(b->command);
    *b = next;
}

static inline void script_clear(ScriptButton *buttons)
{
    for (guint i=0;i<SCRIPT_COUNT;i++) {
        g_free(buttons[i].label); g_free(buttons[i].command);
        buttons[i]=(ScriptButton){0};
    }
}
static const char DEFAULT_CREATE_SHA[] =
    "f=%f; [ -n \"$f\" ] || exit 1; dir=$(dirname -- \"$f\"); "
    "base=$(basename -- \"$f\"); stem=${base%.*}; "
    "out=\"$dir/${stem}-SHA.txt\"; "
    "(cd -- \"$dir\" && sha256sum -- \"$base\") > \"$out\"; "
    "notify-send 'Directory Open SHA-256' \"Created ${stem}-SHA.txt\"";

static const char DEFAULT_VERIFY_SHA[] =
    "sumfile=%f; [ -n \"$sumfile\" ] || exit 1; "
    "dir=$(dirname -- \"$sumfile\"); base=$(basename -- \"$sumfile\"); "
    "tmp=$(mktemp); (cd -- \"$dir\" && sha256sum -c -- \"$base\") >\"$tmp\" 2>&1; "
    "rc=$?; if command -v zenity >/dev/null 2>&1; then "
    "zenity --text-info --title='Directory Open SHA-256 Verification' --width=620 --height=320 --filename=\"$tmp\"; "
    "else xdg-open \"$tmp\"; fi; rm -f \"$tmp\"; exit $rc";

static const char DEFAULT_CONVERT_FLAC[] =
    "mkdir -p %d/FLAC; for f in %F; do "
    "ffmpeg -hide_banner -loglevel warning -n -i \"$f\" -vn "
    "%d/FLAC/\"$(basename \"${f%.*}\").flac\"; done; "
    "notify-send 'Directory Open' 'FLAC conversion complete'";

static const char DEFAULT_CONVERT_MP3[] =
    "mkdir -p %d/MP3; for f in %F; do "
    "ffmpeg -hide_banner -loglevel warning -n -i \"$f\" -vn -q:a 2 "
    "%d/MP3/\"$(basename \"${f%.*}\").mp3\"; done; "
    "notify-send 'Directory Open' 'MP3 conversion complete'";

static inline void script_defaults(ScriptButton *buttons)
{
    for (guint i=0;i<SCRIPT_COUNT;i++) {
        g_autofree char *label=g_strdup_printf("Custom %u",i+1);
        script_set(&buttons[i],label,"",FALSE);
    }
    script_set(&buttons[4],"Create SHA256",DEFAULT_CREATE_SHA,TRUE);
    script_set(&buttons[6],"Verify SHA256",DEFAULT_VERIFY_SHA,TRUE);
    script_set(&buttons[8],"Convert to FLAC",DEFAULT_CONVERT_FLAC,TRUE);
    script_set(&buttons[9],"Convert to MP3",DEFAULT_CONVERT_MP3,TRUE);
    script_set(&buttons[12],"Protect","dopen:protect",TRUE);
    script_set(&buttons[13],"ToolTypes","dopen:tooltypes",TRUE);
}

static inline void script_read(ScriptButton *b,GKeyFile *key,const char *group)
{
    g_autofree char *label=g_key_file_get_string(key,group,"Label",NULL);
    g_autofree char *cmd=g_key_file_get_string(key,group,"Command",NULL);
    if(label && *label && cmd)
        script_set(b,label,cmd,g_key_file_get_boolean(key,group,"Enabled",NULL));
}

/* A separate file leaves both legacy buttons.ini and dev6+ workflow.ini intact.
 * Import editable slots in physical order, even if previously dragged elsewhere. */
static inline void script_load(ScriptButton *buttons,const char *path,const char *legacy)
{
    g_autoptr(GKeyFile) key=g_key_file_new();
    script_defaults(buttons);
    if(g_file_test(path,G_FILE_TEST_EXISTS)) {
        if(g_key_file_load_from_file(key,path,G_KEY_FILE_NONE,NULL))
            for(guint i=0;i<SCRIPT_COUNT;i++) {
                g_autofree char *group=g_strdup_printf("Script%u",i);
                script_read(&buttons[i],key,group);
            }
        return;
    }
    if(!g_key_file_load_from_file(key,legacy,G_KEY_FILE_NONE,NULL))return;
    guint n=0;
    for(guint i=0;i<48 && n<SCRIPT_COUNT;i++) {
        g_autofree char *group=g_strdup_printf("Button%u",i);
        if(g_key_file_get_boolean(key,group,"Editable",NULL))
            script_read(&buttons[n++],key,group);
    }
}

static inline gboolean script_save(const ScriptButton *buttons,const char *path,GError **error)
{
    g_autoptr(GKeyFile) key=g_key_file_new();
    for(guint i=0;i<SCRIPT_COUNT;i++) {
        g_autofree char *group=g_strdup_printf("Script%u",i);
        g_key_file_set_string(key,group,"Label",buttons[i].label);
        g_key_file_set_string(key,group,"Command",buttons[i].command);
        g_key_file_set_boolean(key,group,"Enabled",buttons[i].enabled);
    }
    g_autofree char *dir=g_path_get_dirname(path);
    if(g_mkdir_with_parents(dir,0700)!=0) {
        g_set_error_literal(error,G_FILE_ERROR,G_FILE_ERROR_FAILED,"Cannot create script configuration directory");
        return FALSE;
    }
    g_autofree char *data=g_key_file_to_data(key,NULL,NULL);
    return g_file_set_contents(path,data,-1,error);
}
