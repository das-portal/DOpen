/* SPDX-License-Identifier: GPL-3.0-or-later */
#define PY_SSIZE_T_CLEAN
#include <Python.h>
#include <gtk/gtk.h>
#include <gmodule.h>
#include "workspace.h"

#ifndef DOPEN_DISK_DIR
#define DOPEN_DISK_DIR "/usr/lib/dopen/disk"
#endif
#ifndef DOPEN_COLLECTION_MODULE
#define DOPEN_COLLECTION_MODULE "/usr/lib/dopen/whdget.so"
#endif

/* One Directory Open application window. The Python module runs on the GTK main thread;
 * worker threads only run the detached image tools, never GTK. */
static GtkWidget *disk_holder;
static DOpenOpenVolume open_volume;
static DOpenShowLinux show_linux;
static DOpenEjectVolume eject_volume;
static gpointer host_data;
static DOpenUseForGames use_for_games;
static DOpenImageMounted files_mounted;
static void (*collection_open_partition)(const char *,const char *);
static char *(*collection_mount_status)(void);
static PyObject *disk_module;
static gboolean python_ready;
static gboolean disk_failed;
static gboolean (*collection_can_close)(void);

static PyObject *host_open(PyObject *self, PyObject *args)
{
    const char *path; int part, write, linux_open = 0;
    (void)self;
    if (!PyArg_ParseTuple(args, "sip|p", &path, &part, &write, &linux_open)) return NULL;
    open_volume(path, part, write != 0, linux_open != 0, host_data);
    Py_RETURN_NONE;
}
static PyObject *host_show_linux(PyObject *self, PyObject *args)
{
    const char *path;
    (void)self;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    show_linux(path, host_data);
    Py_RETURN_NONE;
}
static PyObject *host_eject(PyObject *self, PyObject *args)
{
    const char *path;
    (void)self;
    if (!PyArg_ParseTuple(args, "s", &path)) return NULL;
    eject_volume(path, host_data);
    Py_RETURN_NONE;
}
static PyObject *host_games(PyObject *self,PyObject *args)
{
    const char *path,*part;(void)self;
    if(!PyArg_ParseTuple(args,"ss",&path,&part))return NULL;
    use_for_games(path,part,host_data);Py_RETURN_NONE;
}
static PyObject *host_mounted(PyObject *self,PyObject *args)
{
    const char *path;(void)self;
    if(!PyArg_ParseTuple(args,"s",&path))return NULL;
    return PyBool_FromLong(files_mounted(path,host_data));
}
static PyMethodDef methods[] = {
    {"open_volume", host_open, METH_VARARGS, NULL},
    {"show_mounted_linux", host_show_linux, METH_VARARGS, NULL},
    {"eject_volume", host_eject, METH_VARARGS, NULL},
    {"use_for_games",host_games,METH_VARARGS,NULL},
    {"files_mounted",host_mounted,METH_VARARGS,NULL},
    {NULL, NULL, 0, NULL}
};
static struct PyModuleDef host_module = {
    PyModuleDef_HEAD_INIT, "dopen_host", NULL, -1, methods, NULL, NULL, NULL, NULL
};
PyMODINIT_FUNC PyInit_dopen_host(void) { return PyModule_Create(&host_module); }

void dopen_workspace_setup(GtkWindow *window, GtkWidget *holder,
                           DOpenOpenVolume open, DOpenShowLinux linux_show, DOpenEjectVolume eject,DOpenUseForGames games,DOpenImageMounted mounted,gpointer data)
{
    disk_holder = holder;
    open_volume = open;
    show_linux = linux_show;
    eject_volume = eject;
    host_data = data;
    use_for_games=games;files_mounted=mounted;
    gtk_widget_set_name(GTK_WIDGET(window), "dopen-main-window");
    gtk_widget_set_name(holder, "dopen-disk-holder");
}

static void disk_error(void)
{
    GtkWidget *label = gtk_label_new("Disk Manager could not load. Check the Directory Open installation and Python GTK dependencies.");
    gtk_label_set_wrap(GTK_LABEL(label), TRUE);
    gtk_widget_set_margin_top(label, 24);
    gtk_box_append(GTK_BOX(disk_holder), label);
    disk_failed = TRUE;
}

gboolean dopen_disk_show(const char *path)
{
    if (disk_failed) return FALSE;
    if (!python_ready) {
        PyConfig config;
        PyConfig_InitIsolatedConfig(&config);
        config.install_signal_handlers = 0;
        /* Use the distribution interpreter, not a Python virtual environment. */
        PyStatus status = PyConfig_SetBytesString(&config, &config.program_name, "/usr/bin/python3");
        if (!PyStatus_Exception(status) && PyImport_AppendInittab("dopen_host", PyInit_dopen_host) == 0)
            status = Py_InitializeFromConfig(&config);
        PyConfig_Clear(&config);
        if (PyStatus_Exception(status) || !Py_IsInitialized()) {
            disk_error(); return FALSE;
        }
        python_ready = TRUE;
        PyObject *sys_path = PySys_GetObject("path");
        PyObject *dir = PyUnicode_FromString(DOPEN_DISK_DIR);
        if (!dir || PyList_Insert(sys_path, 0, dir) < 0) {
            Py_XDECREF(dir); PyErr_Print(); PyEval_SaveThread(); disk_error(); return FALSE;
        }
        Py_DECREF(dir);
        disk_module = PyImport_ImportModule("disk_workspace");
        if (!disk_module) PyErr_Print();
        PyEval_SaveThread();
        if (!disk_module) { disk_error(); return FALSE; }
    }
    PyGILState_STATE gil = PyGILState_Ensure();
    PyObject *result = PyObject_CallMethod(disk_module, "show", "z", path);
    gboolean ok = result != NULL;
    if (!result) PyErr_Print();
    Py_XDECREF(result);
    PyGILState_Release(gil);
    if (!ok) disk_error();
    return ok;
}

gboolean dopen_disk_can_close(void)
{
    if (!disk_module) return TRUE;
    PyGILState_STATE gil = PyGILState_Ensure();
    PyObject *result = PyObject_CallMethod(disk_module, "can_close", NULL);
    int ok = result ? PyObject_IsTrue(result) : -1;
    if (ok < 0) PyErr_Print();
    Py_XDECREF(result);
    PyGILState_Release(gil);
    return ok == 1;
}

GtkWidget *dopen_collection_create(GtkWindow *window)
{
    /* Optional module from the installed collection component. Never load code
     * from the current directory or from a user-controlled search path. */
    typedef GtkWidget *(*Create)(GtkWindow *);
    Create create = NULL;
    GModule *module = g_module_open(DOPEN_COLLECTION_MODULE, G_MODULE_BIND_LOCAL);
    if (module && g_module_symbol(module, "dopen_collection_v1_create", (gpointer *)&create)
        && g_module_symbol(module, "dopen_collection_v1_can_close", (gpointer *)&collection_can_close)) {
        g_module_symbol(module,"dopen_collection_v1_open_partition",(gpointer *)&collection_open_partition);
        g_module_symbol(module,"dopen_collection_v1_mount_status",(gpointer *)&collection_mount_status);
        g_module_make_resident(module);
        GtkWidget *widget = create(window);
        if (widget) return widget;
    }
    collection_can_close = NULL;
    if (module) g_module_close(module);
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 12);
    GtkWidget *label = gtk_label_new("WHDGet collection manager is not installed.");
    gtk_widget_set_margin_top(box, 32);
    gtk_box_append(GTK_BOX(box), label);
    return box;
}

gboolean dopen_collection_can_close(void)
{
    return !collection_can_close || collection_can_close();
}

void dopen_collection_open_partition(const char *path,const char *part)
{
    if(collection_open_partition)collection_open_partition(path,part);
}
char *dopen_collection_mount_status(void)
{
    return collection_mount_status?collection_mount_status():NULL;
}
