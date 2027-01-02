/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Included by main.c: configuration owns its data; widgets never own actions. */
static void show_configuration(AppState *state);
static void dispatch_command(AppState *state, const char *action);
static GtkWidget *make_script_bank(AppState *s);

static char *compat_path(void) { return g_build_filename(g_get_user_config_dir(),"dopen","workflow.ini",NULL); }
static void compat_error(AppState *s,const char *message) {
 GtkWidget *d=gtk_message_dialog_new(GTK_WINDOW(s->window),GTK_DIALOG_MODAL,GTK_MESSAGE_ERROR,GTK_BUTTONS_CLOSE,"%s",message);
 g_signal_connect_swapped(d,"response",G_CALLBACK(gtk_window_destroy),d);gtk_window_present(GTK_WINDOW(d));
}
static gboolean compat_validate_keys(DOpenConfig *c,GError **error) {
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++) {
  guint key=0;GdkModifierType mods=0;
  if(!*c->keys[i])continue;
  if(!gtk_accelerator_parse(c->keys[i],&key,&mods) || !key){g_set_error(error,G_KEY_FILE_ERROR,G_KEY_FILE_ERROR_INVALID_VALUE,"Invalid shortcut for %s",dopen_commands[i].label);return FALSE;}
  /* Arrow scrolling is deliberately reserved so it cannot alter selection. */
  if(!(mods & ~GDK_SHIFT_MASK) && (key==GDK_KEY_Up || key==GDK_KEY_Down || key==GDK_KEY_Left || key==GDK_KEY_Right || key==GDK_KEY_Home || key==GDK_KEY_End || key==GDK_KEY_Page_Up || key==GDK_KEY_Page_Down)) {g_set_error(error,G_KEY_FILE_ERROR,G_KEY_FILE_ERROR_INVALID_VALUE,"%s uses a reserved scrolling key",dopen_commands[i].label);return FALSE;}
  for(guint j=0;j<i;j++){guint k=0;GdkModifierType m=0;if(*c->keys[j] && gtk_accelerator_parse(c->keys[j],&k,&m) && gdk_keyval_to_lower(k)==gdk_keyval_to_lower(key) && m==mods){g_set_error(error,G_KEY_FILE_ERROR,G_KEY_FILE_ERROR_INVALID_VALUE,"Shortcut conflict: %s and %s",dopen_commands[j].label,dopen_commands[i].label);return FALSE;}}
 }
 return TRUE;
}
static gboolean compat_save(AppState *s) {
 g_autofree char *path=compat_path();g_autofree char *dir=g_path_get_dirname(path);g_autofree char *data=dopen_config_serialize(s->config,NULL);g_autoptr(GError) error=NULL;
 if(g_mkdir_with_parents(dir,0700)!=0 || !g_file_set_contents(path,data,-1,&error)){compat_error(s,error?error->message:"Cannot create configuration directory");return FALSE;}return TRUE;
}
static void compat_load(AppState *s) {
 g_autofree char *path=compat_path();g_autofree char *data=NULL;g_autoptr(GError) error=NULL;
 s->config=dopen_config_new();
 if(g_file_test(path,G_FILE_TEST_EXISTS)) {
  DOpenConfig *loaded=NULL;
  if(g_file_get_contents(path,&data,NULL,&error))loaded=dopen_config_parse(data,-1,&error);
  if(loaded && compat_validate_keys(loaded,&error)){dopen_config_free(s->config);s->config=loaded;return;}
  dopen_config_free(loaded);compat_error(s,error?error->message:"Invalid configuration");return;
 }
 /* Import every old populated slot into a separate bank. No shortcut assignment,
  * positional overwrite, or automatic renaming of a user's macro takes place. */
 g_autofree char *old=g_build_filename(g_get_user_config_dir(),"dopen","buttons.ini",NULL);g_autoptr(GKeyFile) key=g_key_file_new();
 if(g_key_file_load_from_file(key,old,G_KEY_FILE_NONE,NULL)) {
  gsize count=0;g_auto(GStrv) groups=g_key_file_get_groups(key,&count);DOpenBank *b=dopen_bank_new("Imported buttons.ini");
  for(guint i=0;i<count;i++) {
   g_autofree char *label=g_key_file_get_string(key,groups[i],"Label",NULL);g_autofree char *cmd=g_key_file_get_string(key,groups[i],"Command",NULL);
   if(!label || !*label || !cmd || !*cmd)continue;
   gboolean custom=g_key_file_get_boolean(key,groups[i],"Editable",NULL);
   g_autofree char *action=custom && !g_str_has_prefix(cmd,"dopen:")?g_strconcat("shell:",cmd,NULL):g_strdup(cmd);
   /* Unknown former internal actions remain explicit shell-free disabled slots. */
   if(!dopen_action_valid(action)){g_free(action);action=g_strdup("");g_autofree char *marked=g_strconcat(label," (unavailable)",NULL);g_free(label);label=g_strdup(marked);}
   g_ptr_array_add(b->buttons,dopen_button_new(label,action,""));
  }
  if(b->buttons->len)g_ptr_array_add(s->config->banks,b);else dopen_bank_free(b);
 }
 compat_save(s);
}
static char *action_hint(AppState *s,const char *action) {
 const char *id=g_str_has_prefix(action,"dopen:")?action+6:action;gint i=dopen_command_index(id);
 if(i<0)return g_strdup(g_str_has_prefix(action,"shell:")?"Custom shell macro":(*action?action:"Unassigned"));
 guint key=0;GdkModifierType mods=0;
 if(*s->config->keys[i] && gtk_accelerator_parse(s->config->keys[i],&key,&mods)){g_autofree char *label=gtk_accelerator_get_label(key,mods);return g_strdup_printf("%s (%s)",dopen_commands[i].label,label);}
 return g_strdup(dopen_commands[i].label);
}
static void compat_bank_rebuild(AppState *s);
static void bank_clicked(GtkButton *button,gpointer data) {
 AppState *s=data;guint slot=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button),"slot"));DOpenBank *b=g_ptr_array_index(s->config->banks,s->config->active);if(slot<b->buttons->len)dispatch_command(s,((DOpenButton*)g_ptr_array_index(b->buttons,slot))->primary);
}
static void bank_secondary(GtkGestureClick *gesture,int n,double x,double y,gpointer data) {
 AppState *s=data;(void)n;(void)x;(void)y;
 GtkWidget *button=gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture));guint slot=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button),"slot"));DOpenBank *b=g_ptr_array_index(s->config->banks,s->config->active);
 gtk_gesture_set_state(GTK_GESTURE(gesture),GTK_EVENT_SEQUENCE_CLAIMED);
 if(slot<b->buttons->len)dispatch_command(s,((DOpenButton*)g_ptr_array_index(b->buttons,slot))->secondary);
}
static void bank_selected(GObject *object,GParamSpec *spec,gpointer data) {
 AppState *s=data;(void)spec;guint i=gtk_drop_down_get_selected(GTK_DROP_DOWN(object));if(i<s->config->banks->len){s->config->active=i;compat_bank_rebuild(s);compat_save(s);}
}
static void configuration_clicked(GtkButton *b,gpointer data){(void)b;show_configuration(data);}
static void compat_bank_rebuild(AppState *s) {
 if(!s->bank_grid)return;
 GtkWidget *child;while((child=gtk_widget_get_first_child(s->bank_grid)))gtk_grid_remove(GTK_GRID(s->bank_grid),child);
 DOpenBank *b=g_ptr_array_index(s->config->banks,s->config->active);
 for(guint i=0;i<b->buttons->len;i++) {
  DOpenButton *item=g_ptr_array_index(b->buttons,i);GtkWidget *button=gtk_button_new_with_label(item->label);
  g_autofree char *left=action_hint(s,item->primary);g_autofree char *right=action_hint(s,item->secondary);g_autofree char *tip=g_strdup_printf("Left: %s\nRight: %s",left,right);gtk_widget_set_tooltip_text(button,tip);
  g_object_set_data(G_OBJECT(button),"slot",GUINT_TO_POINTER(i));g_signal_connect(button,"clicked",G_CALLBACK(bank_clicked),s);
  GtkGesture *click=gtk_gesture_click_new();gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click),GDK_BUTTON_SECONDARY);gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click),GTK_PHASE_CAPTURE);g_signal_connect(click,"pressed",G_CALLBACK(bank_secondary),s);gtk_widget_add_controller(button,GTK_EVENT_CONTROLLER(click));
  gtk_grid_attach(GTK_GRID(s->bank_grid),button,i%6,i/6,1,1);
 }
}
static void compat_bank_names(AppState *s) {
 GtkStringList *names=gtk_string_list_new(NULL);for(guint i=0;i<s->config->banks->len;i++)gtk_string_list_append(names,((DOpenBank*)g_ptr_array_index(s->config->banks,i))->name);
 g_signal_handlers_block_by_func(s->bank_selector,bank_selected,s);gtk_drop_down_set_model(GTK_DROP_DOWN(s->bank_selector),G_LIST_MODEL(names));gtk_drop_down_set_selected(GTK_DROP_DOWN(s->bank_selector),s->config->active);g_signal_handlers_unblock_by_func(s->bank_selector,bank_selected,s);g_object_unref(names);compat_bank_rebuild(s);
}
static GtkWidget *make_command_bank(AppState *s) {
 if(!s->config)compat_load(s);GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);s->bank_selector=gtk_drop_down_new(NULL,NULL);gtk_widget_set_hexpand(s->bank_selector,TRUE);GtkWidget *config=gtk_button_new_with_label("Configure…");g_signal_connect(config,"clicked",G_CALLBACK(configuration_clicked),s);gtk_box_append(GTK_BOX(row),s->bank_selector);gtk_box_append(GTK_BOX(row),config);gtk_box_append(GTK_BOX(box),row);
 s->bank_grid=gtk_grid_new();gtk_grid_set_column_homogeneous(GTK_GRID(s->bank_grid),TRUE);gtk_grid_set_column_spacing(GTK_GRID(s->bank_grid),3);gtk_grid_set_row_spacing(GTK_GRID(s->bank_grid),3);gtk_widget_add_css_class(box,"command-bank");GtkWidget *scroll=gtk_scrolled_window_new();gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),146);gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll),220);gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll),TRUE);gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),s->bank_grid);gtk_box_append(GTK_BOX(box),scroll);g_signal_connect(s->bank_selector,"notify::selected",G_CALLBACK(bank_selected),s);compat_bank_names(s);gtk_box_append(GTK_BOX(box),make_script_bank(s));return box;
}

typedef struct { AppState *app;DOpenConfig *draft;GtkWidget *dialog,*status,*selector,*name,*rows,*path;GtkWidget *keys[DOPEN_COMMAND_COUNT];guint bank; } ConfigEditor;
static void editor_free(gpointer data){ConfigEditor *e=data;dopen_config_free(e->draft);g_free(e);}
static void editor_message(ConfigEditor *e,const char *message){gtk_label_set_text(GTK_LABEL(e->status),message);}
static gboolean editor_collect(ConfigEditor *e) {
 DOpenBank *b=g_ptr_array_index(e->draft->banks,e->bank);const char *name=gtk_editable_get_text(GTK_EDITABLE(e->name));if(!*name){editor_message(e,"Bank name is required");return FALSE;}
 for(guint i=0;i<e->draft->banks->len;i++)if(i!=e->bank && g_str_equal(name,((DOpenBank*)g_ptr_array_index(e->draft->banks,i))->name)){editor_message(e,"Bank names must be unique");return FALSE;}
 g_free(b->name);b->name=g_strdup(name);
 for(GtkWidget *row=gtk_widget_get_first_child(e->rows);row;row=gtk_widget_get_next_sibling(row)) {
  guint i=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(row),"slot"));DOpenButton *v=g_ptr_array_index(b->buttons,i);GtkWidget *label=g_object_get_data(G_OBJECT(row),"label"),*left=g_object_get_data(G_OBJECT(row),"left"),*right=g_object_get_data(G_OBJECT(row),"right");
  const char *l=gtk_editable_get_text(GTK_EDITABLE(label)),*p=gtk_editable_get_text(GTK_EDITABLE(left)),*s=gtk_editable_get_text(GTK_EDITABLE(right));
  if(!*l || !dopen_action_valid(p) || !dopen_action_valid(s)){editor_message(e,"Each button needs a label and known action IDs or shell:macro (blank actions are allowed)");return FALSE;}
  g_free(v->label);g_free(v->primary);g_free(v->secondary);v->label=g_strdup(l);v->primary=g_strdup(p);v->secondary=g_strdup(s);
 }
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++){g_free(e->draft->keys[i]);e->draft->keys[i]=g_strdup(gtk_editable_get_text(GTK_EDITABLE(e->keys[i])));}
 return TRUE;
}
static void editor_render(ConfigEditor *e);
static void editor_button_action(GtkButton *button,gpointer data) {
 ConfigEditor *e=data;if(!editor_collect(e))return;DOpenBank *b=g_ptr_array_index(e->draft->banks,e->bank);guint slot=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(button),"slot"));const char *op=g_object_get_data(G_OBJECT(button),"op");
 if(g_str_equal(op,"add") && b->buttons->len<256)g_ptr_array_add(b->buttons,dopen_button_new("New button","",""));
 else if(slot<b->buttons->len) {
  if(g_str_equal(op,"remove"))g_ptr_array_remove_index(b->buttons,slot);
  else if(g_str_equal(op,"duplicate") && b->buttons->len<256){DOpenButton *v=g_ptr_array_index(b->buttons,slot);g_ptr_array_insert(b->buttons,slot+1,dopen_button_new(v->label,v->primary,v->secondary));}
  else {gint to=g_str_equal(op,"up")?(gint)slot-1:(gint)slot+1;if(to>=0 && to<(gint)b->buttons->len){gpointer v=b->buttons->pdata[slot];b->buttons->pdata[slot]=b->buttons->pdata[to];b->buttons->pdata[to]=v;}}
 }
 editor_render(e);
}
static GtkWidget *editor_op(ConfigEditor *e,const char *label,const char *op,guint slot,GCallback cb) {
 GtkWidget *b=gtk_button_new_with_label(label);g_object_set_data(G_OBJECT(b),"op",(gpointer)op);g_object_set_data(G_OBJECT(b),"slot",GUINT_TO_POINTER(slot));g_signal_connect(b,"clicked",cb,e);return b;
}
static void editor_bank_selected(GObject *obj,GParamSpec *spec,gpointer data) {
 ConfigEditor *e=data;(void)spec;guint selected=gtk_drop_down_get_selected(GTK_DROP_DOWN(obj));if(selected>=e->draft->banks->len || selected==e->bank)return;
 if(!editor_collect(e)){g_signal_handlers_block_by_func(obj,editor_bank_selected,e);gtk_drop_down_set_selected(GTK_DROP_DOWN(obj),e->bank);g_signal_handlers_unblock_by_func(obj,editor_bank_selected,e);return;}e->bank=selected;editor_render(e);
}
static void editor_render(ConfigEditor *e) {
 GtkWidget *child;while((child=gtk_widget_get_first_child(e->rows)))gtk_box_remove(GTK_BOX(e->rows),child);
 GtkStringList *names=gtk_string_list_new(NULL);for(guint i=0;i<e->draft->banks->len;i++)gtk_string_list_append(names,((DOpenBank*)g_ptr_array_index(e->draft->banks,i))->name);
 g_signal_handlers_block_by_func(e->selector,editor_bank_selected,e);gtk_drop_down_set_model(GTK_DROP_DOWN(e->selector),G_LIST_MODEL(names));gtk_drop_down_set_selected(GTK_DROP_DOWN(e->selector),e->bank);g_signal_handlers_unblock_by_func(e->selector,editor_bank_selected,e);g_object_unref(names);
 DOpenBank *b=g_ptr_array_index(e->draft->banks,e->bank);gtk_editable_set_text(GTK_EDITABLE(e->name),b->name);
 for(guint i=0;i<b->buttons->len;i++) {
  DOpenButton *v=g_ptr_array_index(b->buttons,i);GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,3),*label=gtk_entry_new(),*left=gtk_entry_new(),*right=gtk_entry_new();gtk_editable_set_text(GTK_EDITABLE(label),v->label);gtk_editable_set_text(GTK_EDITABLE(left),v->primary);gtk_editable_set_text(GTK_EDITABLE(right),v->secondary);
  GtkWidget *fields[]={label,left,right};for(guint k=0;k<3;k++){gtk_widget_set_hexpand(fields[k],TRUE);gtk_widget_set_tooltip_text(fields[k],k==0?"Button label":k==1?"Primary (left click) action":"Secondary (right click) action");gtk_box_append(GTK_BOX(row),fields[k]);}
  g_object_set_data(G_OBJECT(row),"slot",GUINT_TO_POINTER(i));g_object_set_data(G_OBJECT(row),"label",label);g_object_set_data(G_OBJECT(row),"left",left);g_object_set_data(G_OBJECT(row),"right",right);
  const char *labels[]={"↑","↓","Duplicate","Remove"},*ops[]={"up","down","duplicate","remove"};for(guint k=0;k<4;k++)gtk_box_append(GTK_BOX(row),editor_op(e,labels[k],ops[k],i,G_CALLBACK(editor_button_action)));
  gtk_box_append(GTK_BOX(e->rows),row);
 }
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++)gtk_editable_set_text(GTK_EDITABLE(e->keys[i]),e->draft->keys[i]);
}
static void editor_bank_action(GtkButton *button,gpointer data) {
 ConfigEditor *e=data;if(!editor_collect(e))return;const char *op=g_object_get_data(G_OBJECT(button),"op");
 if(g_str_equal(op,"remove")){if(e->draft->banks->len<=1){editor_message(e,"Keep at least one bank");return;}g_ptr_array_remove_index(e->draft->banks,e->bank);e->bank=MIN(e->bank,e->draft->banks->len-1);}
 else if(g_str_equal(op,"up") || g_str_equal(op,"down")){gint to=(gint)e->bank+(g_str_equal(op,"up")?-1:1);if(to>=0 && to<(gint)e->draft->banks->len){gpointer b=e->draft->banks->pdata[e->bank];e->draft->banks->pdata[e->bank]=e->draft->banks->pdata[to];e->draft->banks->pdata[to]=b;e->bank=to;}}
 else if(e->draft->banks->len<256){g_autofree char *name=NULL;for(guint n=1;;n++){g_free(name);name=g_strdup_printf("Bank %u",n);gboolean used=FALSE;for(guint i=0;i<e->draft->banks->len;i++)used|=g_str_equal(name,((DOpenBank*)g_ptr_array_index(e->draft->banks,i))->name);if(!used)break;}
  DOpenBank *b=g_str_equal(op,"duplicate")?dopen_bank_duplicate(g_ptr_array_index(e->draft->banks,e->bank),name):dopen_bank_new(name);g_ptr_array_add(e->draft->banks,b);e->bank=e->draft->banks->len-1;}
 editor_render(e);
}
static void editor_io(GtkButton *button,gpointer data) {
 ConfigEditor *e=data;const char *op=g_object_get_data(G_OBJECT(button),"op");g_autoptr(GError) error=NULL;
 if(g_str_equal(op,"reset")){dopen_config_free(e->draft);e->draft=dopen_config_new();e->bank=0;editor_render(e);editor_message(e,"Defaults restored in draft; Save to apply");return;}
 const char *path=gtk_editable_get_text(GTK_EDITABLE(e->path));if(!g_path_is_absolute(path)){editor_message(e,"Enter an absolute import/export filename");return;}
 if(g_str_equal(op,"import")){g_autofree char *text=NULL;DOpenConfig *c=NULL;if(g_file_get_contents(path,&text,NULL,&error))c=dopen_config_parse(text,-1,&error);if(c && !compat_validate_keys(c,&error)){dopen_config_free(c);c=NULL;}if(!c){editor_message(e,error?error->message:"Import failed");return;}dopen_config_free(e->draft);e->draft=c;e->bank=c->active;editor_render(e);editor_message(e,"Imported into draft; Save to apply. Shell macros run only when invoked.");}
 else {if(!editor_collect(e) || !compat_validate_keys(e->draft,&error)){if(error)editor_message(e,error->message);return;}g_autofree char *text=dopen_config_serialize(e->draft,NULL);if(!g_file_set_contents(path,text,-1,&error)){editor_message(e,error->message);return;}editor_message(e,"Configuration exported");}
}
static gboolean capture_shortcut(GtkEventControllerKey *controller,guint key,guint code,GdkModifierType mods,gpointer data) {
 (void)code;(void)data;if(key==GDK_KEY_Shift_L || key==GDK_KEY_Shift_R || key==GDK_KEY_Control_L || key==GDK_KEY_Control_R || key==GDK_KEY_Alt_L || key==GDK_KEY_Alt_R || key==GDK_KEY_Super_L || key==GDK_KEY_Super_R)return TRUE;
 GtkWidget *entry=gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(controller));if(key==GDK_KEY_Tab)return FALSE;
 if(key==GDK_KEY_BackSpace || key==GDK_KEY_Delete)gtk_editable_set_text(GTK_EDITABLE(entry),"");
 else {g_autofree char *name=gtk_accelerator_name(gdk_keyval_to_lower(key),mods & gtk_accelerator_get_default_mod_mask());gtk_editable_set_text(GTK_EDITABLE(entry),name);}return TRUE;
}
static void editor_response(GtkDialog *dialog,int response,gpointer data) {
 ConfigEditor *e=data;
 if(response==GTK_RESPONSE_OK){g_autoptr(GError) error=NULL;if(!editor_collect(e) || !compat_validate_keys(e->draft,&error)){if(error)editor_message(e,error->message);return;}
  DOpenConfig *old=e->app->config;e->draft->active=e->bank;e->app->config=e->draft;
  if(!compat_save(e->app)){e->app->config=old;return;}e->draft=NULL;dopen_config_free(old);compat_bank_names(e->app);
 }
 gtk_window_destroy(GTK_WINDOW(dialog));
}
static void show_configuration(AppState *s) {
 ConfigEditor *e=g_new0(ConfigEditor,1);e->app=s;g_autofree char *serialized=dopen_config_serialize(s->config,NULL);e->draft=dopen_config_parse(serialized,-1,NULL);e->bank=e->draft->active;
 e->dialog=gtk_dialog_new_with_buttons("DOpen Configuration",GTK_WINDOW(s->window),GTK_DIALOG_MODAL,"Cancel",GTK_RESPONSE_CANCEL,"Save",GTK_RESPONSE_OK,NULL);gtk_window_set_default_size(GTK_WINDOW(e->dialog),920,640);g_object_set_data_full(G_OBJECT(e->dialog),"editor",e,editor_free);
 GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,8),*notebook=gtk_notebook_new();gtk_widget_set_vexpand(notebook,TRUE);gtk_box_append(GTK_BOX(box),notebook);
 GtkWidget *shortcuts=gtk_box_new(GTK_ORIENTATION_VERTICAL,4),*scroll=gtk_scrolled_window_new();gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),shortcuts);gtk_notebook_append_page(GTK_NOTEBOOK(notebook),scroll,gtk_label_new("Commands & shortcuts"));
 GtkWidget *help=gtk_label_new("Click a shortcut field and press a sample combination; Backspace clears, Tab advances. Each command has one binding. Scrolling arrows are reserved. Run unbound actions below.");gtk_label_set_wrap(GTK_LABEL(help),TRUE);gtk_box_append(GTK_BOX(shortcuts),help);
 for(guint i=0;i<DOPEN_COMMAND_COUNT;i++) {
  GtkWidget *row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8),*label=gtk_label_new(dopen_commands[i].label),*id=gtk_label_new(dopen_commands[i].id);gtk_widget_set_size_request(label,180,-1);gtk_label_set_xalign(GTK_LABEL(label),0);gtk_widget_set_size_request(id,130,-1);gtk_label_set_xalign(GTK_LABEL(id),0);e->keys[i]=gtk_entry_new();gtk_widget_set_hexpand(e->keys[i],TRUE);gtk_editable_set_text(GTK_EDITABLE(e->keys[i]),e->draft->keys[i]);
  GtkEventController *capture=gtk_event_controller_key_new();gtk_event_controller_set_propagation_phase(capture,GTK_PHASE_CAPTURE);g_signal_connect(capture,"key-pressed",G_CALLBACK(capture_shortcut),NULL);gtk_widget_add_controller(e->keys[i],capture);
  gtk_box_append(GTK_BOX(row),label);gtk_box_append(GTK_BOX(row),id);gtk_box_append(GTK_BOX(row),e->keys[i]);gtk_box_append(GTK_BOX(shortcuts),row);
 }
 GtkWidget *banks=gtk_box_new(GTK_ORIENTATION_VERTICAL,5),*toolbar=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);e->selector=gtk_drop_down_new(NULL,NULL);gtk_box_append(GTK_BOX(toolbar),e->selector);
 const char *labels[]={"New bank","Duplicate bank","Remove bank","Bank ↑","Bank ↓"},*ops[]={"new","duplicate","remove","up","down"};for(guint i=0;i<5;i++)gtk_box_append(GTK_BOX(toolbar),editor_op(e,labels[i],ops[i],0,G_CALLBACK(editor_bank_action)));gtk_box_append(GTK_BOX(banks),toolbar);
 e->name=gtk_entry_new();gtk_entry_set_placeholder_text(GTK_ENTRY(e->name),"Unique bank name");gtk_box_append(GTK_BOX(banks),e->name);
 help=gtk_label_new("Label | Left click action | Right click action. Use command IDs from the Commands tab; shell: prefixes a custom macro. Macros: %f %F %d %D %n %%. Up to 256 banks and 256 buttons per bank.");gtk_label_set_wrap(GTK_LABEL(help),TRUE);gtk_box_append(GTK_BOX(banks),help);
 e->rows=gtk_box_new(GTK_ORIENTATION_VERTICAL,3);scroll=gtk_scrolled_window_new();gtk_widget_set_vexpand(scroll,TRUE);gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),e->rows);gtk_box_append(GTK_BOX(banks),scroll);gtk_box_append(GTK_BOX(banks),editor_op(e,"Add button","add",0,G_CALLBACK(editor_button_action)));gtk_notebook_append_page(GTK_NOTEBOOK(notebook),banks,gtk_label_new("Button banks"));
 GtkWidget *io=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,4);e->path=gtk_entry_new();gtk_widget_set_hexpand(e->path,TRUE);gtk_entry_set_placeholder_text(GTK_ENTRY(e->path),"Absolute import/export filename");gtk_box_append(GTK_BOX(io),e->path);gtk_box_append(GTK_BOX(io),editor_op(e,"Import","import",0,G_CALLBACK(editor_io)));gtk_box_append(GTK_BOX(io),editor_op(e,"Export","export",0,G_CALLBACK(editor_io)));gtk_box_append(GTK_BOX(io),editor_op(e,"Reset defaults","reset",0,G_CALLBACK(editor_io)));gtk_box_append(GTK_BOX(box),io);
 e->status=gtk_label_new("Changes apply only when saved. Imported shell commands run only when invoked.");gtk_label_set_wrap(GTK_LABEL(e->status),TRUE);gtk_box_append(GTK_BOX(box),e->status);gtk_box_append(GTK_BOX(gtk_dialog_get_content_area(GTK_DIALOG(e->dialog))),box);
 g_signal_connect(e->selector,"notify::selected",G_CALLBACK(editor_bank_selected),e);editor_render(e);g_signal_connect(e->dialog,"response",G_CALLBACK(editor_response),e);gtk_window_present(GTK_WINDOW(e->dialog));
}
