/* SPDX-License-Identifier: GPL-3.0-or-later */
#define main dopen_main
#include "../src/main.c"
#undef main
#include <math.h>

static void settle(void)
{
    for(int i=0;i<35;i++) {
        while(g_main_context_iteration(NULL,FALSE));
        g_usleep(10000);
    }
}

static GtkWidget *find_class(GtkWidget *w,const char *name)
{
    if(gtk_widget_has_css_class(w,name))return w;
    for(GtkWidget *c=gtk_widget_get_first_child(w);c;c=gtk_widget_get_next_sibling(c)) {
        GtkWidget *found=find_class(c,name);if(found)return found;
    }
    return NULL;
}
static double luminance(double r,double g,double b)
{
    double v[]={r,g,b},weights[]={.2126,.7152,.0722},sum=0;
    for(int i=0;i<3;i++)sum+=weights[i]*(v[i]<=.04045?v[i]/12.92:pow((v[i]+.055)/1.055,2.4));
    return sum;
}
static double background(GtkWidget *widget,GskRenderer *renderer)
{
    GtkSnapshot *snapshot=gtk_snapshot_new();
    gtk_snapshot_render_background(snapshot,gtk_widget_get_style_context(widget),0,0,32,32);
    GskRenderNode *node=gtk_snapshot_free_to_node(snapshot);
    g_assert_nonnull(node);
    graphene_rect_t region=GRAPHENE_RECT_INIT(0,0,32,32);
    GdkTexture *texture=gsk_renderer_render_texture(renderer,node,&region);
    guchar pixels[32*32*4];
    gdk_texture_download(texture,pixels,32*4);
    /* GDK_MEMORY_DEFAULT is premultiplied native ARGB32. Sample the centre. */
    guint32 pixel;memcpy(&pixel,pixels+((16*32+16)*4),4);
    g_assert_cmpuint(pixel>>24,>,240);
    double y=luminance(((pixel>>16)&255)/255.,((pixel>>8)&255)/255.,(pixel&255)/255.);
    g_object_unref(texture);gsk_render_node_unref(node);return y;
}
static void check_surface(GtkWidget *root,const char *surface,const char *text_class,
                          GskRenderer *renderer,gboolean dark)
{
    GtkWidget *w=find_class(root,surface);g_assert_nonnull(w);
    GtkWidget *label=text_class?find_class(w,text_class):w;g_assert_nonnull(label);
    double bg=background(w,renderer);GdkRGBA fg;
    gtk_style_context_get_color(gtk_widget_get_style_context(label),&fg);
    double y=luminance(fg.red,fg.green,fg.blue);
    double ratio=(MAX(bg,y)+.05)/(MIN(bg,y)+.05);
    g_print("%s %s background %.3f foreground %.3f contrast %.2f\n",
            dark?"dark":"light",surface,bg,y,ratio);
    g_assert_true(dark?bg<.22:bg>.55);
    g_assert_cmpfloat(ratio,>=,4.5);
}
static void theme_test(gboolean start_dark)
{
    AppState s={0};
    g_setenv("WHDGET_GUI_TEST","ui-only",TRUE);
    GtkApplication *app=gtk_application_new("org.dopen.dev9theme",G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app),NULL,NULL));
    s.window=gtk_application_window_new(app);
    apply_appearance(&s,start_dark?2:1,FALSE);
    GtkWidget *root=dopen_collection_create(GTK_WINDOW(s.window));
    g_assert_true(gtk_widget_has_css_class(root,"whd-scope"));
    gtk_window_set_child(GTK_WINDOW(s.window),root);
    gtk_window_set_default_size(GTK_WINDOW(s.window),1440,900);
    gtk_window_present(GTK_WINDOW(s.window));
    GskRenderer *renderer=gtk_native_get_renderer(GTK_NATIVE(s.window));g_assert_nonnull(renderer);
    for(int i=0;i<3;i++) {
        gboolean dark=i==1?!start_dark:start_dark;
        apply_appearance(&s,dark?2:1,FALSE);settle();
        g_assert_cmpint(gtk_widget_has_css_class(root,"dark-mode"),==,dark);
        check_surface(root,"dashboard",NULL,renderer,dark);
        check_surface(root,"whd-sidebar",NULL,renderer,dark);
        check_surface(root,"metric","metric-value",renderer,dark);
        check_surface(root,"metric","metric-note",renderer,dark);
    }
    gtk_window_destroy(GTK_WINDOW(s.window));g_object_unref(app);
    puts("PASS installed WHDGet appearance at startup and after live changes; actual CSS background/foreground contrast");
}
static ScriptEditor *find_editor(GtkDialog **dialog)
{
    GListModel *windows=gtk_window_get_toplevels();
    for(guint i=0;i<g_list_model_get_n_items(windows);i++) {
        GObject *w=g_list_model_get_item(windows,i);
        ScriptEditor *editor=g_object_get_data(w,"script-editor");
        if(editor){*dialog=GTK_DIALOG(w);g_object_unref(w);return editor;}
        g_object_unref(w);
    }
    return NULL;
}
typedef struct { gboolean done; char *text; } ClipboardRead;
static void clipboard_read_done(GObject *object,GAsyncResult *result,gpointer data)
{
    ClipboardRead *r=data;
    r->text=gdk_clipboard_read_text_finish(GDK_CLIPBOARD(object),result,NULL);r->done=TRUE;
}
static void script_test(const char *root)
{
    g_autofree char *left=g_build_filename(root,"source drawer",NULL),*right=g_build_filename(root,"dest drawer",NULL);
    g_mkdir_with_parents(left,0700);g_mkdir_with_parents(right,0700);
    g_autofree char *file=g_build_filename(left,"a 'quoted'.txt",NULL),*output=g_build_filename(right,"result.txt",NULL);
    g_assert_true(g_file_set_contents(file,"fixture",-1,NULL));
    g_autofree char *legacy=g_build_filename(g_get_user_config_dir(),"dopen","buttons.ini",NULL);
    g_autofree char *legacy_dir=g_path_get_dirname(legacy);g_mkdir_with_parents(legacy_dir,0700);
    ScriptButton defaults[SCRIPT_COUNT]={0};script_defaults(defaults);
    g_assert_cmpstr(defaults[4].label,==,"Create SHA256");
    g_assert_cmpstr(defaults[6].label,==,"Verify SHA256");
    g_assert_cmpstr(defaults[8].label,==,"Convert to FLAC");
    g_assert_cmpstr(defaults[9].label,==,"Convert to MP3");
    g_assert_cmpstr(defaults[12].command,==,"dopen:protect");
    g_assert_cmpstr(defaults[13].command,==,"dopen:tooltypes");
    g_autoptr(GKeyFile) old=g_key_file_new();
    for(guint i=0;i<SCRIPT_COUNT;i++) {
        guint slot=12*(i/4)+8+i%4;
        g_autofree char *group=g_strdup_printf("Button%u",slot);
        g_key_file_set_string(old,group,"Label",i==0?"My old script":defaults[i].label);
        g_key_file_set_string(old,group,"Command",i==0?"echo legacy":defaults[i].command);
        g_key_file_set_boolean(old,group,"Enabled",i==0?FALSE:defaults[i].enabled);
        g_key_file_set_boolean(old,group,"Editable",TRUE);
    }
    g_autofree char *old_data=g_key_file_to_data(old,NULL,NULL);
    g_assert_true(g_file_set_contents(legacy,old_data,-1,NULL));script_clear(defaults);
    AppState s={0};s.window=gtk_window_new();
    GtkApplication *css_app=gtk_application_new("org.directoryopen.test",G_APPLICATION_NON_UNIQUE);install_css(css_app);
    s.left=dopen_lister_new("Left",left,FALSE,on_lister_active,&s);
    s.right=dopen_lister_new("Right",right,FALSE,on_lister_active,&s);
    s.active=s.left;s.config=dopen_config_new();
    GtkWidget *bank=make_command_bank(&s);
    GtkWidget *box=gtk_box_new(GTK_ORIENTATION_VERTICAL,0);
    gtk_box_append(GTK_BOX(box),dopen_lister_get_widget(s.left));
    gtk_box_append(GTK_BOX(box),dopen_lister_get_widget(s.right));gtk_box_append(GTK_BOX(box),bank);
    gtk_box_append(GTK_BOX(box),s.bank_selector);
    gtk_window_set_child(GTK_WINDOW(s.window),box);
    gtk_window_set_default_size(GTK_WINDOW(s.window),1280,800);gtk_window_present(GTK_WINDOW(s.window));settle();
    g_assert_cmpstr(gtk_button_get_label(GTK_BUTTON(s.script_widgets[0])),==,"My old script");
    g_assert_false(s.scripts[0].enabled);
    for(guint i=0;i<SCRIPT_COUNT;i++)g_assert_true(gtk_widget_get_mapped(s.script_widgets[i]));
    guint count=0;
    for(GtkWidget *w=gtk_widget_get_first_child(s.bank_grid);w;w=gtk_widget_get_next_sibling(w)){
        int col,row,width,height;gtk_grid_query_child(GTK_GRID(s.bank_grid),w,&col,&row,&width,&height);
        g_assert_cmpint(col,<,6);g_assert_cmpint(row,<,4);g_assert_cmpint(gtk_widget_get_height(w),<=,30);count++;
    }
    g_assert_cmpuint(count,==,24);
    g_assert_cmpint(gtk_widget_get_height(bank),<=,178);
    g_assert_true(gtk_widget_has_css_class(gtk_widget_get_parent(gtk_widget_get_parent(s.script_widgets[0])),"script-bank"));
    g_assert_null(strstr(gtk_widget_get_tooltip_text(s.script_widgets[0]),"DOpen"));
    gtk_drop_down_set_selected(GTK_DROP_DOWN(s.bank_selector),1);settle();
    g_assert_true(gtk_widget_get_mapped(s.script_widgets[0]));
    /* Dormant button opens real editor. Cancel does not change the data. */
    g_signal_emit_by_name(s.script_widgets[0],"clicked");settle();
    GtkDialog *dialog=NULL;ScriptEditor *e=find_editor(&dialog);g_assert_nonnull(e);
    g_assert_cmpuint(RECIPE_COUNT,>=,35);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(e->category),6);
    gtk_editable_set_text(GTK_EDITABLE(e->search),"Create SHA256");settle();
    g_assert_nonnull(e->recipe);g_assert_cmpstr(e->recipe->label,==,"Create SHA256");
    ClipboardRead clipboard={0};
    g_signal_emit_by_name(e->copy,"clicked");
    gdk_clipboard_read_text_async(gtk_widget_get_clipboard(e->dialog),NULL,clipboard_read_done,&clipboard);
    for(int i=0;i<20 && !clipboard.done;i++)settle();
    g_assert_true(clipboard.done);g_assert_cmpstr(clipboard.text,==,e->recipe->command);g_free(clipboard.text);
    gtk_list_box_select_row(GTK_LIST_BOX(e->slots),gtk_list_box_get_row_at_index(GTK_LIST_BOX(e->slots),1));
    g_signal_emit_by_name(e->use,"clicked");
    g_assert_cmpstr(gtk_editable_get_text(GTK_EDITABLE(e->label[1])),==,"Create SHA256");
    g_autofree char *inserted=script_text(e->command[1]);g_assert_cmpstr(inserted,==,e->recipe->command);
    g_assert_cmpstr(s.scripts[1].label,==,"Custom 2");
    g_assert_true(gtk_check_button_get_active(GTK_CHECK_BUTTON(e->enabled[1])));
    gtk_editable_set_text(GTK_EDITABLE(e->search),"no example with this name");settle();
    g_assert_null(e->recipe);g_assert_false(gtk_widget_get_sensitive(e->use));
    g_assert_false(gtk_widget_get_sensitive(e->copy));
    const ScriptRecipe missing={"Maintenance","Missing","Missing","missing","directory-open-absent-test-command","test"};
    g_autofree char *absent=recipe_missing(&missing);g_assert_cmpstr(absent,==,"directory-open-absent-test-command");
    e->recipe=&missing;recipe_use(GTK_BUTTON(e->use),e);
    g_assert_false(gtk_check_button_get_active(GTK_CHECK_BUTTON(e->enabled[1])));
    gtk_editable_set_text(GTK_EDITABLE(e->label[0]),"Cancelled edit");
    gtk_dialog_response(dialog,GTK_RESPONSE_CANCEL);
    g_assert_cmpstr(s.scripts[0].label,==,"My old script");
    g_assert_cmpstr(s.scripts[1].label,==,"Custom 2");
    g_signal_emit_by_name(s.script_widgets[0],"clicked");settle();
    e=find_editor(&dialog);g_assert_nonnull(e);
    gtk_editable_set_text(GTK_EDITABLE(e->label[0]),"New user script");
    script_text_set(e->command[0],"printf '%%s\\n' %f %F %d %D %n > %D/result.txt");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(e->enabled[0]),TRUE);
    gtk_dialog_response(dialog,GTK_RESPONSE_ACCEPT);
    g_assert_cmpstr(s.scripts[0].label,==,"New user script");
    g_autofree char *path=script_path();ScriptButton saved[SCRIPT_COUNT]={0};script_load(saved,path,legacy);
    g_assert_cmpstr(saved[0].command,==,s.scripts[0].command);g_assert_true(saved[0].enabled);
    script_clear(saved);
    g_autofree char *after=NULL;g_assert_true(g_file_get_contents(legacy,&after,NULL,NULL));g_assert_cmpstr(after,==,old_data);
    dopen_lister_select_all(s.left);on_lister_active(s.left,&s);settle();
    g_signal_emit_by_name(s.script_widgets[0],"clicked");
    for(int i=0;i<20 && !g_file_test(output,G_FILE_TEST_EXISTS);i++)settle();
    g_autofree char *actual=NULL,*expected=g_strdup_printf("%s\n%s\n%s\n%s\na 'quoted'.txt\n",file,file,left,right);
    g_assert_true(g_file_get_contents(output,&actual,NULL,NULL));g_assert_cmpstr(actual,==,expected);
    /* Every curated shell recipe parses after real macro substitution; do not run arbitrary tools. */
    for(guint i=0;i<RECIPE_COUNT;i++){
        const ScriptRecipe *r=&script_recipes[i];
        if(g_str_has_prefix(r->command,"dopen:")){g_assert_cmpint(dopen_command_index(r->command+6),>=,0);continue;}
        g_autofree char *expanded=expand_macro(&s,r->command);
        char *args[]={"/bin/sh","-n","-c",expanded,NULL};int status=0;
        g_autofree char *stderr_text=NULL;
        g_assert_true(g_spawn_sync(NULL,args,NULL,0,NULL,NULL,NULL,&stderr_text,&status,NULL));
        if(status)g_error("Invalid recipe %s: %s",r->label,stderr_text);
    }
    g_print("PASS %zu curated example commands: valid internal IDs and shell syntax with quoted paths\n",RECIPE_COUNT);
    g_autofree char *macro=expand_macro(&s,s.scripts[4].command);
    char *argv[]={"/bin/sh","-c",macro,NULL};
    g_spawn_sync(NULL,argv,NULL,0,NULL,NULL,NULL,NULL,NULL,NULL);
    g_autofree char *sha=g_build_filename(left,"a 'quoted'-SHA.txt",NULL);
    g_assert_true(g_file_test(sha,G_FILE_TEST_IS_REGULAR));
    g_autofree char *sum=NULL;g_assert_true(g_file_get_contents(sha,&sum,NULL,NULL));
    g_autofree char *digest=g_compute_checksum_for_string(G_CHECKSUM_SHA256,"fixture",-1);
    g_assert_true(g_str_has_prefix(sum,digest));
    /* Real controller's drop handler swaps settings and persists. */
    GListModel *controllers=gtk_widget_observe_controllers(s.script_widgets[1]);
    GtkDropTarget *target=NULL;
    for(guint i=0;i<g_list_model_get_n_items(controllers);i++) {
        GObject *c=g_list_model_get_item(controllers,i);
        if(GTK_IS_DROP_TARGET(c)){target=GTK_DROP_TARGET(c);break;}g_object_unref(c);
    }
    g_assert_nonnull(target);GValue v=G_VALUE_INIT;g_value_init(&v,G_TYPE_UINT);g_value_set_uint(&v,0);
    gboolean dropped=FALSE;g_signal_emit_by_name(target,"drop",&v,0.,0.,&dropped);
    g_assert_true(dropped);g_value_unset(&v);g_object_unref(target);g_object_unref(controllers);
    script_load(saved,path,legacy);g_assert_cmpstr(saved[1].label,==,"New user script");script_clear(saved);
    /* Apply the curated SHA example to another slot and persist it. */
    script_configure(&s,2);settle();e=find_editor(&dialog);g_assert_nonnull(e);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(e->category),6);
    gtk_editable_set_text(GTK_EDITABLE(e->search),"Create SHA256");settle();
    g_signal_emit_by_name(e->use,"clicked");gtk_dialog_response(dialog,GTK_RESPONSE_ACCEPT);
    script_load(saved,path,legacy);g_assert_cmpstr(saved[2].label,==,"Create SHA256");
    g_assert_true(saved[2].enabled);script_clear(saved);
    g_assert_true(g_file_test(SCRIPT_COOKBOOK,G_FILE_TEST_IS_REGULAR));
    script_configure(&s,2);settle();e=find_editor(&dialog);g_assert_nonnull(e);
    open_cookbook(NULL,e);settle();
    GListModel *windows=gtk_window_get_toplevels();gboolean cookbook_found=FALSE;
    for(guint i=0;i<g_list_model_get_n_items(windows);i++){
        GtkWindow *w=g_list_model_get_item(windows,i);
        if(g_strcmp0(gtk_window_get_title(w),"Custom button cookbook")==0){
            cookbook_found=TRUE;gtk_window_destroy(w);g_object_unref(w);break;
        }g_object_unref(w);
    }
    g_assert_true(cookbook_found);gtk_dialog_response(dialog,GTK_RESPONSE_CANCEL);
    puts("PASS compact four-by-six classic bank, sixteen script slots, library search/category/use, missing dependencies, draft Cancel/Save, legacy migration, quoting/execution, SHA256 and reorder persistence");
}
int main(int argc,char **argv)
{
    g_autofree char *root=g_dir_make_tmp("dopen-dev9-ui-XXXXXX",NULL);
    g_setenv("XDG_CONFIG_HOME",root,TRUE);g_setenv("GSETTINGS_BACKEND","memory",TRUE);
    g_unsetenv("GTK_THEME");gtk_init();
    g_object_set(gtk_settings_get_default(),"gtk-theme-name","Adwaita",NULL);
    if(argc>1)theme_test(g_str_equal(argv[1],"dark"));else script_test(root);
    return 0;
}
