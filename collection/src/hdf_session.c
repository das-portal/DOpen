#define _GNU_SOURCE
#include "hdf_session.h"
#include "publish.h"
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <signal.h>
#include <errno.h>
#include <string.h>
static gboolean mount_fd(const HdfSession *s,int fd){
    struct stat st;
    return fd>=0&&fstat(fd,&st)==0&&(uint64_t)st.st_dev==s->dev&&
        (uint64_t)st.st_ino==s->ino&&publish_mount_matches(fd,s->mount_id);
}
gboolean hdf_session_check(const HdfSession *s){
    if(!s||!mount_fd(s,s->fd))return FALSE;
    int fd=open(s->mount,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
    gboolean ok=mount_fd(s,fd);if(fd>=0)close(fd);return ok;
}
static void cancel_open(GCancellable *c,gpointer p){(void)c;g_subprocess_send_signal(p,SIGTERM);}
static gboolean number(const char *p,uint64_t *n){
    char *end=NULL;errno=0;*n=g_ascii_strtoull(p,&end,10);
    return !errno&&p[0]&&*end=='\0'&&p[0]!='-';
}
HdfSession *hdf_session_open(const char *script,const char *image,const char *partition,gboolean create,unsigned mib,GCancellable *cancel,GError **error){
    HdfSession *s=g_new0(HdfSession,1);s->fd=-1;s->image=g_strdup(image);s->partition=g_strdup(partition?partition:"1");
    char *capacity=g_strdup_printf("%u",mib);
    s->process=g_subprocess_new(G_SUBPROCESS_FLAGS_STDIN_PIPE|G_SUBPROCESS_FLAGS_STDOUT_PIPE,error,
        "/usr/bin/python3",script,image,"--session","--mib",capacity,create?"--create":"--existing","--partition",s->partition,NULL);
    g_free(capacity);if(!s->process)goto fail;
    s->output=g_data_input_stream_new(g_subprocess_get_stdout_pipe(s->process));
    gulong hook=cancel?g_cancellable_connect(cancel,G_CALLBACK(cancel_open),s->process,NULL):0;
    char *line=NULL;gboolean ready=FALSE;
    while((line=g_data_input_stream_read_line(s->output,NULL,NULL,error))){
        if(g_str_has_prefix(line,"MOUNTED\t")){
            char **f=g_strsplit(line,"\t",5);
            if(g_strv_length(f)==5&&f[1][0]=='/'&&number(f[2],&s->mount_id)&&number(f[3],&s->dev)&&number(f[4],&s->ino)){
                s->mount=g_strdup(f[1]);s->fd=open(s->mount,O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
                ready=hdf_session_check(s);
            }
            g_strfreev(f);g_free(line);break;
        }
        if(g_str_has_prefix(line,"ERROR ")){if(error&&!*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,line+6);g_free(line);break;}
        g_free(line);
    }
    if(hook)g_cancellable_disconnect(cancel,hook);
    if(ready&&(!cancel||!g_cancellable_is_cancelled(cancel)))return s;
    if(error&&!*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,"HDF could not be opened or its mount identity changed");
    hdf_session_close(s,NULL);
fail:
    hdf_session_free(s);return NULL;
}
gboolean hdf_session_close(HdfSession *s,GError **error){
    if(!s)return TRUE;
    if(s->fd>=0){close(s->fd);s->fd=-1;}
    if(!s->process)return TRUE;
    g_output_stream_close(g_subprocess_get_stdin_pipe(s->process),NULL,NULL);
    char *line=NULL;gboolean ready=FALSE;
    while(s->output&&(line=g_data_input_stream_read_line(s->output,NULL,NULL,NULL))){
        if(g_str_has_prefix(line,"CLOSED"))ready=TRUE;
        if(g_str_has_prefix(line,"ERROR ")&&error&&!*error)g_set_error_literal(error,G_IO_ERROR,G_IO_ERROR_FAILED,line+6);
        g_free(line);
    }
    gboolean ok=g_subprocess_wait_check(s->process,NULL,NULL)&&ready;
    if(!ok&&error&&!*error)g_set_error(error,G_IO_ERROR,G_IO_ERROR_FAILED,"HDF did not close safely. Check %s before using the image.",s->mount?s->mount:s->image);
    g_clear_object(&s->output);g_clear_object(&s->process);return ok;
}
void hdf_session_free(HdfSession *s){
    if(!s)return;
    if(s->process)hdf_session_close(s,NULL);
    if(s->fd>=0)close(s->fd);
    g_free(s->image);g_free(s->mount);g_free(s->partition);g_free(s);
}
