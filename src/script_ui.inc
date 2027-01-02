/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "script_recipes.h"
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
        gtk_label_set_ellipsize(GTK_LABEL(gtk_button_get_child(GTK_BUTTON(w))),PANGO_ELLIPSIZE_END);
        g_autofree char *tip=g_strdup_printf("%s%s\nRight-click to configure; drag to reorder",
            b->enabled && *b->command ? "Run: " : "Configure: ",b->label);
        gtk_widget_set_tooltip_text(w,tip);

    }
}

typedef struct {
    AppState *app;
    GtkWidget *dialog,*slots,*pages,*search,*category,*recipes,*title,*description,*requires,*preview,*copy,*use,*status;
    GtkWidget *label[SCRIPT_COUNT],*command[SCRIPT_COUNT],*enabled[SCRIPT_COUNT],*slot_label[SCRIPT_COUNT];
    const ScriptRecipe *recipe;
    guint slot;
} ScriptEditor;

static char *script_text(GtkWidget *view)
{
    GtkTextBuffer *buffer=gtk_text_view_get_buffer(GTK_TEXT_VIEW(view));
    GtkTextIter start,end;gtk_text_buffer_get_bounds(buffer,&start,&end);
    return gtk_text_buffer_get_text(buffer,&start,&end,FALSE);
}
static void script_text_set(GtkWidget *view,const char *text)
{
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(view)),text,-1);
}
static GtkWidget *script_label(const char *text)
{
    GtkWidget *label=gtk_label_new(text);gtk_label_set_xalign(GTK_LABEL(label),0);
    gtk_label_set_wrap(GTK_LABEL(label),TRUE);return label;
}
static GtkWidget *script_scroll(GtkWidget *content,int height,gboolean expand)
{
    GtkWidget *scroll=gtk_scrolled_window_new();
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll),GTK_POLICY_NEVER,GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_min_content_height(GTK_SCROLLED_WINDOW(scroll),height);
    gtk_widget_set_vexpand(scroll,expand);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll),content);return scroll;
}
static GtkWidget *script_text_view(const char *text,gboolean editable)
{
    GtkWidget *view=gtk_text_view_new();gtk_text_view_set_monospace(GTK_TEXT_VIEW(view),TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(view),GTK_WRAP_WORD_CHAR);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(view),editable);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view),editable);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(view),5);
    gtk_text_view_set_right_margin(GTK_TEXT_VIEW(view),5);
    script_text_set(view,text);return view;
}

static void script_editor_response(GtkDialog *dialog,int response,gpointer data)
{
    ScriptEditor *e=data;
    if(response==GTK_RESPONSE_ACCEPT) {
        ScriptButton draft[SCRIPT_COUNT]={0};
        for(guint i=0;i<SCRIPT_COUNT;i++) {
            const char *label=gtk_editable_get_text(GTK_EDITABLE(e->label[i]));
            g_autofree char *cmd=script_text(e->command[i]);
            if(!*label || (g_str_has_prefix(cmd,"dopen:") && dopen_command_index(cmd+6)<0)) {
                gtk_label_set_text(GTK_LABEL(e->status),"Each script needs a label. Internal actions must use a valid dopen: command ID.");
                gtk_list_box_select_row(GTK_LIST_BOX(e->slots),gtk_list_box_get_row_at_index(GTK_LIST_BOX(e->slots),i));
                script_clear(draft);return;
            }
            script_set(&draft[i],label,cmd,gtk_check_button_get_active(GTK_CHECK_BUTTON(e->enabled[i])));
        }
        g_autofree char *path=script_path();g_autoptr(GError) error=NULL;
        if(!script_save(draft,path,&error)) {
            gtk_label_set_text(GTK_LABEL(e->status),error->message);script_clear(draft);return;
        }
        script_clear(e->app->scripts);
        memcpy(e->app->scripts,draft,sizeof draft);
        script_refresh(e->app);
    }
    gtk_window_destroy(GTK_WINDOW(dialog));
}
static void script_slot_selected(GtkListBox *box,GtkListBoxRow *row,gpointer data)
{
    (void)box;ScriptEditor *e=data;if(!row)return;
    e->slot=gtk_list_box_row_get_index(row);
    g_autofree char *id=g_strdup_printf("%u",e->slot);
    gtk_stack_set_visible_child_name(GTK_STACK(e->pages),id);
}
static void script_slot_label_changed(GtkEditable *entry,gpointer data)
{
    ScriptEditor *e=data;guint i=GPOINTER_TO_UINT(g_object_get_data(G_OBJECT(entry),"slot"));
    gtk_label_set_text(GTK_LABEL(e->slot_label[i]),gtk_editable_get_text(entry));
}
static void recipe_selected(GtkListBox *box,GtkListBoxRow *row,gpointer data)
{
    (void)box;ScriptEditor *e=data;
    e->recipe=row?g_object_get_data(G_OBJECT(row),"recipe"):NULL;
    const ScriptRecipe *r=e->recipe;
    gtk_widget_set_sensitive(e->copy,r!=NULL);gtk_widget_set_sensitive(e->use,r!=NULL);
    gtk_label_set_text(GTK_LABEL(e->title),r?r->label:"No matching examples");
    gtk_label_set_text(GTK_LABEL(e->description),r?r->description:"");
    script_text_set(e->preview,r?r->command:"");
    if(!r){gtk_label_set_text(GTK_LABEL(e->requires),"");return;}
    g_autofree char *missing=recipe_missing(r);
    g_autofree char *deps=*missing?g_strdup_printf("Requires: %s · Missing: %s",r->packages,missing):
        g_strdup_printf("Requires: %s%s",r->packages,*r->programs?" · Programs found":"");
    gtk_label_set_text(GTK_LABEL(e->requires),deps);
}
static gboolean recipe_filter(GtkListBoxRow *row,gpointer data)
{
    ScriptEditor *e=data;const ScriptRecipe *r=g_object_get_data(G_OBJECT(row),"recipe");
    guint category=gtk_drop_down_get_selected(GTK_DROP_DOWN(e->category));
    if(category>0 && category<G_N_ELEMENTS(recipe_categories)-1 && !g_str_equal(r->category,recipe_categories[category]))return FALSE;
    g_autofree char *query=g_utf8_casefold(gtk_editable_get_text(GTK_EDITABLE(e->search)),-1);
    g_autofree char *text=g_strjoin(" ",r->label,r->description,r->category,r->packages,NULL);
    g_autofree char *folded=g_utf8_casefold(text,-1);
    return strstr(folded,query)!=NULL;
}
static void recipe_refilter(ScriptEditor *e)
{
    gtk_list_box_invalidate_filter(GTK_LIST_BOX(e->recipes));
    GtkListBoxRow *first=NULL;
    for(GtkWidget *w=gtk_widget_get_first_child(e->recipes);w;w=gtk_widget_get_next_sibling(w))
        if(gtk_widget_get_child_visible(w)){first=GTK_LIST_BOX_ROW(w);break;}
    gtk_list_box_select_row(GTK_LIST_BOX(e->recipes),first);
    recipe_selected(GTK_LIST_BOX(e->recipes),first,e);
}
static void recipe_search_changed(GtkEditable *entry,gpointer data)
{ (void)entry;recipe_refilter(data); }
static void recipe_category_changed(GObject *object,GParamSpec *spec,gpointer data)
{ (void)object;(void)spec;recipe_refilter(data); }
static void recipe_copy(GtkButton *button,gpointer data)
{
    (void)button;ScriptEditor *e=data;if(!e->recipe)return;
    gdk_clipboard_set_text(gtk_widget_get_clipboard(e->dialog),e->recipe->command);
    gtk_label_set_text(GTK_LABEL(e->status),"Command copied. Paste it into any button.");
}
static void recipe_use(GtkButton *button,gpointer data)
{
    (void)button;ScriptEditor *e=data;if(!e->recipe)return;
    const ScriptRecipe *r=e->recipe;
    gtk_editable_set_text(GTK_EDITABLE(e->label[e->slot]),r->label);
    script_text_set(e->command[e->slot],r->command);
    g_autofree char *missing=recipe_missing(r);
    gtk_check_button_set_active(GTK_CHECK_BUTTON(e->enabled[e->slot]),!*missing);
    gtk_label_set_text(GTK_LABEL(e->status),*missing?
        "Example inserted but disabled because required programs are missing. Save to keep the draft.":
        "Example inserted into selected button. Save to apply; no script has been executed.");
}
#ifndef SCRIPT_COOKBOOK
#define SCRIPT_COOKBOOK "/usr/share/doc/dopen/CUSTOM-BUTTON-MACROS.txt"
#endif
static void open_cookbook(GtkButton *button,gpointer data)
{
    (void)button;ScriptEditor *e=data;
    g_autofree char *text=NULL;g_autoptr(GError) error=NULL;
    if(!g_file_get_contents(SCRIPT_COOKBOOK,&text,NULL,&error)) {
        gtk_label_set_text(GTK_LABEL(e->status),error->message);return;
    }
    GtkWidget *dialog=gtk_dialog_new_with_buttons("Custom button cookbook",GTK_WINDOW(e->dialog),
        GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,"Close",GTK_RESPONSE_CLOSE,NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog),850,620);
    GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    gtk_box_append(GTK_BOX(content),script_label("Original reference recipes — select and copy text. Review commands, compatibility and dependencies before use; external commands are not covered by Undo."));
    GtkWidget *view=script_text_view(text,FALSE);
    gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(view),TRUE);
    gtk_box_append(GTK_BOX(content),script_scroll(view,350,TRUE));
    g_signal_connect_swapped(dialog,"response",G_CALLBACK(gtk_window_destroy),dialog);
    gtk_window_present(GTK_WINDOW(dialog));
}

static void script_configure(AppState *s,guint slot)
{
    GtkWidget *dialog=gtk_dialog_new_with_buttons("Configure scripted buttons",GTK_WINDOW(s->window),
        GTK_DIALOG_MODAL|GTK_DIALOG_DESTROY_WITH_PARENT,"Cancel",GTK_RESPONSE_CANCEL,"Save",GTK_RESPONSE_ACCEPT,NULL);
    gtk_window_set_default_size(GTK_WINDOW(dialog),1000,680);
    ScriptEditor *e=g_new0(ScriptEditor,1);e->app=s;e->dialog=dialog;
    g_object_set_data_full(G_OBJECT(dialog),"script-editor",e,g_free);
    GtkWidget *content=gtk_dialog_get_content_area(GTK_DIALOG(dialog));
    GtkWidget *body=gtk_box_new(GTK_ORIENTATION_VERTICAL,7);
    gtk_widget_set_margin_start(body,12);gtk_widget_set_margin_end(body,12);gtk_widget_set_margin_top(body,9);
    gtk_widget_set_margin_bottom(body,9);gtk_widget_set_vexpand(body,TRUE);
    gtk_box_append(GTK_BOX(content),body);
    GtkWidget *top=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,10),*left=gtk_box_new(GTK_ORIENTATION_VERTICAL,4);
    gtk_widget_set_size_request(left,215,-1);
    gtk_box_append(GTK_BOX(left),script_label("Button slots"));
    e->slots=gtk_list_box_new();
    gtk_list_box_set_selection_mode(GTK_LIST_BOX(e->slots),GTK_SELECTION_SINGLE);
    gtk_box_append(GTK_BOX(left),script_scroll(e->slots,165,TRUE));
    gtk_box_append(GTK_BOX(top),left);
    e->pages=gtk_stack_new();gtk_widget_set_hexpand(e->pages,TRUE);
    for(guint i=0;i<SCRIPT_COUNT;i++) {
        ScriptButton *b=&s->scripts[i];g_autofree char *id=g_strdup_printf("%u",i);
        e->slot_label[i]=script_label(b->label);
        gtk_label_set_ellipsize(GTK_LABEL(e->slot_label[i]),PANGO_ELLIPSIZE_END);
        gtk_label_set_wrap(GTK_LABEL(e->slot_label[i]),FALSE);
        gtk_widget_set_margin_start(e->slot_label[i],5);gtk_widget_set_margin_end(e->slot_label[i],5);
        gtk_list_box_append(GTK_LIST_BOX(e->slots),e->slot_label[i]);
        GtkWidget *page=gtk_box_new(GTK_ORIENTATION_VERTICAL,4),*row=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8);
        gtk_box_append(GTK_BOX(page),script_label("Button label"));
        e->label[i]=gtk_entry_new();gtk_editable_set_text(GTK_EDITABLE(e->label[i]),b->label);gtk_widget_set_hexpand(e->label[i],TRUE);
        g_object_set_data(G_OBJECT(e->label[i]),"slot",GUINT_TO_POINTER(i));
        g_signal_connect(e->label[i],"changed",G_CALLBACK(script_slot_label_changed),e);
        e->enabled[i]=gtk_check_button_new_with_label("Enabled");
        gtk_check_button_set_active(GTK_CHECK_BUTTON(e->enabled[i]),b->enabled);
        gtk_box_append(GTK_BOX(row),e->label[i]);gtk_box_append(GTK_BOX(row),e->enabled[i]);gtk_box_append(GTK_BOX(page),row);
        gtk_box_append(GTK_BOX(page),script_label("Shell command or internal action"));
        e->command[i]=script_text_view(b->command,TRUE);
        gtk_box_append(GTK_BOX(page),script_scroll(e->command[i],80,TRUE));
        gtk_stack_add_named(GTK_STACK(e->pages),page,id);
    }
    g_signal_connect(e->slots,"row-selected",G_CALLBACK(script_slot_selected),e);
    gtk_list_box_select_row(GTK_LIST_BOX(e->slots),gtk_list_box_get_row_at_index(GTK_LIST_BOX(e->slots),MIN(slot,SCRIPT_COUNT-1)));
    gtk_box_append(GTK_BOX(top),e->pages);gtk_box_append(GTK_BOX(body),top);
    gtk_box_append(GTK_BOX(body),gtk_separator_new(GTK_ORIENTATION_HORIZONTAL));
    gtk_box_append(GTK_BOX(body),script_label("Script library"));
    GtkWidget *filters=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    e->search=gtk_search_entry_new();gtk_widget_set_hexpand(e->search,TRUE);
    g_object_set(e->search,"placeholder-text","Search examples…",NULL);
    e->category=gtk_drop_down_new_from_strings(recipe_categories);
    gtk_box_append(GTK_BOX(filters),e->search);gtk_box_append(GTK_BOX(filters),e->category);
    gtk_box_append(GTK_BOX(body),filters);
    GtkWidget *library=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,10);
    e->recipes=gtk_list_box_new();gtk_widget_set_size_request(e->recipes,240,-1);
    for(guint i=0;i<RECIPE_COUNT;i++) {
        GtkWidget *row=gtk_list_box_row_new(),*name=script_label(script_recipes[i].label);
        gtk_widget_set_margin_start(name,5);gtk_widget_set_margin_end(name,5);
        gtk_list_box_row_set_child(GTK_LIST_BOX_ROW(row),name);
        g_object_set_data(G_OBJECT(row),"recipe",(gpointer)&script_recipes[i]);
        gtk_list_box_append(GTK_LIST_BOX(e->recipes),row);
    }
    gtk_box_append(GTK_BOX(library),script_scroll(e->recipes,175,TRUE));
    GtkWidget *detail=gtk_box_new(GTK_ORIENTATION_VERTICAL,5);gtk_widget_set_hexpand(detail,TRUE);
    e->title=script_label("");gtk_widget_add_css_class(e->title,"heading");
    e->description=script_label("");e->requires=script_label("");
    e->preview=script_text_view("",FALSE);gtk_text_view_set_cursor_visible(GTK_TEXT_VIEW(e->preview),TRUE);
    gtk_box_append(GTK_BOX(detail),e->title);gtk_box_append(GTK_BOX(detail),e->description);
    gtk_box_append(GTK_BOX(detail),e->requires);gtk_box_append(GTK_BOX(detail),script_scroll(e->preview,64,TRUE));
    GtkWidget *actions=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,6);
    e->copy=gtk_button_new_with_label("Copy command");e->use=gtk_button_new_with_label("Use in selected button");
    gtk_widget_add_css_class(e->use,"suggested-action");
    g_signal_connect(e->copy,"clicked",G_CALLBACK(recipe_copy),e);
    g_signal_connect(e->use,"clicked",G_CALLBACK(recipe_use),e);
    gtk_box_append(GTK_BOX(actions),e->copy);gtk_box_append(GTK_BOX(actions),e->use);
    gtk_box_append(GTK_BOX(detail),actions);gtk_box_append(GTK_BOX(library),detail);
    gtk_widget_set_vexpand(library,TRUE);gtk_box_append(GTK_BOX(body),library);
    gtk_list_box_set_filter_func(GTK_LIST_BOX(e->recipes),recipe_filter,e,NULL);
    g_signal_connect(e->recipes,"row-selected",G_CALLBACK(recipe_selected),e);
    g_signal_connect(e->search,"changed",G_CALLBACK(recipe_search_changed),e);
    g_signal_connect(e->category,"notify::selected",G_CALLBACK(recipe_category_changed),e);
    recipe_refilter(e);
    GtkWidget *help=script_label("%f first selected · %F all selected · %d source drawer · %D destination drawer · %n name · %% percent");
    gtk_box_append(GTK_BOX(body),help);
    gtk_box_append(GTK_BOX(body),script_label("Shell scripts operate on Linux paths and are not covered by Undo. Review commands before enabling."));
    GtkWidget *footer=gtk_box_new(GTK_ORIENTATION_HORIZONTAL,8),*cookbook=gtk_button_new_with_label("Open full cookbook");
    g_signal_connect(cookbook,"clicked",G_CALLBACK(open_cookbook),e);
    e->status=script_label("Choose a slot and example, or enter your own command. Save to apply.");
    gtk_widget_set_hexpand(e->status,TRUE);gtk_box_append(GTK_BOX(footer),cookbook);gtk_box_append(GTK_BOX(footer),e->status);
    gtk_box_append(GTK_BOX(body),footer);
    g_signal_connect(dialog,"response",G_CALLBACK(script_editor_response),e);
    gtk_window_present(GTK_WINDOW(dialog));
}
static void script_config_clicked(GtkButton *button,gpointer data)
{
    (void)button;AppState *s=data;
    if(s->settings_popover)gtk_popover_popdown(GTK_POPOVER(s->settings_popover));
    script_configure(s,0);
}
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
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,2);
    gtk_widget_add_css_class(box,"script-bank");
    GtkWidget *grid=gtk_grid_new();gtk_grid_set_column_homogeneous(GTK_GRID(grid),TRUE);
    gtk_grid_set_row_spacing(GTK_GRID(grid),2);gtk_grid_set_column_spacing(GTK_GRID(grid),2);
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
        // Persistent slots, in two rows of eight.
        gtk_grid_attach(GTK_GRID(grid),button,i%8,i/8,1,1);
    }
    gtk_box_append(GTK_BOX(box),grid);script_refresh(s);return box;
}
