#define _GNU_SOURCE
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <unistd.h>
#include <sys/mount.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/wait.h>
static void m(const char*s,const char*t,const char*ty,unsigned long f,const char*o){ if(mount(s,t,ty,f,o)) printf("mount %s %s: %s\n",s,t,strerror(errno)); }
int main(void){
 setvbuf(stdout,0,_IONBF,0);
 m("proc","/proc","proc",0,0); m("sys","/sys","sysfs",0,0); m("dev","/dev","devtmpfs",0,0);
 glob_t g; glob("/mods/*",0,0,&g);
 for(size_t i=0;i<g.gl_pathc;i++){int f=open(g.gl_pathv[i],O_RDONLY); if(syscall(SYS_finit_module,f,"",0)&&errno!=EEXIST) printf("mod %s: %s\n",g.gl_pathv[i],strerror(errno)); close(f);}
 sleep(1);
 m("root","/low","9p",MS_RDONLY,"trans=virtio,version=9p2000.L,msize=262144,cache=loose");
 m("tmp","/up","tmpfs",0,"size=1500m"); mkdir("/up/u",0755); mkdir("/up/w",0755);
 m("ov","/new","overlay",0,"lowerdir=/low,upperdir=/up/u,workdir=/up/w");
 m("/proc","/new/proc",0,MS_MOVE,0); m("/sys","/new/sys",0,MS_MOVE,0); m("/dev","/new/dev",0,MS_MOVE,0);
 chdir("/new"); m(".","/",0,MS_MOVE,0); chroot("."); chdir("/");
 mount("tmp","/mnt","tmpfs",0,0); mkdir("/mnt/share",0755);
 m("share","/mnt/share","9p",0,"trans=virtio,version=9p2000.L");
 if(!fork()){ setenv("PATH","/usr/bin",1); execl("/usr/bin/bash","bash","/mnt/share/setup.sh",NULL); _exit(1);}
 wait(0); execl("/usr/lib/systemd/systemd","systemd",NULL); sleep(100); return 1; }
