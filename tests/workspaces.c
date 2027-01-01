/* Real GTK4 smoke test for the integrated application; run on Xvfb with a
 * fresh caller-created disposable HDF and the installed package. */
#define main dopen_main
#include "../src/main.c"
#undef main
#include <Python.h>

static void drain_events(void) {
    while (g_main_context_pending(NULL)) g_main_context_iteration(NULL,FALSE);
}
static void run_python(const char *script) {
    PyGILState_STATE gil=PyGILState_Ensure();
    g_assert_cmpint(PyRun_SimpleString(script),==,0);
    PyGILState_Release(gil);
}
int main(int argc,char **argv) {
    g_assert_cmpint(argc,==,2);
    g_setenv("G_DEBUG","fatal-criticals",FALSE);
    g_autoptr(GtkApplication) app=gtk_application_new("org.dopen.integratedtest",G_APPLICATION_NON_UNIQUE);
    g_assert_true(g_application_register(G_APPLICATION(app),NULL,NULL));
    on_activate(app,NULL);
    drain_events();
    GtkWindow *window=gtk_application_get_active_window(app);
    g_assert_nonnull(window);
    AppState *state=g_object_get_data(G_OBJECT(window),"dopen-state");
    g_assert_nonnull(state);
    g_assert_true(gtk_stack_get_visible_child(GTK_STACK(state->pages))==state->files_page);
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->disk_page);
    drain_events();
    g_assert_true(Py_IsInitialized());
    g_assert_true(dopen_disk_show(argv[1]));
    for(int i=0;i<300;i++){
        drain_events();g_usleep(10000);
    }
    run_python("import disk_workspace as d\n"
        "assert d.view is not None and d.view.image is not None\n"
        "assert not d.view.busy and len(d.view.rows)==2, d.view.status.get_text()\n"
        "assert 'virtual capacity' in d.view.capacity.get_text()\n"
        "assert d.view.check.get_sensitive()\n"
        "assert d.view.backups_button.get_label()=='Backup folder'\n"

        "d.view.select(1)\n"
        "assert d.view.rows[d.view.selected][0]=='2'\n"
        "d.view.open_volume(False)\n");
    drain_events();
    g_assert_true(gtk_stack_get_visible_child(GTK_STACK(state->pages))==state->files_page);
    g_autoptr(GFile) before = NULL;
    for(int i=0;i<300;i++){
        drain_events();
        g_clear_object(&before);
        before=dopen_lister_get_current_dir(state->active);
        if(before && strstr(g_file_peek_path(before),"pfs3-mounts"))break;
        g_usleep(100000);
    }
    g_assert_nonnull(before);
    g_assert_nonnull(strstr(g_file_peek_path(before),"pfs3-mounts"));
    g_assert_true(dopen_lister_is_read_only(state->active));
    g_assert_true(dopen_pfs3_unmount_all(state->pfs3));
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->disk_page);
    drain_events();
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    run_python("assert d.view.image is not None\n"
               "assert d.view.rows[d.view.selected][0]=='2'\n"
               "assert d.view.drop_image(None,d.Gdk.FileList.new_from_list([d.Gio.File.new_for_path(str(d.view.image))]),0,0)\n");
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    run_python("assert not d.view.busy and len(d.view.rows)==2\n"
        "assert d.view.rows[d.view.selected][0]=='2'\n"
        "d.view.image.chmod(0o444)\n"
        "d.view.refresh()\n");
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    run_python("assert not d.view.write.get_sensitive()\n"
        "assert d.view.rows[d.view.selected][0]=='2'\n"
        "d.view.image.chmod(0o644)\n"
        "d.view.refresh()\n");
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    run_python("assert d.view.write.get_sensitive()\n"
        "d.view.create()\n"
        "w=d.view.wizard\n"
        "w.path.set_text(str(d.view.image.parent/'wizard-unused.hdf'))\n"
        "w.size.set_value(8192)\n"
        "w.forward()\n"
        "assert len(w.rows)==1 and w.rows[0][1]==8191\n"
        "assert len(w.filesystem.buttons)==4\n"
        "w.filesystem.set_selected(2)\n"
        "w.append()\n"
        "assert len(w.rows)==2\n");
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    run_python("assert w.filesystem.get_selected()==2\n"
        "assert not isinstance(w.filesystem,d.Gtk.DropDown)\n"
        "w.close()\n");
    g_assert_cmpint(gtk_event_controller_get_propagation_phase(state->file_shortcuts),==,GTK_PHASE_NONE);
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->collection_page);
    drain_events();
    g_assert_nonnull(gtk_widget_get_first_child(state->collection_page));
    if(g_getenv("DOPEN_REQUIRE_COLLECTION")) {
        GtkWidget *root=gtk_widget_get_first_child(state->collection_page);
        g_assert_true(gtk_widget_has_css_class(root,"whd-scope"));
    }
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->files_page);
    drain_events();
    g_assert_cmpint(gtk_event_controller_get_propagation_phase(state->file_shortcuts),==,GTK_PHASE_BUBBLE);
    g_assert_true(dopen_disk_can_close());
    g_print("PASS actual embedded GTK workspace, two-partition inspection, read-only second partition mount/eject, page guard and collection page\n");
    /* Let process teardown release all app-owned widgets; no live image remains. */
    return 0;
}
