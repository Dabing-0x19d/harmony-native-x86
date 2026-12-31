// Shared memory arena & daemon ("msh -d ROOT") for x86_64 Linux.
#include "arena.h"
Ids ids; static bool have; bool ns_save(u32); void ns_load(u32);
static int apath(char*b){ const char*x="/dev/shm/msh-x86-arena"; memcpy(b,x,23); return 0; }
static void rdir(char*b){ memcpy(b,root,rootlen); memcpy(b+rootlen,"/../run",8); }
int arena_fd_(){ char b[300]; apath(b); return (int)sc(N_openat,-100,(u64)b,2|02000000); }
bool arena_have(){ return have; }
static bool map(int fd){ i64 r=sc(N_mmap,ARENA,ARENA_SIZE,3,0x100001,fd,0); return r==(i64)ARENA; }
void arena_attach(){ int fd=arena_fd_(); if(fd<0)return; have=map(fd)&&__atomic_load_n(&A->magic,__ATOMIC_ACQUIRE); sc(N_close,fd); if(!have)return; u32 pid=(u32)sc(N_getpid); Exec&e=A->exec[pid&4095]; if(e.pid==pid){ ids=e.ids; if(e.ns)ns_load(pid); e.pid=0; } else memcpy(ids.ctx,"u:r:init:s0",12); task_note(); }
bool arena_look(){ int fd=arena_fd_(); return fd>=0&&map(fd)&&__atomic_load_n(&A->magic,__ATOMIC_ACQUIRE); }
u32 mypid(){ static u32*pg; if(!pg){ i64 m=sc(N_mmap,0,4096,3,0x22,-1,0); sc(N_madvise,m,4096,18); pg=(u32*)m; } if(!*pg)*pg=(u32)sc(N_getpid); return *pg; }
void task_note(){ if(!have)return; u32 p=mypid(); Task&t=A->task[p&8191]; t.uid=ids.e; t.gid=ids.ge; memcpy(t.ctx,ids.ctx,96); __atomic_store_n(&t.pid,p,__ATOMIC_RELEASE); }
Task*task_find(u32 pid){ if(!have)return 0; for(int i=0;i<8&&pid;i++){ Task&t=A->task[pid&8191]; if(t.pid==pid)return &t;
    char b[300],*w=b; const char*a="/proc/"; while(*a)*w++=*a++; char n[12]; int k=0; for(u32 v=pid;v;v/=10)n[k++]='0'+v%10; while(k)*w++=n[--k]; memcpy(w,"/stat",6); i64 f=sc(N_openat,-100,(u64)b,02000000); if(f<0)return 0; i64 r=sc(N_read,f,(u64)b,299); sc(N_close,f); if(r<=0)return 0; b[r]=0; char*q=b+r; while(q>b&&*q!=')')q--; pid=0; q+=4; while(*q>='0'&&*q<='9')pid=pid*10+*q++-'0'; } return 0; }
void arena_exec(){ if(!have)return; u32 pid=(u32)sc(N_getpid); Exec&e=A->exec[pid&4095]; e.ids=ids; e.ns=ns_save(pid); e.pid=pid; }
struct Sun3{ u16 fam; char p[40]; };
static int wname(Sun3&s,u64 magic){ s.fam=1; char*w=s.p; *w++=0; const char*a="msh-watch-"; while(*a)*w++=*a++; for(int i=0;i<16;i++)*w++="0123456789abcdef"[magic>>(60-4*i)&15]; return w-(char*)&s; }
void watch_me(u32 pid){ Sun3 s; int n=wname(s,A->magic); i64 f=sc(N_socket,1,2|02000000,0); if(f<0)return; i64 r=sc(N_sendto,f,(u64)&pid,4,0,(u64)&s,n); if(r!=4)say("msh: nobody watches process %d (error %d); is `msh -d` running?\n",(u64)pid,r); sc(N_close,f); }

// On x86_64 struct epoll_event is PACKED (12 bytes)!
struct __attribute__((packed)) Ev { u32 e; u64 d; };
static_assert(sizeof(Ev) == 12);

void daemon_main(){
  char b[300]; rdir(b); sc(N_mkdirat,-100,(u64)b,0700); apath(b); sc(N_unlinkat,-100,(u64)b,0);
  i64 fd=sc(N_openat,-100,(u64)b,0102|02000000,0600);
  if(fd<0||sc(N_ftruncate,fd,ARENA_SIZE)||!map((int)fd))die("msh: cannot make %s",b);
  u64 m=0; sc(N_getrandom,(u64)&m,8,0); u64 magic=m|1; A->boot_pid=(u32)sc(N_getpid); have=true;
  Sun3 s; int n=wname(s,magic);
  i64 f=sc(N_socket,1,2|02000000,0), ep=sc(N_epoll_create1,02000000);
  if(sc(N_bind,f,(u64)&s,n))die("msh: watch socket");
  Ev e={1,0}; sc(N_epoll_ctl,ep,1,f,(u64)&e);
  void net_changed(); void uev_tell();
  char d[300]; rdir(d);
  i64 in=sc(N_inotify_init1,02004000);
  e.d=1; if(in>=0){ sc(N_inotify_add_watch,in,(u64)d,0x80); sc(N_epoll_ctl,ep,1,in,(u64)&e); }
  net_changed();
  __atomic_store_n(&A->magic,magic,__ATOMIC_RELEASE);
  say("msh: ready\n");
  for(;;){
    Ev v[16]; i64 k=sc(N_epoll_pwait,ep,(u64)v,16,-1,0,8);
    for(i64 i=0;i<k;i++)
      if(v[i].d==1){ alignas(8) char z[2048]; while(sc(N_read,in,(u64)z,sizeof z)>0){} net_changed(); uev_tell(); }
      else if(!v[i].d){ u32 pid; if(sc(N_recvfrom,f,(u64)&pid,4,0,0,0)!=4)continue; i64 pf=sc(N_pidfd_open,pid,0); if(pf<0){ binder_died(pid); continue; } Ev w={1,(u64)pid<<32|(u64)pf}; sc(N_epoll_ctl,ep,1,pf,(u64)&w); }
      else { u32 pid=v[i].d>>32; int pf=(int)v[i].d; sc(N_epoll_ctl,ep,2,pf,0); sc(N_close,pf); binder_died(pid); }
  }
}
