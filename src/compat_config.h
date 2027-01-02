/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <glib.h>

typedef struct { const char *id, *label, *key; } DOpenCommandSpec;
/* The single default map; the UI, dispatch and button hints all consult it. */
static const DOpenCommandSpec dopen_commands[] = {
 {"addicon","Add icon","<Control><Shift>i"}, {"selectall","Select all","<Control>a"},
 {"extract","Extract","<Control>e"}, {"checkfit","Check fit","<Control>f"},
 {"clone","Clone","<Control>l"}, {"comment","Comment","<Control><Shift>c"},
 {"copy","Copy","<Control>c"}, {"datestamp","Date stamp","<Control>d"},
 {"delete","Delete","<Control><Shift>d"}, {"edit","Edit","<Control><Shift>e"},
 {"getsizes","Get sizes","<Control>g"}, {"hexread","Hex read","<Control>h"},
 {"hunt","Hunt filenames","<Control><Shift>h"}, {"iconinfo","Icon information","<Control>i"},
 {"mkdir","New directory","<Control>m"}, {"move","Move","<Control><Shift>m"},
 {"selectnone","Select none","<Control>n"}, {"parent","Parent directory","<Control>p"},
 {"play","Play","<Control>y"}, {"print","Print","<Control><Shift>p"},
 {"protect","Protect","<Control>t"}, {"read","Read","<Control>r"},
 {"rename","Rename","<Control><Shift>r"}, {"root","Root directory","<Control>o"},
 {"run","Run","<Control>u"}, {"search","Search contents","<Control><Shift>s"},
 {"show","Show","<Control>s"}, {"configure","Configuration","F10"},
 {"quit","Quit","<Control>q"}, {"minimize","Minimize",""},
 {"switch","Switch active lister","space"}, {"address","Directory field","Return"},
 {"back","Previous buffer","<Alt>Left"}, {"forward","Next buffer","<Alt>Right"},
 {"maximize-right","Maximize right lister","minus"},
 {"maximize-left","Maximize left lister","backslash"}, {"center","Center listers","equal"},
 {"help","Help","F1"}, {"buffers","Directory buffers",""}, {"clearbuffers","Clear buffers",""}, {"listerconfig","Lister display",""},
 {"copyas","Copy as",""}, {"moveas","Move as",""}, {"clearsizes","Clear sizes",""},
 {"select","Select by pattern",""}, {"filter","Operation filter",""}, {"displayfilter","Display filter",""}, {"ansiread","ANSI read",""},
 {"execute","Execute",""}, {"loopplay","Loop play",""},
 {"duplicate","Duplicate",""}, {"newfile","New file",""}, {"link","Link",""},
 {"invert","Invert selection",""}, {"restore","Restore",""}, {"compare","Compare",""},
 {"checksum","Checksum",""}, {"assign","Assign",""}, {"open","Open",""},
 {"openwith","Open with",""}, {"syncpreview","Sync preview",""}, {"terminal","Terminal",""},
 {"info","Information",""}, {"archive","Archive actions",""}, {"refresh","Refresh",""},
 {"undo","Undo",""}, {"image","Image actions",""}, {"openopposite","Open opposite",""},
 {"tooltypes","Tool types",""}, {"extracthere","Extract here",""}, {"makelha","Create LHA",""},
 {"makezip","Create ZIP",""}, {"testarc","Test archive",""}, {"listarc","List archive",""},
 {"hidden","Show hidden files",""}, {"swap","Swap lister directories",""}
};
#define DOPEN_COMMAND_COUNT G_N_ELEMENTS(dopen_commands)

typedef struct { char *label, *primary, *secondary; } DOpenButton;
typedef struct { char *name; GPtrArray *buttons; } DOpenBank;
typedef struct { GPtrArray *banks; char *keys[DOPEN_COMMAND_COUNT]; guint active; } DOpenConfig;
static inline void dopen_button_free(gpointer p) {
 DOpenButton *b=p; g_free(b->label); g_free(b->primary); g_free(b->secondary); g_free(b);
}
static inline DOpenButton *dopen_button_new(const char *label,const char *left,const char *right) {
 DOpenButton *b=g_new0(DOpenButton,1); b->label=g_strdup(label); b->primary=g_strdup(left); b->secondary=g_strdup(right); return b;
}
static inline DOpenBank *dopen_bank_new(const char *name) {
 DOpenBank *b=g_new0(DOpenBank,1); b->name=g_strdup(name); b->buttons=g_ptr_array_new_with_free_func(dopen_button_free); return b;
}
static inline void dopen_bank_free(gpointer p) {
 DOpenBank *b=p; g_free(b->name); g_ptr_array_unref(b->buttons); g_free(b);
}
static inline gint dopen_command_index(const char *id) {
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++) if(g_strcmp0(id,dopen_commands[i].id)==0)return (gint)i;
 return -1;
}
static inline DOpenConfig *dopen_config_new(void) {
 DOpenConfig *c=g_new0(DOpenConfig,1); c->banks=g_ptr_array_new_with_free_func(dopen_bank_free);
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++)c->keys[i]=g_strdup(dopen_commands[i].key);
 static const char *pairs[][3]={
 {"Copy","copy","copyas"},{"Move","move","moveas"},{"Rename","rename","clone"},{"Delete","delete","restore"},
 {"Make Dir","mkdir","newfile"},{"Comment","comment","datestamp"},{"Protect","protect",""},{"Check Fit","checkfit",""},
 {"All","selectall","invert"},{"None","selectnone",""},{"Select","select","filter"},{"Get Sizes","getsizes","clearsizes"},
 {"Read","read","ansiread"},{"Hex Read","hexread",""},{"Show","show",""},{"Play","play","loopplay"},
 {"Run","run","execute"},{"Edit","edit","newfile"},{"Icon Info","iconinfo","addicon"},{"Print","print",""},
 {"Parent","parent","root"},{"Buffers","buffers","clearbuffers"},{"Hunt","hunt","search"},{"Extract","extract","extracthere"}
 };
 DOpenBank *b=dopen_bank_new("File workflow");
 for(guint i=0;i<G_N_ELEMENTS(pairs);i++)g_ptr_array_add(b->buttons,dopen_button_new(pairs[i][0],pairs[i][1],pairs[i][2]));
 g_ptr_array_add(c->banks,b);
 static const char *extras[][3]={
 {"Archive","archive","listarc"},{"Create LHA","makelha","testarc"},{"Create ZIP","makezip",""},
 {"Image actions","image",""},{"Compare","compare","checksum"},{"Sync preview","syncpreview",""},
 {"Terminal","terminal",""},{"Open with","openwith",""},{"Information","info","tooltypes"},
 {"Undo","undo","restore"},{"Refresh","refresh",""},{"Open opposite","openopposite","swap"},
 {"Link","link","duplicate"},{"Assign","assign",""},{"Show hidden","hidden",""},{"Lister display","listerconfig","displayfilter"}
 };
 b=dopen_bank_new("Linux & Amiga tools");
 for(guint i=0;i<G_N_ELEMENTS(extras);i++)g_ptr_array_add(b->buttons,dopen_button_new(extras[i][0],extras[i][1],extras[i][2]));
 g_ptr_array_add(b->buttons,dopen_button_new("Create SHA256","shell:"     "f=%f; [ -n \"$f\" ] || exit 1; dir=$(dirname -- \"$f\"); "
    "base=$(basename -- \"$f\"); stem=${base%.*}; "
    "out=\"$dir/${stem}-SHA.txt\"; "
    "(cd -- \"$dir\" && sha256sum -- \"$base\") > \"$out\"; "
    "notify-send 'Directory Open SHA-256' \"Created ${stem}-SHA.txt\"", ""));
 g_ptr_array_add(b->buttons,dopen_button_new("Verify SHA256","shell:"     "sumfile=%f; [ -n \"$sumfile\" ] || exit 1; "
    "dir=$(dirname -- \"$sumfile\"); base=$(basename -- \"$sumfile\"); "
    "tmp=$(mktemp); (cd -- \"$dir\" && sha256sum -c -- \"$base\") >\"$tmp\" 2>&1; "
    "rc=$?; if command -v zenity >/dev/null 2>&1; then "
    "zenity --text-info --title='Directory Open SHA-256 Verification' --width=620 --height=320 --filename=\"$tmp\"; "
    "else xdg-open \"$tmp\"; fi; rm -f \"$tmp\"; exit $rc", ""));
 g_ptr_array_add(b->buttons,dopen_button_new("Convert FLAC","shell:"     "mkdir -p %d/FLAC; for f in %F; do "
    "ffmpeg -hide_banner -loglevel warning -n -i \"$f\" -vn "
    "%d/FLAC/\"$(basename \"${f%.*}\").flac\"; done; "
    "notify-send 'Directory Open' 'FLAC conversion complete'", ""));
 g_ptr_array_add(b->buttons,dopen_button_new("Convert MP3","shell:"     "mkdir -p %d/MP3; for f in %F; do "
    "ffmpeg -hide_banner -loglevel warning -n -i \"$f\" -vn -q:a 2 "
    "%d/MP3/\"$(basename \"${f%.*}\").mp3\"; done; "
    "notify-send 'Directory Open' 'MP3 conversion complete'", ""));
 g_ptr_array_add(c->banks,b);return c;
}
static inline void dopen_config_free(DOpenConfig *c) {
 if(!c)return;g_ptr_array_unref(c->banks);for(guint i=0;i<DOPEN_COMMAND_COUNT;i++)g_free(c->keys[i]);g_free(c);
}
static inline DOpenBank *dopen_bank_duplicate(const DOpenBank *src,const char *name) {
 DOpenBank *b=dopen_bank_new(name); for(guint i=0;i<src->buttons->len;i++){DOpenButton *v=g_ptr_array_index(src->buttons,i);g_ptr_array_add(b->buttons,dopen_button_new(v->label,v->primary,v->secondary));}return b;
}
static inline gboolean dopen_action_valid(const char *s) {
 return s && (!*s || g_str_has_prefix(s,"shell:") || dopen_command_index(s)>=0 ||
 (g_str_has_prefix(s,"dopen:") && dopen_command_index(s+6)>=0));
}
static inline char *dopen_config_serialize(DOpenConfig *c,gsize *len) {
 GKeyFile *k=g_key_file_new();g_key_file_set_integer(k,"Configuration","Version",1);
 g_key_file_set_integer(k,"Configuration","Banks",c->banks->len);g_key_file_set_integer(k,"Configuration","Active",c->active);
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++)g_key_file_set_string(k,"Shortcuts",dopen_commands[i].id,c->keys[i]);
 for(guint i=0;i<c->banks->len;i++) {DOpenBank *b=g_ptr_array_index(c->banks,i);g_autofree char *group=g_strdup_printf("Bank %u",i);g_key_file_set_string(k,group,"Name",b->name);g_key_file_set_integer(k,group,"Buttons",b->buttons->len);
  for(guint j=0;j<b->buttons->len;j++){DOpenButton *v=g_ptr_array_index(b->buttons,j);g_autofree char *g=g_strdup_printf("Bank %u Button %u",i,j);g_key_file_set_string(k,g,"Label",v->label);g_key_file_set_string(k,g,"Primary",v->primary);g_key_file_set_string(k,g,"Secondary",v->secondary);}}
 char *data=g_key_file_to_data(k,len,NULL);g_key_file_unref(k);return data;
}
static inline DOpenConfig *dopen_config_parse(const char *data,gssize len,GError **error) {
 g_autoptr(GKeyFile) k=g_key_file_new(); if(!g_key_file_load_from_data(k,data,len,G_KEY_FILE_NONE,error))return NULL;
 gint n=g_key_file_get_integer(k,"Configuration","Banks",NULL);
 if(g_key_file_get_integer(k,"Configuration","Version",NULL)!=1 || n<1 || n>256){g_set_error_literal(error,G_KEY_FILE_ERROR,G_KEY_FILE_ERROR_INVALID_VALUE,"Unsupported configuration version or bank count (1–256)");return NULL;}
 DOpenConfig *c=dopen_config_new();g_ptr_array_set_size(c->banks,0);
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++)if(g_key_file_has_key(k,"Shortcuts",dopen_commands[i].id,NULL)){g_free(c->keys[i]);c->keys[i]=g_key_file_get_string(k,"Shortcuts",dopen_commands[i].id,NULL);}
 for(gint i=0;i<n;i++){
  g_autofree char *g=g_strdup_printf("Bank %d",i);g_autofree char *name=g_key_file_get_string(k,g,"Name",NULL);gint count=g_key_file_get_integer(k,g,"Buttons",NULL);
  if(!name || !*name || !g_utf8_validate(name,-1,NULL) || count<0 || count>256)goto invalid;
  for(guint z=0;z<c->banks->len;z++)if(g_str_equal(name,((DOpenBank*)g_ptr_array_index(c->banks,z))->name))goto invalid;
  DOpenBank *b=dopen_bank_new(name);g_ptr_array_add(c->banks,b);
  for(gint j=0;j<count;j++){
   g_autofree char *s=g_strdup_printf("Bank %d Button %d",i,j);g_autofree char *label=g_key_file_get_string(k,s,"Label",NULL);g_autofree char *left=g_key_file_get_string(k,s,"Primary",NULL);g_autofree char *right=g_key_file_get_string(k,s,"Secondary",NULL);
   if(!label || !*label || !dopen_action_valid(left) || !dopen_action_valid(right))goto invalid;
   g_ptr_array_add(b->buttons,dopen_button_new(label,left,right));
  }
 }
 gint active=g_key_file_get_integer(k,"Configuration","Active",NULL);c->active=(active>=0 && active<n)?(guint)active:0;return c;
invalid:
 dopen_config_free(c);g_set_error_literal(error,G_KEY_FILE_ERROR,G_KEY_FILE_ERROR_INVALID_VALUE,"Invalid or duplicate bank name, button count, label or action");return NULL;
}
