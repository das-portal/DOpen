/* Private drive export adapter: all archive checks and publication use
 * WHDGet's existing core, never write directly to an image. */
#define _GNU_SOURCE
#include "publish.h"
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>
static volatile sig_atomic_t cancelled;
static void stop(int sig){(void)sig;cancelled=1;}
static bool is_cancelled(void *data){(void)data;return cancelled!=0;}
int main(int argc,char **argv){
    if(argc<2)return 2;
    bool mounted=!strcmp(argv[1],"copy-mounted");
    if((mounted&&argc!=10)||(!mounted&&(argc!=7||(strcmp(argv[1],"copy")&&strcmp(argv[1],"verify")))))return 2;
    char *end=NULL;errno=0;uint64_t size=strtoull(argv[5],&end,10);
    if(errno||!*argv[5]||*end||*argv[5]=='-')return 2;
    errno=0;unsigned long crc=strtoul(argv[6],&end,16);
    if(errno||strlen(argv[6])!=8||*end||crc>UINT32_MAX)return 2;
    char *name=strrchr(argv[3],'/');name=name?name+1:argv[3];
    Record r={.name=name,.local_path=argv[4],.size=size,.crc=(uint32_t)crc,.matches=1,.status=VALID};
    struct sigaction sa={.sa_handler=stop};sigemptyset(&sa.sa_mask);sigaction(SIGTERM,&sa,NULL);sigaction(SIGINT,&sa,NULL);
    CoreJob job={.cancel=is_cancelled};char err[256]={0};
    if(mounted){
        uint64_t ids[3];
        for(int i=0;i<3;i++){errno=0;ids[i]=strtoull(argv[7+i],&end,10);if(errno||!*argv[7+i]||*end||*argv[7+i]=='-')return 2;}
        int root=open(argv[2],O_RDONLY|O_DIRECTORY|O_NOFOLLOW|O_CLOEXEC);
        struct stat st;
        if(root<0||fstat(root,&st)<0||(uint64_t)st.st_dev!=ids[1]||(uint64_t)st.st_ino!=ids[2]||!publish_mount_matches(root,ids[0])){
            if(root>=0)close(root);
            fputs("Drive mount identity lost or changed; no paths created\n",stderr);return 1;
        }
        int result=copy_archive_mounted(root,ids[0],argv[3],&r,&job,err,sizeof err);close(root);
        if(result<0){fprintf(stderr,"%s\n",err);return 1;}
        puts(result==PUBLISH_CREATED?"created":"already valid");return 0;
    }
    if(!strcmp(argv[1],"copy")){
        int result=copy_archive(argv[2],argv[3],&r,&job,err,sizeof err);
        if(result<0){fprintf(stderr,"%s\n",err);return 1;}
        puts(result==PUBLISH_CREATED?"created":"already valid");return 0;
    }
    int fd=open(argv[4],O_RDONLY|O_NOFOLLOW|O_NONBLOCK|O_CLOEXEC);
    if(fd<0)return 1;
    int result=core_verify_fd(fd,&r,NULL,&job);close(fd);
    return result==VALID&&!cancelled?0:1;
}
