/* Real GTK4 smoke test for the integrated application; run on Xvfb with a
 * fresh caller-created disposable HDF and the installed package. */
#define main dopen_main
#include "../src/main.c"
#undef main
#include <Python.h>
#include <glib/gstdio.h>
#include <fcntl.h>
#include <errno.h>
#include <unistd.h>

static void drain_events(void) {
    while (g_main_context_pending(NULL)) g_main_context_iteration(NULL,FALSE);
}
static void run_python(const char *script) {
    PyGILState_STATE gil=PyGILState_Ensure();
    g_assert_cmpint(PyRun_SimpleString(script),==,0);
    PyGILState_Release(gil);
}
/* A fake default Linux directory handler receives the actual mount path.
 * The qualification harness isolates XDG config and data; do not change a
 * real desktop's default file manager when manually running this test. */
static char *wait_for_linux_folder(const char *capture) {
    for(int i=0;i<500;i++){
        drain_events();
        char *path=NULL;
        if(g_file_get_contents(capture,&path,NULL,NULL) && path && *path) {
            g_strchomp(path);
            if(g_file_test(path,G_FILE_TEST_IS_DIR)) return path;
        }
        g_free(path);
        g_usleep(20000);
    }
    g_error("No live mounted directory delivered to Linux file manager");
    return NULL;
}
static void test_external_linux(AppState *state, const char *image_path, const char *capture) {
    g_autoptr(GFile) old=dopen_lister_get_current_dir(state->active);
    g_autoptr(GFile) image=g_file_new_for_path(image_path);
    /* Direct read-only open from Drive Manager, no lister navigation. */
    g_unlink(capture);
    run_python("d.view.open_volume(False, True)\n");
    g_autofree char *ro=wait_for_linux_folder(capture);
    g_assert_nonnull(strstr(ro,"pfs3-mounts"));
    g_assert_true(gtk_stack_get_visible_child(GTK_STACK(state->pages))==state->disk_page);
    g_autoptr(GFile) current=dopen_lister_get_current_dir(state->active);
    g_assert_true(g_file_equal(old,current));
    g_autofree char *target=g_build_filename(ro,"ExternalROTest",NULL);
    errno=0;
    int fd=g_open(target,O_CREAT|O_WRONLY,0600);
    g_assert_cmpint(fd,==,-1);
    /* Re-opening via Linux must use the same mount and preserve read-only. */
    g_unlink(capture);
    run_python("assert d.view.linux_show.get_sensitive()\n"
               "assert not d.view.linux_write.get_sensitive()\n"
               "d.view.show_mounted_linux()\n");
    g_autofree char *same=wait_for_linux_folder(capture);
    g_assert_cmpstr(same,==,ro);
    g_assert_true(dopen_pfs3_eject_image(state->pfs3,image));
    g_assert_false(g_file_test(ro,G_FILE_TEST_IS_DIR));
    g_assert_true(dopen_disk_show(image_path));
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    /* The GUI warns before making the native mount writable. */
    g_unlink(capture);
    run_python("d.view.open_volume(True, True)\n"
               "dialogs=d.Gtk.Window.get_toplevels()\n"
               "dialog=next(dialogs.get_item(i) for i in range(dialogs.get_n_items()) "
               "if isinstance(dialogs.get_item(i),d.Gtk.MessageDialog))\n"
               "assert not d.dopen_host.files_mounted(str(d.view.image))\n"
               "dialog.response(d.Gtk.ResponseType.NO)\n"
               "assert not d.dopen_host.files_mounted(str(d.view.image))\n"
               "d.view.open_volume(True, True)\n"
               "dialog=next(dialogs.get_item(i) for i in range(dialogs.get_n_items()) "
               "if isinstance(dialogs.get_item(i),d.Gtk.MessageDialog) and dialogs.get_item(i).get_visible())\n"
               "dialog.response(d.Gtk.ResponseType.YES)\n");
    g_autofree char *rw=wait_for_linux_folder(capture);
    g_autofree char *writable=g_build_filename(rw,"ExternalLinuxTest",NULL);
    fd=g_open(writable,O_WRONLY|O_CREAT|O_TRUNC,0600);
    g_assert_cmpint(fd,>=,0);
    g_assert_cmpint(write(fd,"external-linux",14),==,14);
    g_assert_cmpint(close(fd),==,0);
    g_assert_true(dopen_pfs3_eject_image(state->pfs3,image));
    g_assert_false(g_file_test(rw,G_FILE_TEST_IS_DIR));
    g_assert_true(dopen_disk_show(image_path));
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    g_print("PASS native Linux read-only/write, confirm/cancel, shared mount and safe eject\n");
}
int main(int argc,char **argv) {
    g_assert_cmpint(argc,==,2);
    g_setenv("G_DEBUG","fatal-criticals",FALSE);
    const char *capture=g_getenv("DOPEN_TEST_LINUX_CAPTURE");
    if(capture) {
        const char *config=g_getenv("XDG_CONFIG_HOME"), *data=g_getenv("XDG_DATA_HOME");
        g_assert_nonnull(config);g_assert_nonnull(data);
        const char *handler=g_getenv("DOPEN_TEST_LINUX_HANDLER");
        g_assert_nonnull(handler);
        g_autoptr(GError) error=NULL;
        g_autoptr(GAppInfo) info=g_app_info_create_from_commandline(handler,"DOpen test file manager",
            G_APP_INFO_CREATE_NONE,&error);
        g_assert_no_error(error);g_assert_nonnull(info);
        g_assert_true(g_app_info_set_as_default_for_type(info,"inode/directory",&error));
        g_assert_no_error(error);
    }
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
    if(capture) {
        g_unlink(capture);
        g_autoptr(GFile) image=g_file_new_for_path(argv[1]);
        dopen_pfs3_show_mounted_linux(state->pfs3,image);
        g_autofree char *shared=wait_for_linux_folder(capture);
        g_assert_cmpstr(shared,==,g_file_peek_path(before));
        g_assert_true(dopen_lister_is_read_only(state->active));
    }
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
    run_python("assert not d.view.dopen_write.get_sensitive() and not d.view.linux_write.get_sensitive()\n"
        "assert d.view.rows[d.view.selected][0]=='2'\n"
        "d.view.image.chmod(0o644)\n"
        "d.view.refresh()\n");
    for(int i=0;i<300;i++){drain_events();g_usleep(10000);}
    if(capture) test_external_linux(state,argv[1],capture);
    run_python("assert d.view.dopen_write.get_sensitive() and d.view.linux_write.get_sensitive()\n"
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
    DOpenLister *original=state->active;
    g_assert_false(workflow_key(NULL,GDK_KEY_space,0,0,state));
    g_assert_true(state->active==original);
    gtk_stack_set_visible_child(GTK_STACK(state->pages),state->files_page);
    drain_events();
    g_assert_cmpint(gtk_event_controller_get_propagation_phase(state->file_shortcuts),==,GTK_PHASE_CAPTURE);
    g_assert_true(gtk_widget_grab_focus(dopen_lister_get_widget(original)));
    drain_events();
    g_assert_true(workflow_key(NULL,GDK_KEY_space,0,0,state));
    g_assert_true(state->active!=original);
    g_assert_true(workflow_key(NULL,GDK_KEY_space,0,0,state));
    g_assert_true(state->active==original);
    g_assert_true(dopen_disk_can_close());
    g_print("PASS actual embedded GTK workspace, two-partition inspection, read-only second partition mount/eject, page guard and collection page\n");
    /* Let process teardown release all app-owned widgets; no live image remains. */
    return 0;
}
