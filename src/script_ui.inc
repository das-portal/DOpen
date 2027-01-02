/* SPDX-License-Identifier: GPL-3.0-or-later */
static char *script_path(void)
{
    return g_build_filename(g_get_user_config_dir(),"dopen","scripts.ini",NULL);
}

static void script_refresh(AppState *s)
{
    for(guint i=0;i<SCRIPT_COUNT;i++) {
        ScriptButton *b=&s->scripts[i];
        GtkWidget *w=s->script_widgets[i];
        gtk_button_set_label(GTK_BUTTON(w),b->label);
        g_autofree char *tip=g_strdup_printf("%s%s\nRight-click to configure; drag to reorder",
            b->enabled && *b->command ? "Run: " : "Configure: ",
            b->enabled && *b->command ? b->command : b->label);
        gtk_widget_set_tooltip_text(w,tip);
        if(b->enabled && *b->command)gtk_widget_remove_css_class(w,"dim-label");
        else gtk_widget_add_css_class(w,"dim-label");
    }
}

typedef struct {
    AppState *app;
    GtkWidget *label[SCRIPT_COUNT],*command[SCRIPT_COUNT],*enabled[SCRIPT_COUNT];
} ScriptEditor;

static void script_editor_response(GtkDialog *dialog,int response,gpointer data)
{
    ScriptEditor *e=data;
    if(response==GTK_RESPONSE_ACCEPT) {
        ScriptButton draft[SCRIPT_COUNT]={0};
        for(guint i=0;i<SCRIPT_COUNT;i++) {
            const char *label=gtk_editable_get_text(GTK_EDITABLE(e->label[i]));
            const char *cmd=gtk_editable_get_text(GTK_EDITABLE(e->command[i]));
            if(!*label || (g_str_has_prefix(cmd,"dopen:") && dopen_command_index(cmd+6)<0)) {
                compat_error(e->app,"Each script needs a label. Internal actions must use a valid dopen: command ID.");
                script_clear(draft);return;
            }
            script_set(&draft[i],label,cmd,gtk_check_button_get_active(GTK_CHECK_BUTTON(e->enabled[i])));
        }
        g_autofree char *path=script_path();g_autoptr(GError) error=NULL;
        if(!script_save(draft,path,&error)) {
            compat_error(e->app,error->message);script_clear(draft);return;
        }
        script_clear(e->app->scripts);
        memcpy(e->app->scripts,draft,sizeof draft);
        script_refresh(e->app);
    }
    gtk_window_destroy(GTK_WINDOW(dialog));
}
static void script_configure(AppState *s,guint slot)
{
    GtkWidget *dialog=gtk_dialog_new_with_buttons("Configure scripted buttons",GTK_WINDOW(s->window),
        GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,"Cancel",GTK_RESPONSE_CANCEL,"Save",GTK_RESPONSE_ACCEPT,NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog),900,650);
    ScriptEditor *e=g_new0(ScriptEditor,1);e->app=s;
    g_object_set_data_full(G_OBJECT(dialog),"script-editor",e,g_free);
    GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *help=gtk_label_new("Edit labels and shell commands, or enter dopen:protect / dopen:tooltypes.\n%f first selected item · %F all selected · %d source drawer · %D destination drawer · %n name · %% percent.\nScripts are not covered by Undo. Enable only commands you trust. Drag buttons in the main window to reorder.");
    gtk_label_set_wrap(GTK_LABEL(help),TRUE);gtk_label_set_xalign(GTK_LABEL(help),0);
    gtk_widget_set_margin_start(help,8);gtk_widget_set_margin_end(help,8);gtk_widget_set_margin_top(help,8);
    gtk_box_append(GTK_BOX(content),help);
    GtkWidget *scroll=gtk_scrolled_window_new(),*grid=gtk_grid_new();
    gtk_widget_set_vexpand(scroll,TRUE);gtk_grid_set_column_spacing(GTK_GRID(grid),8);
    gtk_grid_set_row_spacing(GTK_GRID(grid),5);gtk_widget_set_margin_start(grid,8);
    gtk_widget_set_margin_end(grid,8);gtk_widget_set_margin_top(grid,8);
    const char *headers[]={"Slot","Enabled","Button label","Shell command / internal action"};
    for(guint j=0;j<4;j++)gtk_grid_attach(GTK_GRID(grid),gtk_label_new(headers[j]),j,0,1,1);
    for(guint i=0;i<SCRIPT_COUNT;i++) {
        ScriptButton *b=&s->scripts[i];
        g_autofree char *number=g_strdup_printf("%u",i+1);
        e->enabled[i]=gtk_check_button_new();gtk_check_button_set_active(GTK_CHECK_BUTTON(e->enabled[i]),b->enabled);
        e->label[i]=gtk_entry_new();gtk_editable_set_text(GTK_EDITABLE(e->label[i]),b->label);
        gtk_editable_set_width_chars(GTK_EDITABLE(e->label[i]),18);
        e->command[i]=gtk_entry_new();gtk_editable_set_text(GTK_EDITABLE(e->command[i]),b->command);
        gtk_widget_set_hexpand(e->command[i],TRUE);
        gtk_grid_attach(GTK_GRID(grid),gtk_label_new(number),0,i+1,1,1);
        gtk_grid_attach(GTK_GRID(grid),e->enabled[i],1,i+1,1,1);
        gtk_grid_attach(GTK_GRID(grid),e->label[i],2,i+1,1,1);
        gtk_grid_attach(GTK_GRID(grid),e->command[i],3,i+1,1,1);
    }
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),grid);
    gtk_box_append(GTK_BOX(content),scroll);
    g_signal_connect(dialog,"response",G_CALLBACK(script_editor_response),e);
    gtk_window_present(GTK_WINDOW(dialog));
    if(slot<SCRIPT_COUNT)gtk_widget_grab_focus(e->label[slot]);
}
static void script_config_clicked(GtkButton *button,gpointer data)
{ (void)button;script_configure(data,0); }
static guint script_slot(GtkWidget *w)
{ return GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(w),"script-slot")); }
static void script_clicked(GtkButton *button,gpointer data)
{
    AppState *s=data;guint i=script_slot(GTK_WIDGET(button));ScriptButton *b=&s->scripts[i];
    if(!b->enabled || !*b->command){script_configure(s,i);return;}
    if(g_str_has_prefix(b->command,"dopen:"))dispatch_command(s,b->command);
    else run_macro(s,b->command);
}
static void script_secondary(GtkGestureClick *gesture,int n,double x,double y,gpointer data)
{
    (void)n;(void)x;(void)y;
    gtk_gesture_set_state(GTK_GESTURE(gesture),GTK_EVENT_SEQUENCE_CLAIMED);
    script_configure(data,script_slot(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture))));
}
static GdkContentProvider *script_drag(GtkDragSource *source,double x,double y,gpointer data)
{
    (void)x;(void)y;(void)data;
    GValue v=G_VALUE_INIT;g_value_init(&v,G_TYPE_UINT);
    g_value_set_uint(&v,script_slot(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(source))));
    GdkContentProvider *provider=gdk_content_provider_new_for_value(&v);g_value_unset(&v);return provider;
}
static gboolean script_drop(GtkDropTarget *target,const GValue *v,double x,double y,gpointer data)
{
    (void)x;(void)y;
    AppState *s=data;guint from=g_value_get_uint(v),to=script_slot(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(target)));
    if(from>=SCRIPT_COUNT || from==to)return FALSE;
    ScriptButton tmp=s->scripts[to];s->scripts[to]=s->scripts[from];s->scripts[from]=tmp;
    g_autofree char *path=script_path();g_autoptr(GError) error=NULL;
    if(!script_save(s->scripts,path,&error)) {
        tmp=s->scripts[to];s->scripts[to]=s->scripts[from];s->scripts[from]=tmp;
        compat_error(s,error->message);return FALSE;
    }
    script_refresh(s);return TRUE;
}
static GtkWidget *make_script_bank(AppState *s)
{
    g_autofree char *path=script_path(),*legacy=g_build_filename(g_get_user_config_dir(),"dopen","buttons.ini",NULL);
    script_load(s->scripts,path,legacy);
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,3),*row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    GtkWidget *label=gtk_label_new("Scripted buttons"),*configure=gtk_button_new_with_label("Configure scripts…");
    gtk_label_set_xalign(GTK_LABEL(label),0);gtk_widget_set_hexpand(label,TRUE);
    gtk_box_append(GTK_BOX(row),label);gtk_box_append(GTK_BOX(row),configure);
    g_signal_connect(configure,"clicked",G_CALLBACK(script_config_clicked),s);
    gtk_box_append(GTK_BOX(box),row);
    GtkWidget *grid=gtk_grid_new();gtk_grid_set_column_homogeneous(GTK_GRID(grid),TRUE);
    gtk_grid_set_row_spacing(GTK_GRID(grid),3);gtk_grid_set_column_spacing(GTK_GRID(grid),3);
    for(guint i=0;i<SCRIPT_COUNT;i++) {
        GtkWidget *button=gtk_button_new();s->script_widgets[i]=button;
        g_object_set_data(G_OBJECT(button),"script-slot",GUINT_TO_POINTER(i));
        g_signal_connect(button,"clicked",G_CALLBACK(script_clicked),s);
        GtkGesture *gesture=gtk_gesture_click_new();gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(gesture),GDK_BUTTON_SECONDARY);
        gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(gesture),GTK_PHASE_CAPTURE);
        g_signal_connect(gesture,"pressed",G_CALLBACK(script_secondary),s);gtk_widget_add_controller(button,GTK_EVENT_CONTROLLER(gesture));
        GtkDragSource *drag=gtk_drag_source_new();gtk_drag_source_set_actions(drag,GDK_ACTION_MOVE);
        g_signal_connect(drag,"prepare",G_CALLBACK(script_drag),s);gtk_widget_add_controller(button,GTK_EVENT_CONTROLLER(drag));
        GtkDropTarget *drop=gtk_drop_target_new(G_TYPE_UINT,GDK_ACTION_MOVE);
        g_signal_connect(drop,"drop",G_CALLBACK(script_drop),s);gtk_widget_add_controller(button,GTK_EVENT_CONTROLLER(drop));
        // Four original groups, laid out as two permanent rows of eight.
        gtk_grid_attach(GTK_GRID(grid),button,(i/4)*2+i%2,(i%4)/2,1,1);
    }
    gtk_box_append(GTK_BOX(box),grid);script_refresh(s);return box;
}
