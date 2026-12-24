/* Minimal wait4 measurement harness (freestanding, no libc headers).
 * usage: measure <program> [args...]
 * prints: wall=<us> user=<us> sys=<us> maxrss=<KB>
 */
typedef long i64;
static inline i64 sc6(i64 n,i64 a,i64 b,i64 c,i64 d,i64 e,i64 f){
    i64 r; register i64 r10 __asm__("r10")=d; register i64 r8 __asm__("r8")=e; register i64 r9 __asm__("r9")=f;
    __asm__ volatile("syscall":"=a"(r):"a"(n),"D"(a),"S"(b),"d"(c),"r"(r10),"r"(r8),"r"(r9):"rcx","r11","memory");
    return r;
}
static inline i64 sc2(i64 n,i64 a,i64 b){return sc6(n,a,b,0,0,0,0);}
static inline i64 sc3(i64 n,i64 a,i64 b,i64 c){return sc6(n,a,b,c,0,0,0);}
static void xwrite(i64 fd,const void*p,i64 n){sc6(1,fd,(i64)p,n,0,0,0);}
static i64 xlen(const char*s){i64 n=0;while(s[n])n++;return n;}
static void xs(const char*s){xwrite(1,s,xlen(s));}
static void xn(i64 v){char b[32];int i=0;if(v<0){xs("-");v=-v;}if(!v){xs("0");return;}while(v){b[i++]='0'+v%10;v/=10;}while(i)xwrite(1,&b[--i],1);}
struct ts{i64 s,ns;};
struct ru{i64 us,us2,ss,ss2,rest[14];};
int cmain(i64*sp){
    int argc=(int)sp[0]; char**argv=(char**)&sp[1]; char**envp=argv+argc+1;
    if(argc<2){xs("usage: measure <prog> [args]\n");return 1;}
    i64 dn=sc6(257,-100,(i64)"/dev/null",0,0,0,0); /* openat */
    struct ts a,b; sc6(228,1,(i64)&a,0,0,0,0);
    /* fork via clone(SIGCHLD) */
    i64 pid=sc6(56,17,0,0,0,0,0);
    if(pid==0){
        if(dn>=0){sc6(33,dn,0,0,0,0,0);sc6(33,dn,1,0,0,0,0);sc6(33,dn,2,0,0,0,0);}
        sc6(59,(i64)argv[1],(i64)(argv+1),(i64)envp,0,0,0);
        sc6(231,127,0,0,0,0,0);
        for(;;){}
    }
    if(dn>=0)sc6(3,dn,0,0,0,0,0);
    int st=0; struct ru ru; sc6(61,pid,(i64)&st,0,(i64)&ru,0,0);
    sc6(228,1,(i64)&b,0,0,0,0);
    i64 wall=((b.s-a.s)*1000000000+(b.ns-a.ns))/1000;
    i64 user=ru.us*1000000+ru.us2, sys=ru.ss*1000000+ru.ss2;
    xs("wall=");xn(wall);xs("us user=");xn(user);xs("us sys=");xn(sys);xs("us maxrss=");xn(ru.rest[0]);xs("KB\n");
    return 0;
}
